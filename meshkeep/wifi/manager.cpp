// See manager.h. The rules themselves are in policy.cpp and ap_password.cpp,
// host-tested; this file is the ESP32 side.
#if defined(ESP32)

#include "manager.h"
#include "entropy.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <bootloader_random.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <helpers/ui/DisplayDriver.h>
#include <lwip/sockets.h>
#include <stdio.h>
#include <string.h>

#ifndef PIN_USER_BTN
#define PIN_USER_BTN 0  // GPIO 0 on every ESP32-S3 depot board
#endif
#ifndef USER_BTN_PRESSED
#define USER_BTN_PRESSED LOW
#endif

// The AP password lives in NVS, apart from upstream's files.
static const char NVS_NAMESPACE[] = "mkwifi";
static const char NVS_PWD[] = "appwd";

static const uint8_t AP_MAX_STATIONS = 4;
static const uint32_t USERS_EVERY_MS = 500;

static mkw_policy policy;
static mkw_button button;
static uint8_t role;
static bool begun;
static bool ap_up;
static char ssid[MKW_SSID_LEN + 1];
static char pwd[MKW_PWD_MAX + 1];
static uint8_t (*channel_of)();
static size_t heap_reserve;
static mkw_chan chan;
static mkw_screen screen;
static unsigned websockets;
static uint64_t next_users;
static bool screen_released;  // a long press gave the display back
static bool screen_owned;
static bool screen_dirty;

// millis() wraps after 49.7 days; the rules take 64 bits.
static uint64_t now_ms() {
  static uint32_t last;
  static uint64_t high;
  uint32_t m = millis();
  if (m < last) high += 1ULL << 32;
  last = m;
  return high | m;
}

bool mkw_rf_on() {
  return WiFi.getMode() != WIFI_MODE_NULL;
}

// esp_fill_random is a true RNG only while RF or the bootloader entropy
// source is on. The source holds the SAR ADC, which battery sense also uses,
// so it is on only for the draw (meshkeep-spec#228).
static void trng(void *, uint8_t *p, size_t n) {
  bool rf = mkw_rf_on();
  if (!rf) bootloader_random_enable();
  esp_fill_random(p, n);
  if (!rf) {
    bootloader_random_disable();
    mk_restore_battery_adc();
  }
}

static bool save_pwd(const char *p) {
  Preferences prefs;
  if (!prefs.begin(NVS_NAMESPACE, false)) return false;
  size_t n = prefs.putString(NVS_PWD, p);
  prefs.end();
  return n == strlen(p);
}

static void load_pwd() {
  memset(pwd, 0, sizeof pwd);
  Preferences prefs;
  if (prefs.begin(NVS_NAMESPACE, true)) {
    prefs.getString(NVS_PWD, pwd, sizeof pwd);
    prefs.end();
  }
  if (mkw_pwd_valid(pwd)) return;
  char drawn[MKW_PWD_DRAWN + 1];
  mkw_pwd_draw(trng, NULL, drawn);
  memcpy(pwd, drawn, sizeof drawn);
  if (!save_pwd(pwd)) Serial.println("meshkeep: AP password not saved");
}

// ---- Access point ----

// The AP has no route out and no DNS server. Offer no router, so a phone keeps
// its internet on mobile data and uses the AP for 192.168.4.0/24 only.
// Option 6 (DNS) cannot be left out: in ESP-IDF 4.4.x (Arduino-ESP32 2.0.17,
// espressif32@6.11.0) add_offer_options in dhcpserver.c always writes it. With
// ESP_NETIF_DOMAIN_NAME_SERVER off it carries the AP's own address (this is the
// 192.168.4.1 a client sees); with it on, the address set by
// esp_netif_set_dns_info, 0.0.0.0 if none. softAPConfig has no DNS argument and
// never touches it. So the AP's own address stays: nothing listens on UDP 53,
// the client gets an immediate ICMP refusal and falls back, and with no router
// it has no path for DNS anyway. Spec: web-interface.md "no DNS" means no DNS
// server, not no option 6.
static bool ap_dhcp_local_only() {
  esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (netif == NULL) return false;
  uint8_t off = 0;  // clears OFFER_ROUTER
  esp_netif_dhcps_stop(netif);
  bool ok = esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET, ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, &off, sizeof off) ==
            ESP_OK;
  return esp_netif_dhcps_start(netif) == ESP_OK && ok;
}

static bool ap_start() {
  size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!mkw_ap_heap_ok(free_internal, heap_reserve)) {
    Serial.printf("meshkeep: access point not started, heap %u free, %u needed\r\n", (unsigned)free_internal,
                  (unsigned)(heap_reserve + MKW_AP_HEAP));
    return false;
  }
  uint8_t ch = mkw_channel(channel_of != NULL ? channel_of() : 1);
  WiFi.persistent(false);  // nothing of ours in the WiFi driver's NVS
  // WPA2-PSK, 192.168.4.1/24 with DHCP, at most 4 stations. No DNS server
  // and no captive portal. A companion's station, if joined, sets the
  // channel instead.
  bool ok = WiFi.softAP(ssid, pwd, ch, 0, AP_MAX_STATIONS) &&
            WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
  if (ok) ok = ap_dhcp_local_only();
  if (!ok) {
    WiFi.softAPdisconnect(true);
    Serial.println("meshkeep: access point did not start");
    return false;
  }
  ap_up = true;
  mkw_chan_start(&chan, ch);
  screen_released = false;
  screen_dirty = true;
  mkw_screen_wake(&screen, now_ms());
  next_users = 0;
  Serial.printf("meshkeep: access point on, %s, channel %u\r\n", ssid, (unsigned)ch);
  return true;
}

static void ap_stop() {
  WiFi.softAPdisconnect(true);  // the radio stops too unless the station is up
  ap_up = false;
  Serial.println("meshkeep: access point off");
}

// Brings the access point in line with the rule.
static void apply(uint64_t now) {
  bool want = mkw_policy_tick(&policy, now);
  if (want && !ap_up && !ap_start()) mkw_policy_off(&policy);  // until the next on
  if (!want && ap_up) ap_stop();
}

void mkw_begin(uint8_t r, bool enabled, uint8_t (*channel)(), size_t reserve) {
  role = r;
  channel_of = channel;
  heap_reserve = reserve;
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
  mkw_ssid(mac, ssid);
  load_pwd();
  if (role == MKW_DEPOT) pinMode(PIN_USER_BTN, INPUT_PULLUP);
  uint64_t now = now_ms();
  mkw_policy_begin(&policy, role, enabled, now);
  begun = true;
  apply(now);
}

void mkw_loop() {
  if (!begun) return;
  uint64_t now = now_ms();
  if (role == MKW_DEPOT) {
    int ev = mkw_button_update(&button, now, digitalRead(PIN_USER_BTN) == USER_BTN_PRESSED);
    if (ev == MKW_BTN_SHORT) {
      mkw_policy_button(&policy, now);
      screen_released = false;
      screen_dirty = true;
      mkw_screen_wake(&screen, now);
    } else if (ev == MKW_BTN_LONG) {
      screen_released = true;
    }
  }
  if (ap_up && now >= next_users) {
    next_users = now + USERS_EVERY_MS;
    mkw_policy_users(&policy, now, WiFi.softAPgetStationNum() + websockets);
    // DEPOT_SETTINGS takes effect at once: the access point follows a new
    // ESP-NOW channel once the reply has had time to go out.
    if (channel_of != NULL && mkw_chan_update(&chan, now, channel_of())) {
      ap_stop();
      if (!ap_start()) mkw_policy_off(&policy);
    }
  }
  apply(now);
}

void mkw_set_websockets(unsigned n) {
  websockets = n;
  if (begun && ap_up) mkw_policy_users(&policy, now_ms(), WiFi.softAPgetStationNum() + websockets);
}

bool mkw_ap_on() {
  return ap_up;
}

// A new password takes effect at once: the access point restarts and drops
// its clients.
static bool set_pwd(const char *p) {
  if (!save_pwd(p)) return false;
  snprintf(pwd, sizeof pwd, "%s", p);
  screen_dirty = true;
  if (ap_up) {
    ap_stop();
    if (!ap_start()) mkw_policy_off(&policy);
  }
  return true;
}

bool mkw_command(const char *line, uint8_t link, char *reply, size_t cap) {
  mkw_req r;
  uint8_t cmd = mkw_cli_parse(line, link, &r);
  uint8_t route = mkw_cli_route(cmd, begun);
  if (route == MKW_ROUTE_PASS || cap < 8) return false;
  if (r.prefix) {  // reflect "xx|", as the repeater does
    const char *p = line;
    while (*p == ' ') p++;
    memcpy(reply, p, r.prefix);
    reply += r.prefix;
    cap -= r.prefix;
  }
  uint64_t now = now_ms();
  switch (cmd) {
    case MKW_CMD_PWD_GET:
      snprintf(reply, cap, "> %s", pwd);
      break;
    case MKW_CMD_PWD_SET:
      snprintf(reply, cap, "%s", set_pwd(r.arg) ? "OK - AP password set" : "Err - not saved");
      break;
    case MKW_CMD_PWD_NEW: {
      char drawn[MKW_PWD_DRAWN + 1];
      mkw_pwd_draw(trng, NULL, drawn);
      if (set_pwd(drawn)) {
        snprintf(reply, cap, "> %s", drawn);
      } else {
        snprintf(reply, cap, "Err - not saved");
      }
      break;
    }
    case MKW_CMD_ON:
      mkw_policy_on(&policy, now, r.minutes);
      screen_released = false;
      apply(now);
      if (!ap_up) {
        snprintf(reply, cap, "Err - WiFi did not start");
      } else if (role == MKW_DEPOT) {
        snprintf(reply, cap, "OK - WiFi on for %u min", (unsigned)r.minutes);
      } else {
        snprintf(reply, cap, "OK - WiFi on");
      }
      break;
    case MKW_CMD_OFF:
      mkw_policy_off(&policy);
      apply(now);
      snprintf(reply, cap, "OK - WiFi off");
      break;
    default:  // MKW_CMD_REFUSED, MKW_CMD_BAD: MKW_ROUTE_REPLY
      snprintf(reply, cap, "%s", r.error);
      break;
  }
  return true;
}

uint8_t mkw_sock_netif(int fd) {
  struct sockaddr_storage ss;
  socklen_t n = sizeof ss;
  if (getsockname(fd, (struct sockaddr *)&ss, &n) != 0) return MKW_NETIF_NONE;
  uint32_t local = 0;
  if (ss.ss_family == AF_INET) {
    local = ((struct sockaddr_in *)&ss)->sin_addr.s_addr;
  } else if (ss.ss_family == AF_INET6) {
    local = mkw_v4_mapped((const uint8_t *)&((struct sockaddr_in6 *)&ss)->sin6_addr);
  }
  uint32_t ap = ap_up ? (uint32_t)WiFi.softAPIP() : 0;
  uint32_t sta = WiFi.isConnected() ? (uint32_t)WiFi.localIP() : 0;
  return mkw_netif_classify(local, ap, sta);
}

// ---- Display ----

static const int LINE_CHARS = 21;  // 6 px characters on a 128 px screen

static void draw(DisplayDriver *d) {
  d->startFrame();
  d->setTextSize(1);
  d->setColor(UIColor::primary_txt);
  d->setCursor(0, 0);
  d->print(ssid);
  d->setCursor(0, 14);
  d->print("Password");
  // Up to 63 characters: three lines of 21.
  char line[LINE_CHARS + 1];
  size_t len = strlen(pwd);
  for (size_t i = 0, y = 26; i < len; i += LINE_CHARS, y += 10) {
    snprintf(line, sizeof line, "%.*s", LINE_CHARS, pwd + i);
    d->setCursor(0, (int)y);
    d->print(line);
  }
  d->setCursor(0, 56);
  d->print("http://192.168.4.1");
  d->endFrame();
}

bool mkw_display(DisplayDriver *d) {
  if (d == NULL || !ap_up || screen_released) {
    screen_owned = false;
    return false;
  }
  if (!screen_owned) {
    screen_owned = true;
    screen_dirty = true;
  }
  // Blanks on upstream's timeout; a short press shows it again.
  if (!mkw_screen_tick(&screen, now_ms())) {
    if (d->isOn()) d->turnOff();
    return true;
  }
  if (!d->isOn()) {
    d->turnOn();
    screen_dirty = true;
  }
  if (screen_dirty) {
    screen_dirty = false;
    draw(d);
  }
  return true;
}

#endif  // ESP32

// Host test of meshkeep/wifi/ap_password.cpp and policy.cpp. Times are
// given, never read; random bytes come from fixed streams.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ap_password.h"
#include "policy.h"

static int failures;
#define CHECK(c)                                                    \
  do {                                                              \
    if (!(c)) {                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);           \
      failures++;                                                   \
    }                                                               \
  } while (0)

static const uint64_t MIN = 60 * 1000;

// ---- AP password ----

struct stream {
  const uint8_t *bytes;
  size_t len;
  size_t pos;
};

static void from_stream(void *ctx, uint8_t *buf, size_t n) {
  stream *s = (stream *)ctx;
  for (size_t i = 0; i < n; i++) buf[i] = s->pos < s->len ? s->bytes[s->pos++] : 0;
}

// xorshift32 from a fixed seed: a long stream that covers every byte value.
static void from_xorshift(void *ctx, uint8_t *buf, size_t n) {
  uint32_t *x = (uint32_t *)ctx;
  for (size_t i = 0; i < n; i++) {
    *x ^= *x << 13;
    *x ^= *x >> 17;
    *x ^= *x << 5;
    buf[i] = (uint8_t)*x;
  }
}

static void test_pwd_draw() {
  CHECK(strlen(MKW_PWD_ALPHABET) == 31);
  CHECK(strpbrk(MKW_PWD_ALPHABET, "01ilo") == NULL);

  // 248 and 255 are drawn again; the rest map by value mod 31.
  const uint8_t bytes[] = {0, 30, 31, 247, 248, 255, 100, 5, 61, 200, 1, 2, 3};
  stream s = {bytes, sizeof bytes, 0};
  char pwd[MKW_PWD_DRAWN + 1];
  mkw_pwd_draw(from_stream, &s, pwd);
  CHECK(strcmp(pwd, "2z2z97zg34") == 0);
  CHECK(s.pos == 12);

  // Many draws: always 10 characters, all from the alphabet, all used.
  uint32_t seed = 0x4d4b5746;
  int seen[256] = {0};
  for (int i = 0; i < 1000; i++) {
    mkw_pwd_draw(from_xorshift, &seed, pwd);
    CHECK(strlen(pwd) == MKW_PWD_DRAWN);
    for (int k = 0; pwd[k]; k++) {
      CHECK(strchr(MKW_PWD_ALPHABET, pwd[k]) != NULL);
      seen[(unsigned char)pwd[k]]++;
    }
    CHECK(mkw_pwd_valid(pwd));
  }
  for (int k = 0; MKW_PWD_ALPHABET[k]; k++) CHECK(seen[(unsigned char)MKW_PWD_ALPHABET[k]] > 0);
}

static void test_pwd_valid() {
  CHECK(!mkw_pwd_valid(NULL));
  CHECK(!mkw_pwd_valid(""));
  CHECK(!mkw_pwd_valid("1234567"));
  CHECK(mkw_pwd_valid("12345678"));
  CHECK(mkw_pwd_valid("with space ~!"));
  char s[65];
  memset(s, 'a', 64);
  s[64] = 0;
  CHECK(!mkw_pwd_valid(s));
  s[63] = 0;
  CHECK(mkw_pwd_valid(s));
  CHECK(!mkw_pwd_valid("tab\there1"));
  CHECK(!mkw_pwd_valid("del\x7f" "here1"));
  CHECK(!mkw_pwd_valid("utf8\xc3\xa9here"));
}

static void test_ssid() {
  const uint8_t mac[6] = {0x24, 0x6f, 0x28, 0x01, 0xab, 0x0c};
  char ssid[MKW_SSID_LEN + 1];
  mkw_ssid(mac, ssid);
  CHECK(strcmp(ssid, "Meshkeep-AB0C") == 0);
}

// ---- When the access point is on ----

static void test_depot_window() {
  mkw_policy p;
  mkw_policy_begin(&p, MKW_DEPOT, false, 1000);
  CHECK(mkw_policy_tick(&p, 1000));
  CHECK(mkw_policy_tick(&p, 1000 + 10 * MIN - 1));
  CHECK(!mkw_policy_tick(&p, 1000 + 10 * MIN));  // unused: off at the end of the window
  CHECK(!mkw_policy_tick(&p, 1000 + 20 * MIN));
}

static void test_depot_stays_on_while_used() {
  mkw_policy p;
  mkw_policy_begin(&p, MKW_DEPOT, false, 0);
  mkw_policy_users(&p, 5 * MIN, 1);  // a phone joins
  CHECK(mkw_policy_tick(&p, 10 * MIN));
  CHECK(mkw_policy_tick(&p, 40 * MIN));  // still used, long past the window
  mkw_policy_users(&p, 41 * MIN, 2);     // a WebSocket opens too
  mkw_policy_users(&p, 42 * MIN, 0);     // the last user goes
  CHECK(mkw_policy_tick(&p, 42 * MIN));
  CHECK(mkw_policy_tick(&p, 44 * MIN - 1));
  CHECK(!mkw_policy_tick(&p, 44 * MIN));  // WIFI_IDLE after the last
}

static void test_depot_idle_before_window_end() {
  // A user who left early does not cut the window short.
  mkw_policy p;
  mkw_policy_begin(&p, MKW_DEPOT, false, 0);
  mkw_policy_users(&p, 1 * MIN, 1);
  mkw_policy_users(&p, 2 * MIN, 0);
  CHECK(mkw_policy_tick(&p, 9 * MIN));
  CHECK(!mkw_policy_tick(&p, 10 * MIN));

  // One who left just before the end keeps it on WIFI_IDLE more.
  mkw_policy_begin(&p, MKW_DEPOT, false, 0);
  mkw_policy_users(&p, 9 * MIN, 1);
  mkw_policy_users(&p, 10 * MIN - 1000, 0);
  CHECK(mkw_policy_tick(&p, 10 * MIN));
  CHECK(mkw_policy_tick(&p, 12 * MIN - 1001));
  CHECK(!mkw_policy_tick(&p, 12 * MIN - 1000));

  // A user who comes back during WIFI_IDLE holds it on again.
  mkw_policy_begin(&p, MKW_DEPOT, false, 0);
  mkw_policy_users(&p, 9 * MIN, 1);
  mkw_policy_users(&p, 11 * MIN, 0);
  CHECK(mkw_policy_tick(&p, 12 * MIN));
  mkw_policy_users(&p, 12 * MIN, 1);
  CHECK(mkw_policy_tick(&p, 20 * MIN));
  mkw_policy_users(&p, 20 * MIN, 0);
  CHECK(mkw_policy_tick(&p, 22 * MIN - 1));
  CHECK(!mkw_policy_tick(&p, 22 * MIN));
}

static void test_depot_button() {
  mkw_policy p;
  mkw_policy_begin(&p, MKW_DEPOT, false, 0);
  CHECK(!mkw_policy_tick(&p, 10 * MIN));
  mkw_policy_button(&p, 30 * MIN);  // starts the window
  CHECK(mkw_policy_tick(&p, 39 * MIN));
  mkw_policy_button(&p, 35 * MIN);  // restarts it
  CHECK(mkw_policy_tick(&p, 44 * MIN));
  CHECK(!mkw_policy_tick(&p, 45 * MIN));

  // A longer window set by the CLI is kept.
  mkw_policy_begin(&p, MKW_DEPOT, false, 0);
  mkw_policy_on(&p, 0, 60);
  mkw_policy_button(&p, 1 * MIN);
  CHECK(mkw_policy_tick(&p, 59 * MIN));
  CHECK(!mkw_policy_tick(&p, 60 * MIN));
}

static void test_depot_cli() {
  mkw_policy p;
  mkw_policy_begin(&p, MKW_DEPOT, false, 0);
  mkw_policy_off(&p);  // wifi off: at once, inside the window
  CHECK(!mkw_policy_tick(&p, 1));
  mkw_policy_on(&p, 5 * MIN, 60);  // wifi on 60
  CHECK(mkw_policy_tick(&p, 65 * MIN - 1));
  CHECK(!mkw_policy_tick(&p, 65 * MIN));
  mkw_policy_on(&p, 70 * MIN, 3);  // wifi on 3
  CHECK(mkw_policy_tick(&p, 73 * MIN - 1));
  CHECK(!mkw_policy_tick(&p, 73 * MIN));

  // wifi off drops users at once too.
  mkw_policy_on(&p, 80 * MIN, 10);
  mkw_policy_users(&p, 81 * MIN, 1);
  mkw_policy_off(&p);
  CHECK(!mkw_policy_tick(&p, 81 * MIN));
  // ...and a later window does not inherit them.
  mkw_policy_on(&p, 100 * MIN, 1);
  CHECK(!mkw_policy_tick(&p, 101 * MIN));
}

static void test_companion() {
  mkw_policy p;
  mkw_policy_begin(&p, MKW_COMPANION, true, 0);
  CHECK(mkw_policy_tick(&p, 0));
  CHECK(mkw_policy_tick(&p, 1000 * MIN));  // no window: on until told
  mkw_policy_button(&p, 1000 * MIN);       // the button is not ours on a companion
  mkw_policy_off(&p);
  CHECK(!mkw_policy_tick(&p, 1001 * MIN));
  mkw_policy_on(&p, 1002 * MIN, 5);
  CHECK(mkw_policy_tick(&p, 2000 * MIN));

  mkw_policy_begin(&p, MKW_COMPANION, false, 0);
  CHECK(!mkw_policy_tick(&p, 0));
  mkw_policy_button(&p, 1);
  CHECK(!mkw_policy_tick(&p, 2));
}

// ---- User button ----

static void test_button() {
  mkw_button b;
  memset(&b, 0, sizeof b);
  CHECK(mkw_button_update(&b, 0, false) == MKW_BTN_NONE);
  CHECK(mkw_button_update(&b, 100, true) == MKW_BTN_NONE);
  CHECK(mkw_button_update(&b, 300, true) == MKW_BTN_NONE);
  CHECK(mkw_button_update(&b, 400, false) == MKW_BTN_SHORT);
  CHECK(mkw_button_update(&b, 500, false) == MKW_BTN_NONE);

  // A bounce shorter than 30 ms is nothing.
  CHECK(mkw_button_update(&b, 1000, true) == MKW_BTN_NONE);
  CHECK(mkw_button_update(&b, 1029, false) == MKW_BTN_NONE);
  CHECK(mkw_button_update(&b, 2000, true) == MKW_BTN_NONE);
  CHECK(mkw_button_update(&b, 2030, false) == MKW_BTN_SHORT);

  // Held: LONG once at 1 s, nothing on release.
  CHECK(mkw_button_update(&b, 3000, true) == MKW_BTN_NONE);
  CHECK(mkw_button_update(&b, 3999, true) == MKW_BTN_NONE);
  CHECK(mkw_button_update(&b, 4000, true) == MKW_BTN_LONG);
  CHECK(mkw_button_update(&b, 6000, true) == MKW_BTN_NONE);
  CHECK(mkw_button_update(&b, 6001, false) == MKW_BTN_NONE);
}

// ---- CLI ----

static void test_cli_secrets() {
  const char *secrets[] = {"get wifi.ap.pwd", "set wifi.ap.pwd newpassword", "set wifi.ap.pwd", "get wifi.pwd",
                           "set wifi.pwd hunter22"};
  const uint8_t untrusted[] = {MKW_LINK_TCP, MKW_LINK_WS, MKW_LINK_LORA};
  mkw_req r;
  for (size_t i = 0; i < sizeof secrets / sizeof secrets[0]; i++) {
    for (size_t k = 0; k < sizeof untrusted; k++) {
      CHECK(mkw_cli_parse(secrets[i], untrusted[k], &r) == MKW_CMD_REFUSED);
      CHECK(r.error != NULL && strcmp(r.error, "Err - not over this link") == 0);
    }
  }
  // A prefix or leading spaces do not get round it.
  CHECK(mkw_cli_parse("  ab|get wifi.ap.pwd", MKW_LINK_TCP, &r) == MKW_CMD_REFUSED);
  CHECK(mkw_cli_parse(" get wifi.pwd", MKW_LINK_WS, &r) == MKW_CMD_REFUSED);

  // Serial and BLE: ours are taken, upstream's are passed on.
  const uint8_t trusted[] = {MKW_LINK_SERIAL, MKW_LINK_BLE};
  for (size_t k = 0; k < sizeof trusted; k++) {
    CHECK(mkw_cli_parse("get wifi.ap.pwd", trusted[k], &r) == MKW_CMD_PWD_GET);
    CHECK(mkw_cli_parse("set wifi.ap.pwd", trusted[k], &r) == MKW_CMD_PWD_NEW);
    CHECK(mkw_cli_parse("set wifi.ap.pwd   ", trusted[k], &r) == MKW_CMD_PWD_NEW);
    CHECK(mkw_cli_parse("set wifi.ap.pwd new pass word", trusted[k], &r) == MKW_CMD_PWD_SET);
    CHECK(strcmp(r.arg, "new pass word") == 0);
    CHECK(mkw_cli_parse("get wifi.pwd", trusted[k], &r) == MKW_CMD_NONE);
    CHECK(mkw_cli_parse("set wifi.pwd hunter22", trusted[k], &r) == MKW_CMD_NONE);
  }
  CHECK(!mkw_link_trusted(MKW_LINK_TCP) && !mkw_link_trusted(MKW_LINK_WS) && !mkw_link_trusted(MKW_LINK_LORA));
}

static void test_cli_pwd_limits() {
  mkw_req r;
  CHECK(mkw_cli_parse("set wifi.ap.pwd 1234567", MKW_LINK_SERIAL, &r) == MKW_CMD_BAD);
  CHECK(strcmp(r.error, "Err - 8 to 63 printable characters") == 0);
  CHECK(mkw_cli_parse("set wifi.ap.pwd 12345678", MKW_LINK_SERIAL, &r) == MKW_CMD_PWD_SET);
  char line[128];
  char pwd[65];
  memset(pwd, 'x', 64);
  pwd[64] = 0;
  snprintf(line, sizeof line, "set wifi.ap.pwd %s", pwd);
  CHECK(mkw_cli_parse(line, MKW_LINK_SERIAL, &r) == MKW_CMD_BAD);
  pwd[63] = 0;
  snprintf(line, sizeof line, "set wifi.ap.pwd %s", pwd);
  CHECK(mkw_cli_parse(line, MKW_LINK_SERIAL, &r) == MKW_CMD_PWD_SET);
  CHECK(strlen(r.arg) == 63);
  CHECK(mkw_cli_parse("get wifi.ap.pwd now", MKW_LINK_SERIAL, &r) == MKW_CMD_BAD);
  // Not ours: a longer word.
  CHECK(mkw_cli_parse("get wifi.ap.pwdx", MKW_LINK_SERIAL, &r) == MKW_CMD_NONE);
}

static void test_cli_on_off() {
  mkw_req r;
  CHECK(mkw_cli_parse("wifi on", MKW_LINK_LORA, &r) == MKW_CMD_ON && r.minutes == 10);
  CHECK(mkw_cli_parse("wifi on 1", MKW_LINK_TCP, &r) == MKW_CMD_ON && r.minutes == 1);
  CHECK(mkw_cli_parse("wifi on 60 ", MKW_LINK_SERIAL, &r) == MKW_CMD_ON && r.minutes == 60);
  CHECK(mkw_cli_parse("wifi on 0", MKW_LINK_SERIAL, &r) == MKW_CMD_BAD);
  CHECK(strcmp(r.error, "Err - minutes 1 to 60") == 0);
  CHECK(mkw_cli_parse("wifi on 61", MKW_LINK_SERIAL, &r) == MKW_CMD_BAD);
  CHECK(mkw_cli_parse("wifi on 99999", MKW_LINK_SERIAL, &r) == MKW_CMD_BAD);
  CHECK(mkw_cli_parse("wifi on ten", MKW_LINK_SERIAL, &r) == MKW_CMD_BAD);
  CHECK(mkw_cli_parse("wifi on 5 6", MKW_LINK_SERIAL, &r) == MKW_CMD_BAD);
  CHECK(mkw_cli_parse("wifi off", MKW_LINK_LORA, &r) == MKW_CMD_OFF);
  CHECK(mkw_cli_parse("wifi off now", MKW_LINK_SERIAL, &r) == MKW_CMD_BAD);
  CHECK(mkw_cli_parse("wifi", MKW_LINK_SERIAL, &r) == MKW_CMD_BAD);
  CHECK(strcmp(r.error, "Err - wifi on [minutes] or wifi off") == 0);
  CHECK(mkw_cli_parse("ab|wifi on 5", MKW_LINK_LORA, &r) == MKW_CMD_ON && r.prefix == 3 && r.minutes == 5);
  CHECK(mkw_cli_parse("wifinet", MKW_LINK_SERIAL, &r) == MKW_CMD_NONE);
  CHECK(mkw_cli_parse("get wifi.ssid", MKW_LINK_TCP, &r) == MKW_CMD_NONE);
  CHECK(mkw_cli_parse("ver", MKW_LINK_SERIAL, &r) == MKW_CMD_NONE);
}

// ---- Netif ----

static void test_netif() {
  const uint32_t ap = 0x0104a8c0, sta = 0x0a00000a;
  CHECK(mkw_netif_classify(ap, ap, sta) == MKW_NETIF_AP);
  CHECK(mkw_netif_classify(sta, ap, sta) == MKW_NETIF_STA);
  CHECK(mkw_netif_classify(sta, ap, 0) == MKW_NETIF_NONE);
  CHECK(mkw_netif_classify(0, ap, 0) == MKW_NETIF_NONE);
  CHECK(mkw_netif_classify(0x0100007f, ap, sta) == MKW_NETIF_NONE);

  // esp_http_server listens on IPv6: an IPv4 client shows as ::ffff:a.b.c.d.
  const uint8_t mapped[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 192, 168, 4, 1};
  uint32_t v4 = mkw_v4_mapped(mapped);
  CHECK(memcmp(&v4, mapped + 12, 4) == 0);
  CHECK(mkw_netif_classify(v4, ap, sta) == MKW_NETIF_AP);
  uint8_t v6[16];
  memcpy(v6, mapped, 16);
  v6[10] = 0;
  CHECK(mkw_v4_mapped(v6) == 0);
}

// ---- Follow-ups: heap, CLI before begin, screen, channel ----

static void test_heap() {
  const size_t reserve = 64 * 1024;
  CHECK(mkw_ap_heap_ok(reserve + MKW_AP_HEAP, reserve));
  CHECK(!mkw_ap_heap_ok(reserve + MKW_AP_HEAP - 1, reserve));
  CHECK(!mkw_ap_heap_ok(0, 0));
}

static void test_cli_route() {
  mkw_req r;
  // Before the manager has begun, a secret over an untrusted link is still refused.
  const char *secrets[] = {"get wifi.ap.pwd", "set wifi.ap.pwd abcdefgh", "get wifi.pwd", "set wifi.pwd x"};
  for (size_t i = 0; i < 4; i++) {
    CHECK(mkw_cli_route(mkw_cli_parse(secrets[i], MKW_LINK_TCP, &r), false) == MKW_ROUTE_REPLY);
    CHECK(mkw_cli_route(mkw_cli_parse(secrets[i], MKW_LINK_WS, &r), false) == MKW_ROUTE_REPLY);
    CHECK(mkw_cli_route(mkw_cli_parse(secrets[i], MKW_LINK_TCP, &r), true) == MKW_ROUTE_REPLY);
  }
  // Everything else waits for the manager.
  CHECK(mkw_cli_route(mkw_cli_parse("get wifi.ap.pwd", MKW_LINK_SERIAL, &r), false) == MKW_ROUTE_PASS);
  CHECK(mkw_cli_route(mkw_cli_parse("get wifi.ap.pwd", MKW_LINK_SERIAL, &r), true) == MKW_ROUTE_RUN);
  CHECK(mkw_cli_route(mkw_cli_parse("wifi on", MKW_LINK_LORA, &r), false) == MKW_ROUTE_PASS);
  CHECK(mkw_cli_route(mkw_cli_parse("wifi on", MKW_LINK_LORA, &r), true) == MKW_ROUTE_RUN);
  CHECK(mkw_cli_route(mkw_cli_parse("wifi on 99", MKW_LINK_SERIAL, &r), true) == MKW_ROUTE_REPLY);
  CHECK(mkw_cli_route(mkw_cli_parse("ver", MKW_LINK_TCP, &r), true) == MKW_ROUTE_PASS);
  CHECK(mkw_cli_route(mkw_cli_parse("get wifi.pwd", MKW_LINK_SERIAL, &r), true) == MKW_ROUTE_PASS);
}

static void test_screen() {
  mkw_screen s;
  memset(&s, 0, sizeof s);
  CHECK(!mkw_screen_tick(&s, 0));
  mkw_screen_wake(&s, 1000);  // the access point starts
  CHECK(mkw_screen_tick(&s, 1000 + MKW_SCREEN_MS - 1));
  CHECK(!mkw_screen_tick(&s, 1000 + MKW_SCREEN_MS));
  CHECK(!mkw_screen_tick(&s, 5 * MIN));
  mkw_screen_wake(&s, 5 * MIN);  // a short press
  CHECK(mkw_screen_tick(&s, 5 * MIN + 1));
  mkw_screen_wake(&s, 5 * MIN + 15000);  // another extends it
  CHECK(mkw_screen_tick(&s, 5 * MIN + 15000 + MKW_SCREEN_MS - 1));
  CHECK(!mkw_screen_tick(&s, 5 * MIN + 15000 + MKW_SCREEN_MS));
}

static void test_channel() {
  CHECK(mkw_channel(0) == 1 && mkw_channel(1) == 1 && mkw_channel(13) == 13 && mkw_channel(14) == 1);
  mkw_chan c;
  mkw_chan_start(&c, 6);
  CHECK(!mkw_chan_update(&c, 1000, 6));
  CHECK(!mkw_chan_update(&c, 2000, 11));  // changed: wait for the reply to go out
  CHECK(!mkw_chan_update(&c, 2000 + MKW_CHANNEL_SETTLE_MS - 1, 11));
  CHECK(mkw_chan_update(&c, 2000 + MKW_CHANNEL_SETTLE_MS, 11));
  mkw_chan_start(&c, 11);  // restarted
  CHECK(!mkw_chan_update(&c, 10000, 11));
  // Changed and changed back before settling: no restart.
  CHECK(!mkw_chan_update(&c, 20000, 3));
  CHECK(!mkw_chan_update(&c, 21000, 11));
  CHECK(!mkw_chan_update(&c, 30000, 11));
  // An out-of-range setting means channel 1.
  mkw_chan_start(&c, 1);
  CHECK(!mkw_chan_update(&c, 40000, 0));
  CHECK(!mkw_chan_update(&c, 50000, 200));
}

int main() {
  test_pwd_draw();
  test_pwd_valid();
  test_ssid();
  test_depot_window();
  test_depot_stays_on_while_used();
  test_depot_idle_before_window_end();
  test_depot_button();
  test_depot_cli();
  test_companion();
  test_button();
  test_cli_secrets();
  test_cli_pwd_limits();
  test_cli_on_off();
  test_netif();
  test_heap();
  test_cli_route();
  test_screen();
  test_channel();
  if (failures) {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("wifi tests passed\n");
  return 0;
}

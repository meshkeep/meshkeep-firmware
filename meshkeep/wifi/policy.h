/* WiFi logic that needs no Arduino or radio: when the access point is on,
 * the user button, the wifi CLI and its refusal rules, and which netif a
 * socket arrived on (meshkeep-spec web-interface.md, WiFi, When the access
 * point is on, Passwords). Every time is given, never read. Host-tested by
 * meshkeep/test/wifi_test.cpp. */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* ---- When the access point is on ---- */

enum mkw_role {
  MKW_COMPANION = 0, /* on at boot if wifi.enabled; wifi on and off until the next boot */
  MKW_DEPOT = 1,     /* on demand; also a radio that is both */
};

#define MKW_WINDOW_MS (10ULL * 60 * 1000) /* WIFI_WINDOW */
#define MKW_IDLE_MS (2ULL * 60 * 1000)    /* WIFI_IDLE */
#define MKW_MAX_MINUTES 60                /* WIFI_MAX */
#define MKW_DEFAULT_MINUTES 10            /* WIFI_WINDOW in minutes */

struct mkw_policy {
  uint8_t role;
  bool on;
  uint64_t window_end; /* depot: on until here regardless of use */
  bool busy;           /* a station is associated or a WebSocket is open */
  bool gone;           /* the last user went at gone_at */
  uint64_t gone_at;
};

/* At boot. A depot opens a WIFI_WINDOW window; a companion is on if
 * `enabled` (upstream's wifi.enabled). */
void mkw_policy_begin(struct mkw_policy *p, uint8_t role, bool enabled, uint64_t now);

/* A short press of the user button. A depot opens a WIFI_WINDOW window, or
 * restarts it if on; a window already set longer by the CLI is kept. Nothing
 * on a companion. */
void mkw_policy_button(struct mkw_policy *p, uint64_t now);

/* `wifi on [minutes]`, minutes already checked (1 to MKW_MAX_MINUTES). A
 * depot is on for that long from now; a companion is on until the next boot. */
void mkw_policy_on(struct mkw_policy *p, uint64_t now, uint32_t minutes);

/* `wifi off`: off at once. */
void mkw_policy_off(struct mkw_policy *p);

/* Stations associated plus WebSockets open, whenever it may have changed. */
void mkw_policy_users(struct mkw_policy *p, uint64_t now, unsigned users);

/* Whether the access point should be on now. A depot past its window stays
 * on while used and turns off WIFI_IDLE after the last user goes. */
bool mkw_policy_tick(struct mkw_policy *p, uint64_t now);

/* ---- User button ---- */

#define MKW_BTN_DEBOUNCE_MS 30
#define MKW_BTN_LONG_MS 1000 /* upstream's long press */

enum mkw_btn_event { MKW_BTN_NONE = 0, MKW_BTN_SHORT = 1, MKW_BTN_LONG = 2 };

struct mkw_button {
  bool down;
  bool long_sent;
  uint64_t down_at;
};

/* The pin's state every pass. SHORT on release after 30 ms to 1 s; LONG
 * once, when held for 1 s. */
int mkw_button_update(struct mkw_button *b, uint64_t now, bool pressed);

/* ---- CLI ---- */

/* Where a CLI line came from. Secrets go over trusted links only: USB or
 * hardware serial, or BLE with upstream's passkey pairing. */
enum mkw_link {
  MKW_LINK_SERIAL = 0, /* USB or hardware serial */
  MKW_LINK_BLE = 1,    /* BLE, paired with a passkey */
  MKW_LINK_LORA = 2,   /* repeater remote admin */
  MKW_LINK_TCP = 3,    /* upstream's WiFi TCP server */
  MKW_LINK_WS = 4,     /* the /mk WebSocket */
};

bool mkw_link_trusted(uint8_t link);

enum mkw_cmd {
  MKW_CMD_NONE = 0,    /* not ours: pass the line on */
  MKW_CMD_REFUSED = 1, /* a wifi secret over an untrusted link */
  MKW_CMD_BAD = 2,     /* ours, malformed: `error` says why */
  MKW_CMD_PWD_GET = 3,
  MKW_CMD_PWD_SET = 4, /* `arg` is the new password, checked */
  MKW_CMD_PWD_NEW = 5, /* draw a new random one */
  MKW_CMD_ON = 6,      /* `minutes`, MKW_DEFAULT_MINUTES if not given */
  MKW_CMD_OFF = 7,
};

struct mkw_req {
  uint8_t cmd;
  uint32_t minutes;
  const char *arg;   /* points into the line */
  const char *error; /* reply text for MKW_CMD_BAD and MKW_CMD_REFUSED */
  uint8_t prefix;    /* length of a leading "xx|" prefix to reflect, 0 or 3 */
};

/* Parses one CLI line. `get wifi.ap.pwd`, `set wifi.ap.pwd [password]`,
 * `wifi on [minutes]` and `wifi off` are ours. Over an untrusted link those
 * two and upstream's `get wifi.pwd` and `set wifi.pwd` are refused; over a
 * trusted one upstream's are passed on. Leading spaces and an "xx|" prefix,
 * as the repeater takes them, are skipped. */
uint8_t mkw_cli_parse(const char *line, uint8_t link, struct mkw_req *out);

/* ---- Netif of a socket ---- */

enum mkw_netif { MKW_NETIF_NONE = 0, MKW_NETIF_AP = 1, MKW_NETIF_STA = 2 };

/* Which interface owns the local address of a socket. Addresses as the
 * stack holds them; 0 for an interface that is down. */
uint8_t mkw_netif_classify(uint32_t local, uint32_t ap_ip, uint32_t sta_ip);

/* The IPv4 address in an IPv4-mapped IPv6 address (::ffff:a.b.c.d), as the
 * stack holds it. 0 if not mapped. */
uint32_t mkw_v4_mapped(const uint8_t a[16]);

/* ---- Heap ---- */

/* Internal heap the access point takes once up with the web server and two
 * WebSockets: the WiFi driver and lwIP (about 48 KB), httpd's task and
 * queues (about 6 KB), and 7 sockets with their buffers (about 10 KB).
 * Provisional until the bench measures it. */
#define MKW_AP_HEAP (64u * 1024)

/* Whether the access point may start: it must leave `reserve` free. */
bool mkw_ap_heap_ok(size_t free_internal, size_t reserve);

/* ---- CLI before the manager has begun ---- */

enum mkw_route {
  MKW_ROUTE_PASS = 0,  /* not ours here: pass the line on */
  MKW_ROUTE_REPLY = 1, /* answer with `error`; nothing else to do */
  MKW_ROUTE_RUN = 2,   /* the manager carries it out */
};

/* What to do with a parsed command. Refusals are answered whether or not
 * the manager has begun, so no ordering lets a secret through. */
uint8_t mkw_cli_route(uint8_t cmd, bool begun);

/* ---- Display ---- */

#define MKW_SCREEN_MS 20000 /* upstream's display auto-off */

struct mkw_screen {
  bool lit;
  uint64_t off_at;
};

/* The access point started or the button was pressed: show the screen. */
void mkw_screen_wake(struct mkw_screen *s, uint64_t now);

/* Whether the screen is lit now; it blanks MKW_SCREEN_MS after a wake. */
bool mkw_screen_tick(struct mkw_screen *s, uint64_t now);

/* ---- Channel ---- */

#define MKW_CHANNEL_SETTLE_MS 2000 /* lets the reply that changed it go out first */

/* 1 to 13, anything else is 1. */
uint8_t mkw_channel(uint8_t ch);

struct mkw_chan {
  uint8_t running;
  bool pending;
  uint64_t since;
};

/* The access point started on `ch`. */
void mkw_chan_start(struct mkw_chan *c, uint8_t ch);

/* The channel the setting asks for now. True once it has differed from the
 * running one for MKW_CHANNEL_SETTLE_MS: restart the access point. */
bool mkw_chan_update(struct mkw_chan *c, uint64_t now, uint8_t wanted);

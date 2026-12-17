// See policy.h.
#include "policy.h"

#include <string.h>

#include "ap_password.h"

// ---- When the access point is on ----

static void reset_use(struct mkw_policy *p) {
  p->busy = false;
  p->gone = false;
  p->gone_at = 0;
}

void mkw_policy_begin(struct mkw_policy *p, uint8_t role, bool enabled, uint64_t now) {
  memset(p, 0, sizeof *p);
  p->role = role;
  if (role == MKW_DEPOT) {
    p->on = true;
    p->window_end = now + MKW_WINDOW_MS;
  } else {
    p->on = enabled;
  }
}

void mkw_policy_button(struct mkw_policy *p, uint64_t now) {
  if (p->role != MKW_DEPOT) return;
  uint64_t end = now + MKW_WINDOW_MS;
  if (!p->on) {
    reset_use(p);
    p->window_end = end;
  } else if (p->window_end < end) {
    p->window_end = end;
  }
  p->on = true;
}

void mkw_policy_on(struct mkw_policy *p, uint64_t now, uint32_t minutes) {
  if (!p->on) reset_use(p);
  p->on = true;
  if (p->role == MKW_DEPOT) p->window_end = now + (uint64_t)minutes * 60 * 1000;
}

void mkw_policy_off(struct mkw_policy *p) {
  p->on = false;
  p->window_end = 0;
  reset_use(p);
}

void mkw_policy_users(struct mkw_policy *p, uint64_t now, unsigned users) {
  if (!p->on) return;
  if (users > 0) {
    p->busy = true;
    p->gone = false;
  } else if (p->busy) {
    p->busy = false;
    p->gone = true;
    p->gone_at = now;
  }
}

bool mkw_policy_tick(struct mkw_policy *p, uint64_t now) {
  if (!p->on || p->role != MKW_DEPOT) return p->on;
  if (now < p->window_end || p->busy) return true;
  if (p->gone && now < p->gone_at + MKW_IDLE_MS) return true;
  mkw_policy_off(p);
  return false;
}

// ---- User button ----

int mkw_button_update(struct mkw_button *b, uint64_t now, bool pressed) {
  if (pressed) {
    if (!b->down) {
      b->down = true;
      b->long_sent = false;
      b->down_at = now;
      return MKW_BTN_NONE;
    }
    if (!b->long_sent && now - b->down_at >= MKW_BTN_LONG_MS) {
      b->long_sent = true;
      return MKW_BTN_LONG;
    }
    return MKW_BTN_NONE;
  }
  if (!b->down) return MKW_BTN_NONE;
  b->down = false;
  if (b->long_sent) return MKW_BTN_NONE;
  uint64_t held = now - b->down_at;
  return held >= MKW_BTN_DEBOUNCE_MS && held < MKW_BTN_LONG_MS ? MKW_BTN_SHORT : MKW_BTN_NONE;
}

// ---- CLI ----

bool mkw_link_trusted(uint8_t link) {
  return link == MKW_LINK_SERIAL || link == MKW_LINK_BLE;
}

static const char ERR_REFUSED[] = "Err - not over this link";
static const char ERR_PWD[] = "Err - 8 to 63 printable characters";
static const char ERR_MINUTES[] = "Err - minutes 1 to 60";
static const char ERR_WIFI[] = "Err - wifi on [minutes] or wifi off";
static const char ERR_PARAMS[] = "Err - bad params";

// The text after `word` if the line starts with it as a whole word, else NULL.
static const char *word(const char *p, const char *w) {
  size_t n = strlen(w);
  if (strncmp(p, w, n) != 0) return NULL;
  if (p[n] != 0 && p[n] != ' ') return NULL;
  return p + n;
}

static bool blank(const char *p) {
  while (*p == ' ') p++;
  return *p == 0;
}

static uint8_t result(struct mkw_req *out, uint8_t cmd, const char *error) {
  out->cmd = cmd;
  out->error = error;
  return cmd;
}

uint8_t mkw_cli_parse(const char *line, uint8_t link, struct mkw_req *out) {
  memset(out, 0, sizeof *out);
  const char *p = line;
  while (*p == ' ') p++;
  if (strlen(p) > 4 && p[2] == '|') {  // as the repeater's handleCommand
    out->prefix = 3;
    p += 3;
  }
  bool trusted = mkw_link_trusted(link);
  const char *rest;

  if ((rest = word(p, "get wifi.ap.pwd")) != NULL) {
    if (!trusted) return result(out, MKW_CMD_REFUSED, ERR_REFUSED);
    return blank(rest) ? result(out, MKW_CMD_PWD_GET, NULL) : result(out, MKW_CMD_BAD, ERR_PARAMS);
  }
  if ((rest = word(p, "set wifi.ap.pwd")) != NULL) {
    if (!trusted) return result(out, MKW_CMD_REFUSED, ERR_REFUSED);
    if (blank(rest)) return result(out, MKW_CMD_PWD_NEW, NULL);
    out->arg = rest + 1;  // after the one space; the rest is the password as typed
    return mkw_pwd_valid(out->arg) ? result(out, MKW_CMD_PWD_SET, NULL) : result(out, MKW_CMD_BAD, ERR_PWD);
  }
  // Upstream's station password: refused here, otherwise upstream's.
  if (word(p, "get wifi.pwd") != NULL || word(p, "set wifi.pwd") != NULL) {
    return trusted ? result(out, MKW_CMD_NONE, NULL) : result(out, MKW_CMD_REFUSED, ERR_REFUSED);
  }
  if ((rest = word(p, "wifi")) == NULL) return result(out, MKW_CMD_NONE, NULL);

  while (*rest == ' ') rest++;
  const char *arg;
  if ((arg = word(rest, "off")) != NULL) {
    return blank(arg) ? result(out, MKW_CMD_OFF, NULL) : result(out, MKW_CMD_BAD, ERR_WIFI);
  }
  if ((arg = word(rest, "on")) == NULL) return result(out, MKW_CMD_BAD, ERR_WIFI);
  while (*arg == ' ') arg++;
  if (*arg == 0) {
    out->minutes = MKW_DEFAULT_MINUTES;
    return result(out, MKW_CMD_ON, NULL);
  }
  uint32_t m = 0;
  int digits = 0;
  while (*arg >= '0' && *arg <= '9') {
    if (++digits > 3) return result(out, MKW_CMD_BAD, ERR_MINUTES);
    m = m * 10 + (uint32_t)(*arg++ - '0');
  }
  if (digits == 0 || !blank(arg)) return result(out, MKW_CMD_BAD, ERR_WIFI);
  if (m < 1 || m > MKW_MAX_MINUTES) return result(out, MKW_CMD_BAD, ERR_MINUTES);
  out->minutes = m;
  return result(out, MKW_CMD_ON, NULL);
}

// ---- Netif of a socket ----

uint8_t mkw_netif_classify(uint32_t local, uint32_t ap_ip, uint32_t sta_ip) {
  if (local == 0) return MKW_NETIF_NONE;
  if (local == ap_ip) return MKW_NETIF_AP;
  if (local == sta_ip) return MKW_NETIF_STA;
  return MKW_NETIF_NONE;
}

uint32_t mkw_v4_mapped(const uint8_t a[16]) {
  static const uint8_t prefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
  if (memcmp(a, prefix, sizeof prefix) != 0) return 0;
  uint32_t v;
  memcpy(&v, a + 12, 4);
  return v;
}

// ---- Heap ----

bool mkw_ap_heap_ok(size_t free_internal, size_t reserve) {
  return free_internal >= reserve + MKW_AP_HEAP;
}

// ---- CLI before the manager has begun ----

uint8_t mkw_cli_route(uint8_t cmd, bool begun) {
  if (cmd == MKW_CMD_NONE) return MKW_ROUTE_PASS;
  if (cmd == MKW_CMD_REFUSED) return MKW_ROUTE_REPLY;
  if (!begun) return MKW_ROUTE_PASS;
  return cmd == MKW_CMD_BAD ? MKW_ROUTE_REPLY : MKW_ROUTE_RUN;
}

// ---- Display ----

void mkw_screen_wake(struct mkw_screen *s, uint64_t now) {
  s->lit = true;
  s->off_at = now + MKW_SCREEN_MS;
}

bool mkw_screen_tick(struct mkw_screen *s, uint64_t now) {
  if (s->lit && now >= s->off_at) s->lit = false;
  return s->lit;
}

// ---- Channel ----

uint8_t mkw_channel(uint8_t ch) {
  return ch >= 1 && ch <= 13 ? ch : 1;
}

void mkw_chan_start(struct mkw_chan *c, uint8_t ch) {
  c->running = mkw_channel(ch);
  c->pending = false;
  c->since = 0;
}

bool mkw_chan_update(struct mkw_chan *c, uint64_t now, uint8_t wanted) {
  if (mkw_channel(wanted) == c->running) {
    c->pending = false;
    return false;
  }
  if (!c->pending) {
    c->pending = true;
    c->since = now;
  }
  return now - c->since >= MKW_CHANNEL_SETTLE_MS;
}

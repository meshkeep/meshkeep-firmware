// Host tests of meshkeep/companion/tap.cpp and clock.cpp. Plain C++11, no
// Arduino, no clock reads or waits.
#include <stdio.h>
#include <string.h>

#include "clock.h"
#include "companion.h"
#include "jcache.h"
#include "tap.h"

static int failures;
#define CHECK(c)                                                    \
  do {                                                              \
    if (!(c)) {                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);           \
      failures++;                                                   \
    }                                                               \
  } while (0)

static const uint8_t HELLO[] = {0xD0, 0x01, 0x07, 'M', 'K', 1, 0x82, 173};
static const uint8_t MK_OTHER[] = {0xD0, 0x02, 0x08};
static const uint8_t STOCK_OTHER[] = {0x05, 0x01};
static const uint8_t STOCK_APP_START[] = {MK_TAP_CMD_APP_START, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t STOCK_DEVICE_QUERY[] = {MK_TAP_CMD_DEVICE_QUERY, 14};

static void open_session(mk_tap *t) {
  CHECK(mk_tap_route(t, HELLO, sizeof HELLO, 1) == MK_TAP_SWALLOW);
  CHECK(t->session_open == 1);
}

static void connect_link(mk_tap *t) {
  CHECK(mk_tap_connected(t, 1) == 0);
  CHECK(t->connected == 1);
}

static void test_route_per_link() {
  mk_tap a, b;
  mk_tap_init(&a, MK_TRANSPORT_SERIAL, 0);
  mk_tap_init(&b, MK_TRANSPORT_BLE, 3);
  CHECK(a.transport == MK_TRANSPORT_SERIAL && a.client == 0);
  CHECK(b.transport == MK_TRANSPORT_BLE && b.client == 3);
  CHECK(a.session_open == 0 && a.connected == 0 && a.held_len == 0);
  CHECK(b.session_open == 0 && b.connected == 0 && b.held_len == 0);

  connect_link(&a);
  connect_link(&b);

  // A Meshkeep frame is swallowed on its own link and does not touch the other.
  open_session(&a);
  CHECK(b.session_open == 0);
  CHECK(mk_tap_route(&a, MK_OTHER, sizeof MK_OTHER, 1) == MK_TAP_SWALLOW);
  CHECK(a.session_open == 1 && b.session_open == 0);

  // A stock frame is passed, leaves the session open and touches no other link.
  CHECK(mk_tap_route(&a, STOCK_OTHER, sizeof STOCK_OTHER, 0) == MK_TAP_PASS);
  CHECK(a.session_open == 1 && b.session_open == 0);
  CHECK(mk_tap_route(&a, NULL, 0, 0) == MK_TAP_PASS);
  CHECK(a.session_open == 1);

  // The other link behaves on its own state.
  open_session(&b);
  CHECK(a.session_open == 1 && b.session_open == 1);
  CHECK(mk_tap_route(&b, STOCK_OTHER, sizeof STOCK_OTHER, 0) == MK_TAP_PASS);
  CHECK(b.session_open == 1);
}

static void test_handshake_ends_only_that_link() {
  const uint8_t *cmds[2] = {STOCK_DEVICE_QUERY, STOCK_APP_START};
  const size_t lens[2] = {sizeof STOCK_DEVICE_QUERY, sizeof STOCK_APP_START};
  for (int i = 0; i < 2; i++) {
    mk_tap a, b;
    mk_tap_init(&a, MK_TRANSPORT_SERIAL, 0);
    mk_tap_init(&b, MK_TRANSPORT_BLE, 1);
    connect_link(&a);
    connect_link(&b);
    open_session(&a);
    open_session(&b);

    const uint8_t held_a[] = {0x50, 0x01, 0x01, 0x00};
    const uint8_t held_b[] = {0xD0, 0x01, 0x02, 0x03};
    CHECK(mk_tap_hold(&a, held_a, sizeof held_a, 0) == 1);
    CHECK(mk_tap_hold(&b, held_b, sizeof held_b, MK_PROTO_WIPE) == 1);

    CHECK(mk_tap_route(&a, cmds[i], lens[i], 0) == MK_TAP_PASS_END);
    CHECK(a.session_open == 0);
    CHECK(a.held_len == 0);
    // The other link keeps its session and its held frame.
    CHECK(b.session_open == 1);
    CHECK(b.held_len == sizeof held_b);

    uint8_t out[MK_PROTO_FRAME_MAX];
    size_t n = 0;
    uint8_t flags = 0;
    CHECK(mk_tap_take(&a, 0, out, sizeof out, &n, &flags) == 0);
    // Nothing held before the handshake is delivered after it.
    open_session(&a);
    CHECK(mk_tap_take(&a, 0, out, sizeof out, &n, &flags) == 0);
    CHECK(a.held_len == 0);
    CHECK(b.session_open == 1);

    // An op before HELLO gets a NO_SESSION reply, which goes out with no
    // session and frees the hold slot; a later HELLO gets its own reply.
    const uint8_t status_op[] = {0xD0, 0x02, 0x07};
    const uint8_t no_session[] = {0x50, 0x02, 0x07, 0x06};
    CHECK(mk_tap_route(&a, cmds[i], lens[i], 0) == MK_TAP_PASS_END);
    CHECK(mk_tap_route(&a, status_op, sizeof status_op, 1) == MK_TAP_SWALLOW);
    CHECK(a.session_open == 0);
    CHECK(mk_tap_hold(&a, no_session, sizeof no_session, 0) == 1);
    CHECK(mk_tap_take(&a, 0, out, sizeof out, &n, &flags) == 1);
    CHECK(n == sizeof no_session && memcmp(out, no_session, n) == 0);
    CHECK(a.held_len == 0);

    const uint8_t hello_reply[] = {0x50, 0x01, 0x07, 0x00};
    CHECK(mk_tap_route(&a, HELLO, sizeof HELLO, 1) == MK_TAP_SWALLOW);
    CHECK(a.session_open == 1);
    CHECK(mk_tap_hold(&a, hello_reply, sizeof hello_reply, 0) == 1);
    CHECK(mk_tap_take(&a, 0, out, sizeof out, &n, &flags) == 1);
    CHECK(n == sizeof hello_reply && memcmp(out, hello_reply, n) == 0);
    CHECK(b.session_open == 1);

    // Link B still sends its frame with its flags.
    CHECK(mk_tap_take(&b, 0, out, sizeof out, &n, &flags) == 1);
    CHECK(n == sizeof held_b && memcmp(out, held_b, n) == 0);
    CHECK(flags == MK_PROTO_WIPE);
  }
}

static void test_session_opens_only_on_accepted_hello() {
  mk_tap t;
  mk_tap_init(&t, MK_TRANSPORT_SERIAL, 0);
  connect_link(&t);

  // Malformed or non-HELLO Meshkeep frames are swallowed but do not open a
  // session, matching proto::Server::hello's acceptance checks.
  const uint8_t bad_magic[] = {0xD0, 0x01, 0x07, 'M', 'X', 1, 0x82, 173};
  const uint8_t bad_version[] = {0xD0, 0x01, 0x07, 'M', 'K', 0, 0x82, 173};
  const uint8_t bad_f_low[] = {0xD0, 0x01, 0x07, 'M', 'K', 1, 0x82, 63};
  const uint8_t bad_f_high[] = {0xD0, 0x01, 0x07, 'M', 'K', 1, 0x82, 174};
  const uint8_t short_hello[] = {0xD0, 0x01, 0x07, 'M', 'K', 1, 0x82};
  uint8_t long_hello[MK_PROTO_FRAME_MAX + 1];
  memcpy(long_hello, HELLO, sizeof HELLO);
  memset(long_hello + sizeof HELLO, 0, sizeof long_hello - sizeof HELLO);
  const uint8_t *bad[] = {bad_magic, bad_version, bad_f_low, bad_f_high, short_hello, long_hello, MK_OTHER};
  const size_t bad_len[] = {sizeof bad_magic, sizeof bad_version, sizeof bad_f_low, sizeof bad_f_high,
                            sizeof short_hello, sizeof long_hello, sizeof MK_OTHER};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    CHECK(mk_tap_route(&t, bad[i], bad_len[i], 1) == MK_TAP_SWALLOW);
    CHECK(t.session_open == 0);
  }
  // A disconnect after only rejected HELLOs ends nothing.
  CHECK(mk_tap_connected(&t, 0) == 0);

  connect_link(&t);
  open_session(&t);
  // A later rejected HELLO does not close an open session either.
  CHECK(mk_tap_route(&t, bad_magic, sizeof bad_magic, 1) == MK_TAP_SWALLOW);
  CHECK(t.session_open == 1);
  CHECK(mk_tap_connected(&t, 0) == 1);
}

static void test_disconnect_ends_only_that_link() {
  mk_tap a, b;
  mk_tap_init(&a, MK_TRANSPORT_SERIAL, 0);
  mk_tap_init(&b, MK_TRANSPORT_SERIAL, 1);

  // A disconnect before any connection does not end a session.
  CHECK(mk_tap_connected(&a, 0) == 0);

  connect_link(&a);
  connect_link(&b);
  open_session(&a);
  open_session(&b);
  const uint8_t held_a[] = {0x50, 0x02, 0x03};
  const uint8_t held_b[] = {0x50, 0x04, 0x05};
  CHECK(mk_tap_hold(&a, held_a, sizeof held_a, 0) == 1);
  CHECK(mk_tap_hold(&b, held_b, sizeof held_b, 0) == 1);

  // A drop ends A's session and drops A's held frame only.
  CHECK(mk_tap_connected(&a, 0) == 1);
  CHECK(a.connected == 0 && a.session_open == 0 && a.held_len == 0);
  CHECK(b.connected == 1 && b.session_open == 1 && b.held_len == sizeof held_b);
  CHECK(mk_tap_connected(&a, 0) == 0);

  uint8_t out[MK_PROTO_FRAME_MAX];
  size_t n = 0;
  uint8_t flags = 0;
  CHECK(mk_tap_take(&a, 0, out, sizeof out, &n, &flags) == 0);
  CHECK(mk_tap_take(&b, 0, out, sizeof out, &n, &flags) == 1);
  CHECK(n == sizeof held_b && memcmp(out, held_b, n) == 0);

  // Reconnecting does not open a session; B is unaffected.
  CHECK(mk_tap_connected(&a, 1) == 0);
  CHECK(a.connected == 1 && a.session_open == 0);
  CHECK(b.session_open == 1);
  CHECK(mk_tap_connected(&b, 0) == 1);
  CHECK(b.connected == 0 && b.session_open == 0);
}

static void test_hold_and_take() {
  mk_tap t;
  mk_tap_init(&t, MK_TRANSPORT_BLE, 2);
  uint8_t out[MK_PROTO_FRAME_MAX];
  size_t n = 0;
  uint8_t flags = 0;
  const uint8_t frame[] = {0x50, 0x03, 0x01, 0x00, 0x2A};

  // Disconnected link holds nothing.
  CHECK(mk_tap_hold(&t, frame, sizeof frame, 0) == 0);
  CHECK(t.held_len == 0);

  connect_link(&t);
  open_session(&t);
  CHECK(mk_tap_take(&t, 0, out, sizeof out, &n, &flags) == 0);

  // Bad lengths are refused.
  uint8_t big[MK_PROTO_FRAME_MAX + 1];
  memset(big, 0, sizeof big);
  CHECK(mk_tap_hold(&t, frame, 0, 0) == 0);
  CHECK(mk_tap_hold(&t, big, sizeof big, 0) == 0);
  CHECK(t.held_len == 0);

  // One held frame at a time; a second hold is refused and the first stays.
  const uint8_t second[] = {0x50, 0x09};
  CHECK(mk_tap_hold(&t, frame, sizeof frame, 0x01) == 1);
  CHECK(mk_tap_hold(&t, second, sizeof second, 0) == 0);
  CHECK(t.held_len == sizeof frame);

  // Busy holds it back, still held after the pass.
  CHECK(mk_tap_take(&t, 1, out, sizeof out, &n, &flags) == 0);
  CHECK(t.held_len == sizeof frame);
  // A short buffer leaves it held too.
  CHECK(mk_tap_take(&t, 0, out, sizeof frame - 1, &n, &flags) == 0);
  CHECK(t.held_len == sizeof frame);

  // Not busy sends exactly once with its flags.
  CHECK(mk_tap_take(&t, 0, out, sizeof out, &n, &flags) == 1);
  CHECK(n == sizeof frame && memcmp(out, frame, n) == 0 && flags == 0x01);
  CHECK(t.held_len == 0);
  CHECK(mk_tap_take(&t, 0, out, sizeof out, &n, &flags) == 0);

  // Disconnect drops a held frame.
  CHECK(mk_tap_hold(&t, frame, sizeof frame, 0) == 1);
  CHECK(mk_tap_hold(&t, second, sizeof second, 0) == 0);
  CHECK(mk_tap_connected(&t, 0) == 1);
  CHECK(t.held_len == 0);
  CHECK(mk_tap_take(&t, 0, out, sizeof out, &n, &flags) == 0);
}

static void test_clock_rtc_counts() {
  // The RTC counts only when set during this boot by the phone or a GPS fix.
  CHECK(mk_clock_rtc_counts(0, 0) == 0);
  CHECK(mk_clock_rtc_counts(0, 1) == 0);
  CHECK(mk_clock_rtc_counts(1715825145u, 0) == 0);
  CHECK(mk_clock_rtc_counts(1790000000u, 0) == 0);
  CHECK(mk_clock_rtc_counts(1715825145u, 1) == 1);
  CHECK(mk_clock_rtc_counts(1790000000u, 1) == 1);
}

static void test_clock_trusted_sources() {
  const uint32_t build = 1797638400u;
  const uint32_t contact_old = 1715825145u;
  const uint32_t contact_new = build + 30u * 86400u;

  // A contact time older than the build (May 2024 on a Dec 2026 image) set
  // by MeshCore's begin() before the companion watches is unknown.
  struct mk_clock_sets s;
  memset(&s, 0, sizeof s);
  mk_clock_sets_note(&s);
  CHECK(s.saw_set == 0);
  CHECK(mk_clock_rtc_counts(contact_old, s.saw_set || s.gps_set) == 0);
  // A contact time newer than the build is just as unknown. This case fails
  // on the old build-date rule, which trusted anything later than the build.
  CHECK(mk_clock_rtc_counts(contact_new, s.saw_set || s.gps_set) == 0);
  mk_clock_sets_watch(&s);
  CHECK(mk_clock_rtc_counts(contact_old, s.saw_set || s.gps_set) == 0);
  CHECK(mk_clock_rtc_counts(contact_new, s.saw_set || s.gps_set) == 0);

  // Phone SET_CLOCK: the wrapper sees setCurrentTime after watch.
  mk_clock_sets_note(&s);
  CHECK(s.saw_set == 1);
  CHECK(mk_clock_rtc_counts(build + 100u, s.saw_set || s.gps_set) == 1);
  CHECK(mk_clock_rtc_counts(contact_old, s.saw_set || s.gps_set) == 1);
  // Watching again changes nothing.
  mk_clock_sets_watch(&s);
  CHECK(s.saw_set == 1);

  // GPS fix: the GPS provider writes the board RTC directly during boot.
  struct mk_clock_sets g;
  memset(&g, 0, sizeof g);
  mk_clock_sets_note(&g);
  mk_clock_sets_watch(&g);
  CHECK(mk_clock_rtc_counts(contact_new, g.saw_set || g.gps_set) == 0);
  mk_clock_sets_note_gps(&g);
  CHECK(g.gps_set == 1);
  CHECK(mk_clock_rtc_counts(contact_new, g.saw_set || g.gps_set) == 1);
  CHECK(mk_clock_rtc_counts(contact_old, g.saw_set || g.gps_set) == 1);
  // A GPS fix recorded before watch also counts: it is a set during this boot.
  struct mk_clock_sets early;
  memset(&early, 0, sizeof early);
  mk_clock_sets_note_gps(&early);
  CHECK(mk_clock_rtc_counts(contact_old, early.saw_set || early.gps_set) == 1);
}

static void test_clock_gps_only_on_fix() {
  const uint32_t build = 1797638400u;
  const uint32_t jumped = build + 5u;
  struct mk_clock_sets s;
  memset(&s, 0, sizeof s);
  mk_clock_sets_watch(&s);

  // A jump of more than 2 s while sensors.loop runs, with the GPS provider
  // still waiting for a fix, is not a GPS set: the clock stays untrusted.
  int gps_set = mk_clock_gps_fix(1, 1);
  if (gps_set) mk_clock_sets_note_gps(&s);
  CHECK(gps_set == 0);
  CHECK(mk_clock_rtc_counts(jumped, s.saw_set || s.gps_set) == 0);

  // Only the provider's waiting -> synced edge is a GPS fix.
  CHECK(mk_clock_gps_fix(1, 0) == 1);
  mk_clock_sets_note_gps(&s);
  CHECK(mk_clock_rtc_counts(jumped, s.saw_set || s.gps_set) == 1);
  CHECK(mk_clock_gps_fix(0, 0) == 0);
  CHECK(mk_clock_gps_fix(0, 1) == 0);
}

static void test_clock_change_rechecks() {
  // A trusted set asks the companion loop to call mk_tick straight away, so
  // held messages are re-checked with the new clock instead of at their old
  // timers. The boot contact set before watch does not ask for a tick.
  struct mk_clock_sets s;
  memset(&s, 0, sizeof s);
  mk_clock_sets_note(&s);
  CHECK(mk_clock_sets_take_change(&s) == 0);
  mk_clock_sets_watch(&s);
  CHECK(mk_clock_sets_take_change(&s) == 0);

  // Stock CMD_SET_DEVICE_TIME calls setCurrentTime on the watched wrapper.
  mk_clock_sets_note(&s);
  CHECK(mk_clock_sets_take_change(&s) == 1);
  CHECK(mk_clock_sets_take_change(&s) == 0);
  // A later correction asks for another re-check.
  mk_clock_sets_note(&s);
  CHECK(mk_clock_sets_take_change(&s) == 1);
  CHECK(mk_clock_sets_take_change(&s) == 0);

  // A GPS fix asks for a re-check too, once per fix.
  struct mk_clock_sets g;
  memset(&g, 0, sizeof g);
  mk_clock_sets_note(&g);
  mk_clock_sets_watch(&g);
  CHECK(mk_clock_sets_take_change(&g) == 0);
  mk_clock_sets_note_gps(&g);
  CHECK(mk_clock_sets_take_change(&g) == 1);
  CHECK(mk_clock_sets_take_change(&g) == 0);
  mk_clock_sets_note_gps(&g);
  CHECK(mk_clock_sets_take_change(&g) == 1);
}

static void test_panic_guard() {
  // Plain power cycles and USB resets are not panics: boot leaves the count
  // untouched and never trips it, however many short sessions there are.
  uint8_t stored = 0;
  for (int cycle = 0; cycle < 20; cycle++) {
    CHECK(!mk_panic_guard_boot(&stored, 0));
  }
  CHECK(stored == 0);

  // Three panics in a row trip it. The panic hook stores the incremented
  // count each time; the next boot sees 3 and moves /mk aside.
  for (int panic = 1; panic <= 3; panic++) {
    stored = mk_panic_guard_panic(stored, 1000);
    CHECK(stored == panic);
  }
  CHECK(mk_panic_guard_boot(&stored, 0));
  CHECK(!mk_panic_guard_trip(2));

  // A reset reason of panic or watchdog also counts one panic at boot.
  uint8_t reset_stored = 0;
  CHECK(!mk_panic_guard_boot(&reset_stored, 1) && reset_stored == 1);
  CHECK(!mk_panic_guard_boot(&reset_stored, 1) && reset_stored == 2);
  CHECK(mk_panic_guard_boot(&reset_stored, 1) && reset_stored == 3);

  // nRF52 captured RESETREAS values from before the core clears the
  // register: watchdog (DOG, bit 1) and lockup (bit 3) count; a normal soft
  // reset (SREQ, bit 2), pin reset (bit 0) or power-on (0) do not.
  CHECK(!mk_panic_guard_nrf_reset(0));
  CHECK(!mk_panic_guard_nrf_reset(1u << 0));
  CHECK(!mk_panic_guard_nrf_reset(1u << 2));
  CHECK(mk_panic_guard_nrf_reset(1u << 1));
  CHECK(mk_panic_guard_nrf_reset(1u << 3));
  uint8_t captured = 0;
  CHECK(!mk_panic_guard_boot(&captured, mk_panic_guard_nrf_reset(1u << 2)) && captured == 0);
  CHECK(!mk_panic_guard_boot(&captured, mk_panic_guard_nrf_reset(1u << 1)) && captured == 1);
  CHECK(!mk_panic_guard_boot(&captured, mk_panic_guard_nrf_reset(1u << 3)) && captured == 2);
  CHECK(mk_panic_guard_boot(&captured, mk_panic_guard_nrf_reset(1u << 1)) && captured == 3);

  // The count saturates instead of wrapping.
  CHECK(mk_panic_guard_panic(255, 0) == 255);

  // A 10 minute run clears the counter, and a panic after it does not count.
  CHECK(!mk_panic_guard_clear(MK_PANIC_RUN_MS - 1));
  CHECK(mk_panic_guard_clear(MK_PANIC_RUN_MS));
  CHECK(!mk_panic_guard_clear(0));
  CHECK(mk_panic_guard_panic(2, MK_PANIC_RUN_MS - 1) == 3);
  CHECK(mk_panic_guard_panic(2, MK_PANIC_RUN_MS) == 0);
}

static void test_storage_fault_reply() {
  // HELLO faults is frame byte 30, STATUS faults frame byte 43.
  uint8_t hello[44];
  memset(hello, 0, sizeof hello);
  hello[0] = 0x50;
  hello[1] = 0x01;
  hello[3] = 0;
  hello[30] = 2;
  CHECK(mk_companion_mark_storage_fault(hello, sizeof hello) == 1);
  CHECK(hello[30] == 3);
  // Short or failed frames are not touched.
  uint8_t short_hello[30];
  memset(short_hello, 0, sizeof short_hello);
  short_hello[0] = 0x50;
  short_hello[1] = 0x01;
  CHECK(mk_companion_mark_storage_fault(short_hello, sizeof short_hello) == 0);

  uint8_t status[44];
  memset(status, 0, sizeof status);
  status[0] = 0x50;
  status[1] = 0x02;
  status[43] = 2;
  CHECK(mk_companion_mark_storage_fault(status, sizeof status) == 1);
  CHECK(status[43] == 3);
  status[3] = 4;  // BAD_FRAME, not OK
  status[43] = 0;
  CHECK(mk_companion_mark_storage_fault(status, sizeof status) == 0);
  CHECK(status[43] == 0);
  uint8_t other[44];
  memset(other, 0, sizeof other);
  other[0] = 0x50;
  other[1] = 0x06;
  CHECK(mk_companion_mark_storage_fault(other, sizeof other) == 0);
}

static void test_journal_space() {
  const uint32_t need = 65536;
  // Empty journal: the raw free space must hold the whole journal.
  CHECK(mk_companion_journal_space_ok(need, 0, 0, need));
  CHECK(!mk_companion_journal_space_ok(need - 1, 0, 0, need));
  // A filled journal: its current files already hold that much space and
  // count as free, so a full filesystem with a full journal still fits.
  CHECK(mk_companion_journal_space_ok(0, 32768, 32768, need));
  CHECK(mk_companion_journal_space_ok(6000, 30000, 30000, need));
  CHECK(!mk_companion_journal_space_ok(0, 32768, 32767, need));
  CHECK(!mk_companion_journal_space_ok(5000, 30000, 30000, need));
  // Half the journal present and no free space is not enough.
  CHECK(!mk_companion_journal_space_ok(0, 32768, 0, need));
}

struct journal_fake {
  int32_t results[3];
  int inits;
  int wipes;
  int32_t wipe_result;
  int order[8];
  int steps;
};

static int32_t jf_init(void *ctx) {
  journal_fake *f = (journal_fake *)ctx;
  f->order[f->steps++] = 'i';
  return f->results[f->inits++];
}

static int32_t jf_wipe(void *ctx) {
  journal_fake *f = (journal_fake *)ctx;
  f->order[f->steps++] = 'w';
  f->wipes++;
  return f->wipe_result;
}

static int32_t journal_run(journal_fake *f, bool *wiped) {
  return mk_companion_init_journal(jf_init, jf_wipe, f, wiped);
}

static void test_journal_init_fallback() {
  bool wiped = true;

  // A good open is not wiped and not repeated.
  journal_fake ok = {{MK_OK, 0, 0}, 0, 0, 0, {0}, 0};
  CHECK(journal_run(&ok, &wiped) == MK_OK && !wiped);
  CHECK(ok.inits == 1 && ok.wipes == 0);

  // -7 wipes the journal region once and opens again, in that order.
  journal_fake bad = {{MK_ERR_STORAGE, MK_OK, 0}, 0, 0, 0, {0}, 0};
  CHECK(MK_ERR_STORAGE == -7);
  CHECK(journal_run(&bad, &wiped) == MK_OK && wiped);
  CHECK(bad.inits == 2 && bad.wipes == 1);
  CHECK(bad.steps == 3 && bad.order[0] == 'i' && bad.order[1] == 'w' && bad.order[2] == 'i');

  // A second -7 is returned: one retry only.
  journal_fake twice = {{MK_ERR_STORAGE, MK_ERR_STORAGE, MK_OK}, 0, 0, 0, {0}, 0};
  CHECK(journal_run(&twice, &wiped) == MK_ERR_STORAGE && wiped);
  CHECK(twice.inits == 2 && twice.wipes == 1);

  // A wipe that fails leaves the first error and no second open.
  journal_fake stuck = {{MK_ERR_STORAGE, MK_OK, 0}, 0, 0, -1, {0}, 0};
  CHECK(journal_run(&stuck, &wiped) == MK_ERR_STORAGE && !wiped);
  CHECK(stuck.inits == 1 && stuck.wipes == 1);

  // Any other error is final and wipes nothing: a bad argument or a newer
  // record version says nothing about the journal.
  const int32_t others[] = {MK_ERR_ARG, MK_ERR_ABI, MK_ERR_STATE, MK_ERR_VERSION};
  for (size_t i = 0; i < sizeof others / sizeof others[0]; i++) {
    journal_fake o = {{others[i], MK_OK, 0}, 0, 0, 0, {0}, 0};
    CHECK(journal_run(&o, &wiped) == others[i] && !wiped);
    CHECK(o.inits == 1 && o.wipes == 0);
  }
}

static void test_clock_forward() {
  const uint32_t rtc = 1790000100u;
  // SET_CLOCK earlier than the RTC, or equal: no change.
  CHECK(mk_clock_forward(rtc, rtc - 1) == 0);
  CHECK(mk_clock_forward(rtc, rtc - 3600) == 0);
  CHECK(mk_clock_forward(rtc, rtc) == 0);
  // Later than the RTC moves it forwards.
  CHECK(mk_clock_forward(rtc, rtc + 1) == rtc + 1);
  CHECK(mk_clock_forward(rtc, rtc + 86400) == rtc + 86400);
  // From an unset/zero RTC any later time is adopted; zero is no change.
  CHECK(mk_clock_forward(0, 1790000200u) == 1790000200u);
  CHECK(mk_clock_forward(rtc, 0) == 0);
  CHECK(mk_clock_forward(0, 0) == 0);
}

// A journal file on a fake filesystem that counts platform reads.
struct fake_journal {
  uint8_t data[2][8192];
  uint32_t len[2];
  int fills;
  int fail;
};

static bool fake_fill(void *ctx, uint8_t file, uint32_t off, uint8_t *buf, uint32_t want) {
  fake_journal *j = (fake_journal *)ctx;
  j->fills++;
  if (j->fail || off + want > j->len[file]) return false;
  memcpy(buf, j->data[file] + off, want);
  return true;
}

static int32_t fake_size(void *ctx, uint8_t file) {
  return (int32_t)((fake_journal *)ctx)->len[file];
}

static void test_journal_read_cache() {
  static fake_journal j;
  memset(&j, 0, sizeof j);
  for (uint32_t i = 0; i < 6000; i++) j.data[0][i] = (uint8_t)(i * 7 + 3);
  j.len[0] = 6000;
  for (uint32_t i = 0; i < 100; i++) j.data[1][i] = (uint8_t)(255 - i);
  j.len[1] = 100;
  uint8_t buf[512];
  mk_jcache c;
  mk_jcache_init(&c, buf, sizeof buf);

  // The core's start-up scan: per record a 6-byte header, body chunks of 64
  // and a 4-byte CRC. Every byte matches, and the reads cost one platform
  // read per 512-byte window, not one per call (spec #343: 1800 file opens
  // made a 30 KB journal take over a minute to start).
  uint32_t off = 16;
  int calls = 0;
  bool same = true;
  while (off + 80 <= 6000) {
    uint8_t part[64];
    uint32_t pieces[4] = {6, 64, 6, 4};
    for (int k = 0; k < 4; k++) {
      CHECK(mk_jcache_read(&c, 0, off, part, pieces[k], fake_size, fake_fill, &j) == 0);
      calls++;
      for (uint32_t b = 0; b < pieces[k]; b++) same = same && part[b] == j.data[0][off + b];
      off += pieces[k];
    }
  }
  CHECK(same);
  CHECK(calls > 250);
  CHECK(j.fills <= 6000 / 512 + 1);

  // A read spanning two windows, and the other file, are right.
  uint8_t span[40];
  CHECK(mk_jcache_read(&c, 0, 1010, span, sizeof span, fake_size, fake_fill, &j) == 0);
  CHECK(memcmp(span, j.data[0] + 1010, sizeof span) == 0);
  CHECK(mk_jcache_read(&c, 1, 90, span, 10, fake_size, fake_fill, &j) == 0);
  CHECK(memcmp(span, j.data[1] + 90, 10) == 0);

  // Past the end is an error, and so is a failed platform read.
  CHECK(mk_jcache_read(&c, 1, 95, span, 10, fake_size, fake_fill, &j) == -1);
  CHECK(mk_jcache_read(&c, 0, 6000, span, 1, fake_size, fake_fill, &j) == -1);
  j.fail = 1;
  CHECK(mk_jcache_read(&c, 0, 4000, span, 4, fake_size, fake_fill, &j) == -1);
  j.fail = 0;

  // An append is read after it: dropping the window refetches.
  CHECK(mk_jcache_read(&c, 1, 0, span, 4, fake_size, fake_fill, &j) == 0);
  j.data[1][100] = 0xAB;
  j.len[1] = 101;
  mk_jcache_drop(&c, 1);
  CHECK(mk_jcache_read(&c, 1, 100, span, 1, fake_size, fake_fill, &j) == 0 && span[0] == 0xAB);
  // A reset file reads as empty.
  CHECK(mk_jcache_read(&c, 1, 0, span, 4, fake_size, fake_fill, &j) == 0);
  j.len[1] = 0;
  mk_jcache_drop(&c, 1);
  CHECK(mk_jcache_read(&c, 1, 0, span, 4, fake_size, fake_fill, &j) == -1);
}

int main() {
  test_journal_init_fallback();
  test_route_per_link();
  test_handshake_ends_only_that_link();
  test_session_opens_only_on_accepted_hello();
  test_disconnect_ends_only_that_link();
  test_hold_and_take();
  test_clock_rtc_counts();
  test_clock_trusted_sources();
  test_clock_gps_only_on_fix();
  test_clock_change_rechecks();
  test_panic_guard();
  test_storage_fault_reply();
  test_journal_space();
  test_clock_forward();
  test_journal_read_cache();
  if (failures) {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("companion tests passed\n");
  return 0;
}

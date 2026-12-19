// Host tests of meshkeep/companion/tap.cpp and clock.cpp. Plain C++11, no
// Arduino, no clock reads or waits.
#include <stdio.h>
#include <string.h>

#include "clock.h"
#include "companion.h"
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
  const uint32_t build = 1790000000u;
  // No setCurrentTime seen: behind or equal to the build time is unset;
  // strictly later counts as set (hardware RTC chip or GPS).
  CHECK(mk_clock_rtc_counts(build - 1, build, 0) == 0);
  CHECK(mk_clock_rtc_counts(0, build, 0) == 0);
  CHECK(mk_clock_rtc_counts(build, build, 0) == 0);
  CHECK(mk_clock_rtc_counts(build + 1, build, 0) == 1);
  // setCurrentTime seen since boot always counts as set.
  CHECK(mk_clock_rtc_counts(build - 1, build, 1) == 1);
  CHECK(mk_clock_rtc_counts(0, build, 1) == 1);
  CHECK(mk_clock_rtc_counts(build, build, 1) == 1);
  CHECK(mk_clock_rtc_counts(build + 1, build, 1) == 1);
  // Any non-zero reading later than a zero build time counts.
  CHECK(mk_clock_rtc_counts(0, 0, 0) == 0);
  CHECK(mk_clock_rtc_counts(1, 0, 0) == 1);
}

static void test_panic_guard() {
  // Each short boot stores the incremented count. Three short boots in a
  // row store 1, 2 and 3; the next boot trips the guard.
  uint8_t stored = 0;
  for (int boot = 1; boot <= 3; boot++) {
    CHECK(!mk_panic_guard_trip(stored));
    stored = mk_panic_guard_next(stored);
    CHECK(stored == boot);
  }
  // Three in a row trips it.
  CHECK(mk_panic_guard_trip(stored));
  CHECK(!mk_panic_guard_trip(2));
  // A boot that starts over after the move stores 1 again.
  stored = mk_panic_guard_next(0);
  CHECK(stored == 1 && !mk_panic_guard_trip(stored));
  // The count saturates instead of wrapping.
  CHECK(mk_panic_guard_next(255) == 255);
  // A 10 minute run clears the counter.
  CHECK(!mk_panic_guard_clear(MK_PANIC_RUN_MS - 1));
  CHECK(mk_panic_guard_clear(MK_PANIC_RUN_MS));
  CHECK(!mk_panic_guard_clear(0));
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

int main() {
  test_route_per_link();
  test_handshake_ends_only_that_link();
  test_session_opens_only_on_accepted_hello();
  test_disconnect_ends_only_that_link();
  test_hold_and_take();
  test_clock_rtc_counts();
  test_panic_guard();
  test_journal_space();
  test_clock_forward();
  if (failures) {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("companion tests passed\n");
  return 0;
}

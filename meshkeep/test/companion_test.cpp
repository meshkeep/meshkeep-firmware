// Host tests of meshkeep/companion/tap.cpp and clock.cpp. Plain C++11, no
// Arduino, no clock reads or waits.
#include <stdio.h>
#include <string.h>

#include "clock.h"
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

    // A later push for the closed link is held but not sent until a new
    // session opens on that link.
    const uint8_t later_push[] = {0xD0, 0x01, 0x09, 0xAA};
    CHECK(mk_tap_hold(&a, later_push, sizeof later_push, 0) == 1);
    CHECK(mk_tap_take(&a, 0, out, sizeof out, &n, &flags) == 0);
    open_session(&a);
    CHECK(b.session_open == 1);
    CHECK(mk_tap_take(&a, 0, out, sizeof out, &n, &flags) == 1);
    CHECK(n == sizeof later_push && memcmp(out, later_push, n) == 0);
    CHECK(a.held_len == 0);

    // Link B still sends its frame with its flags.
    CHECK(mk_tap_take(&b, 0, out, sizeof out, &n, &flags) == 1);
    CHECK(n == sizeof held_b && memcmp(out, held_b, n) == 0);
    CHECK(flags == MK_PROTO_WIPE);
  }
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
  test_disconnect_ends_only_that_link();
  test_hold_and_take();
  test_clock_rtc_counts();
  test_clock_forward();
  if (failures) {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("companion tests passed\n");
  return 0;
}

#include "MkSerialTap.h"

#include "companion.h"

MkSerialTap::MkSerialTap(BaseSerialInterface &real, uint8_t transport, uint8_t client)
    : _real(real) {
  mk_tap_init(&_tap, transport, client);
  mk_companion_add_tap(this);
}

void MkSerialTap::enable() {
  _real.enable();
}

void MkSerialTap::disable() {
  _real.disable();
}

bool MkSerialTap::isEnabled() const {
  return _real.isEnabled();
}

bool MkSerialTap::isConnected() const {
  return _real.isConnected();
}

void MkSerialTap::loop() {
  _real.loop();
}

bool MkSerialTap::isWriteBusy() const {
  return _real.isWriteBusy();
}

size_t MkSerialTap::writeFrame(const uint8_t src[], size_t len) {
  return _real.writeFrame(src, len);
}

size_t MkSerialTap::checkRecvFrame(uint8_t dest[]) {
  size_t n = _real.checkRecvFrame(dest);
  if (n == 0) return 0;
  if (!mk_companion_running()) return n;
  int is_meshkeep = mk_companion_proto_rx(_tap.transport, _tap.client, dest, n);
  int r = mk_tap_route(&_tap, dest, n, is_meshkeep);
  if (r == MK_TAP_PASS_END) mk_companion_proto_end(_tap.transport, _tap.client);
  if (r == MK_TAP_SWALLOW) return 0;
  return n;
}

void MkSerialTap::pump() {
  if (mk_tap_connected(&_tap, _real.isConnected() ? 1 : 0)) {
    mk_companion_proto_end(_tap.transport, _tap.client);
  }
  if (!mk_companion_running()) return;
  if (_tap.held_len == 0 || !_real.isConnected() || _real.isWriteBusy()) return;
  uint8_t frame[MK_PROTO_FRAME_MAX];
  size_t len = 0;
  uint8_t flags = 0;
  if (!mk_tap_take(&_tap, 0, frame, sizeof frame, &len, &flags)) return;
  if (_real.writeFrame(frame, len) != len) {
    // The link's send queue was full: hold the frame for the next pass.
    mk_tap_hold(&_tap, frame, len, flags);
  }
}

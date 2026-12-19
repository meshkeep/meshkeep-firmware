// One companion client link: wraps a stock BaseSerialInterface and adds the
// per-link Meshkeep tap (meshkeep/companion/tap.h). Meshkeep frames are
// swallowed, stock frames pass to upstream untouched; replies and pushes
// leave through the tap that owns the session, one held frame at a time.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <helpers/BaseSerialInterface.h>

#include "tap.h"

class MkSerialTap : public BaseSerialInterface {
  BaseSerialInterface &_real;
  struct mk_tap _tap;

public:
  MkSerialTap(BaseSerialInterface &real, uint8_t transport, uint8_t client = 0);

  uint8_t transport() const { return _tap.transport; }
  uint8_t client() const { return _tap.client; }
  struct mk_tap *state() { return &_tap; }
  bool has_held() const { return _tap.held_len != 0; }

  // Notes the link's connected state (ending its session on a drop) and
  // sends a held frame when the link is connected and not busy.
  void pump();

  void enable() override;
  void disable() override;
  bool isEnabled() const override;
  bool isConnected() const override;
  void loop() override;
  bool isWriteBusy() const override;
  size_t writeFrame(const uint8_t src[], size_t len) override;
  size_t checkRecvFrame(uint8_t dest[]) override;
};

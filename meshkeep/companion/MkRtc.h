// Wrapper round the board's RTC that notes whether setCurrentTime has been
// called since the companion started watching it (mk_companion_set_rtc,
// after MeshCore's begin(), whose set from the contacts is a lower bound
// only; spec #343). The companion firmware uses that, with the image build
// time, to decide whether the RTC counts as set for mk_now.unix_s
// (companion protocol, SET_CLOCK). Plain C++.
#pragma once

#include <stdint.h>

#include <Mesh.h>

#include "clock.h"

class MkRtc : public mesh::RTCClock {
  mesh::RTCClock &_inner;
  mk_clock_sets _sets;

public:
  explicit MkRtc(mesh::RTCClock &inner) : _inner(inner), _sets() {}

  uint32_t getCurrentTime() override { return _inner.getCurrentTime(); }

  void setCurrentTime(uint32_t time) override {
    mk_clock_sets_note(&_sets);
    _inner.setCurrentTime(time);
  }

  void tick() override { _inner.tick(); }

  // From now on a setCurrentTime counts.
  void watch() { mk_clock_sets_watch(&_sets); }

  bool saw_set() const { return _sets.saw_set != 0; }
};

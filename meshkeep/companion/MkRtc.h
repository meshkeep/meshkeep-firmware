// Wrapper round the board's RTC that notes whether setCurrentTime has been
// called since boot. The companion firmware uses that, with the image build
// time, to decide whether the RTC counts as set for mk_now.unix_s
// (companion protocol, SET_CLOCK). Plain C++.
#pragma once

#include <stdint.h>

#include <Mesh.h>

class MkRtc : public mesh::RTCClock {
  mesh::RTCClock &_inner;
  bool _saw_set;

public:
  explicit MkRtc(mesh::RTCClock &inner) : _inner(inner), _saw_set(false) {}

  uint32_t getCurrentTime() override { return _inner.getCurrentTime(); }

  void setCurrentTime(uint32_t time) override {
    _saw_set = true;
    _inner.setCurrentTime(time);
  }

  void tick() override { _inner.tick(); }

  bool saw_set() const { return _saw_set; }
};

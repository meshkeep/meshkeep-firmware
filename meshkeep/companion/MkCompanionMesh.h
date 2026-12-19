// The companion's MyMesh: every raw packet also goes to the core, the
// core's packets go out through the companion's own queue at the priority
// upstream gives a companion's own channel message, and a packet's actual
// transmission is reported to the core (D7, D10).
#pragma once

#include "MyMesh.h"

class MkCompanionMesh : public MyMesh {
  mesh::Packet *_mk_pending = nullptr;  // the packet in MeshCore's queue
  unsigned long _mk_pending_at = 0;
  uint32_t _mk_handle = 0;
  bool _mk_has_handle = false;

public:
  using MyMesh::MyMesh;

#if defined(MESHKEEP_BENCH)
  // Bench images (bench.h): the build's radio settings replace what prefs
  // loaded, before anything transmits. Not virtual: main.cpp calls it on
  // MkCompanionMesh.
  void begin();
#endif

  // Hands the core's next packet to the queue when nothing else is due.
  void feedMember();

protected:
  void logRxRaw(float snr, float rssi, const uint8_t raw[], int len) override;
  void logTx(mesh::Packet *pkt, int len) override;
  void logTxFail(mesh::Packet *pkt, int len) override;
};

// The repeater with the depot role: every raw packet also goes to the core,
// and the core's packets go out through the repeater's own queue. Repeating
// itself is unchanged and stays under the repeater's settings.
#pragma once

#include "MyMesh.h"

class DepotMesh : public MyMesh {
  mesh::Packet *_mk_pending = nullptr;  // the depot packet in MeshCore's queue
  unsigned long _mk_pending_at = 0;

public:
  using MyMesh::MyMesh;

#if defined(MESHKEEP_BENCH)
  // Bench images (bench.h): the build's radio settings replace whatever prefs
  // were loaded, before anything transmits. Not virtual: main.cpp calls it on
  // DepotMesh.
  void begin(FILESYSTEM *fs);
#endif

  // Hands the core's next packet to the queue when nothing else is due.
  void feedDepot();

  // Remote admin over LoRa: `wifi on [minutes]` and `wifi off` are taken
  // here; wifi secrets are refused. main.cpp gives serial lines to the WiFi
  // manager itself and then calls MyMesh's handleCommand, past this one.
  void handleCommand(uint32_t sender_timestamp, char *command, char *reply) override;

protected:
  void logRxRaw(float snr, float rssi, const uint8_t raw[], int len) override;
  void logTx(mesh::Packet *pkt, int len) override;
  void logTxFail(mesh::Packet *pkt, int len) override;
};

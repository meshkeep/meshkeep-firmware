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

  // Hands the core's next packet to the queue when nothing else is due.
  void feedDepot();

protected:
  void logRxRaw(float snr, float rssi, const uint8_t raw[], int len) override;
  void logTx(mesh::Packet *pkt, int len) override;
  void logTxFail(mesh::Packet *pkt, int len) override;
};

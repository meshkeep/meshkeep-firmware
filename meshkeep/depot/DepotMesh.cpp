#include "DepotMesh.h"

#include "bench.h"
#include "depot.h"
#include "glue.h"
#include "manager.h"

// A depot packet that has left the queue without logTx or logTxFail (dropped
// by the dispatcher) stops holding the next one back after this long.
static const unsigned long PENDING_LIMIT_MS = 60000;

void DepotMesh::logRxRaw(float snr, float rssi, const uint8_t raw[], int len) {
  MyMesh::logRxRaw(snr, rssi, raw, len);
  mk_depot_rx(raw, len, snr, rssi);
}

void DepotMesh::logTx(mesh::Packet *pkt, int len) {
  MyMesh::logTx(pkt, len);
  if (pkt == _mk_pending) _mk_pending = nullptr;
}

void DepotMesh::logTxFail(mesh::Packet *pkt, int len) {
  MyMesh::logTxFail(pkt, len);
  if (pkt == _mk_pending) _mk_pending = nullptr;
}

void DepotMesh::feedDepot() {
  unsigned long now = millis();
  if (_mk_pending != nullptr) {
    if (now - _mk_pending_at < PENDING_LIMIT_MS) return;
    for (int i = 0; i < _mgr->getOutboundTotal(); i++) {
      if (_mgr->getOutboundByIdx(i) == _mk_pending) return;  // still waiting its turn
    }
    _mk_pending = nullptr;
  }
  // One depot packet at a time, and only when nothing else is due: the core
  // keeps its transmit order and MeshCore's pool never fills with ours.
  if (_mgr->getOutboundCount(now) > 0) return;
  mesh::Packet *pkt = obtainNewPacket();
  if (pkt == nullptr) return;
  uint8_t raw[MK_TX_MAX];
  size_t len = 0;
  uint8_t cls = 0;
  if (mk_depot_poll_tx(raw, sizeof raw, &len, &cls) != 1) {
    releasePacket(pkt);
    return;
  }
  if (len > MAX_TRANS_UNIT || !tryParsePacket(pkt, raw, (int)len)) {
    releasePacket(pkt);
    Serial.println("meshkeep: dropped an unparseable packet from the core");
    return;
  }
  getTables()->markSeen(pkt);  // so its echo is not repeated back
  sendPacket(pkt, mk_tx_priority(cls), 0);
  _mk_pending = pkt;
  _mk_pending_at = now;
}

void DepotMesh::handleCommand(uint32_t sender_timestamp, char *command, char *reply) {
  // The reply buffer is 160 bytes on serial and more over LoRa.
#if defined(MESHKEEP_BENCH)
  if (mk_bench_refuses(command)) {
    strcpy(reply, MK_BENCH_REFUSED);
    return;
  }
#endif
  if (mkw_command(command, MKW_LINK_LORA, reply, 160)) return;
  MyMesh::handleCommand(sender_timestamp, command, reply);
}

#if defined(MESHKEEP_BENCH)
void DepotMesh::begin(FILESYSTEM *fs) {
  MyMesh::begin(fs);
  mk_bench_force(*getNodePrefs());
  radio_driver.setParams(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR);
  radio_driver.setTxPower(LORA_TX_POWER);
  updateAdvertTimer();
  updateFloodAdvertTimer();
}
#endif

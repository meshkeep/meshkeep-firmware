#include "MkCompanionMesh.h"

#include "bench.h"
#include "companion.h"
#include "glue.h"

// A core packet that has left the queue without logTx or logTxFail (dropped
// by the dispatcher) stops holding the next one back after this long.
static const unsigned long MK_PENDING_LIMIT_MS = 60000;

void MkCompanionMesh::logRxRaw(float snr, float rssi, const uint8_t raw[], int len) {
  mk_companion_rx(raw, len, snr, rssi);
  MyMesh::logRxRaw(snr, rssi, raw, len);
}

void MkCompanionMesh::logTx(mesh::Packet *pkt, int len) {
  MyMesh::logTx(pkt, len);
  if (pkt == _mk_pending) {
    _mk_pending = nullptr;
    if (_mk_has_handle) mk_companion_transmitted(_mk_handle);
  }
}

void MkCompanionMesh::logTxFail(mesh::Packet *pkt, int len) {
  MyMesh::logTxFail(pkt, len);
  // The packet did not go on air. Clear the pending slot without reporting
  // it transmitted, so the core's own timers resend it.
  if (pkt == _mk_pending) _mk_pending = nullptr;
}

void MkCompanionMesh::feedMember() {
  unsigned long now = millis();
  if (_mk_pending != nullptr) {
    if (now - _mk_pending_at < MK_PENDING_LIMIT_MS) return;
    for (int i = 0; i < _mgr->getOutboundTotal(); i++) {
      if (_mgr->getOutboundByIdx(i) == _mk_pending) return;  // still waiting its turn
    }
    _mk_pending = nullptr;
  }
  // One core packet at a time, and only when nothing else is due: the core
  // keeps its transmit order and MeshCore's pool never fills with ours.
  if (_mgr->getOutboundCount(now) > 0) return;
  mesh::Packet *pkt = obtainNewPacket();
  if (pkt == nullptr) return;
  uint8_t raw[MK_TX_MAX];
  size_t len = 0;
  uint8_t cls = 0;
  uint32_t handle = 0;
  int has_handle = 0;
  if (mk_companion_poll_tx(raw, sizeof raw, &len, &cls, &handle, &has_handle) != 1) {
    releasePacket(pkt);
    return;
  }
  if (len > MAX_TRANS_UNIT || !tryParsePacket(pkt, raw, (int)len)) {
    releasePacket(pkt);
    Serial.println("meshkeep: dropped an unparseable packet from the core");
    return;
  }
  getTables()->markSeen(pkt);  // so its echo is not repeated back
  // Member packets go at priority 1, the priority upstream's Mesh::sendFlood
  // gives a companion's own channel message (src/Mesh.cpp L651-661), with
  // no delay, as mk_tx_priority does for MK_TX_MEMBER.
  sendPacket(pkt, mk_tx_priority(cls), 0);
  _mk_pending = pkt;
  _mk_pending_at = now;
  _mk_handle = handle;
  _mk_has_handle = has_handle != 0;
}

#if defined(MESHKEEP_BENCH)
void MkCompanionMesh::begin() {
  MyMesh::begin();
  mk_bench_force_companion(*getNodePrefs());
  radio_driver.setParams(LORA_FREQ, LORA_BW, LORA_SF, LORA_CR);
  radio_driver.setTxPower(LORA_TX_POWER);
  Serial.println(mk_bench_banner_companion);
}
#endif

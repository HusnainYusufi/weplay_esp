#include "Records.h"

#include "Codec.h"

namespace wp {

namespace {
constexpr uint8_t kTxnVersion = 1;
constexpr uint8_t kCardVersion = 1;
constexpr uint8_t kMetaVersion = 1;
}  // namespace

size_t encodeTxn(const TxnRecord& r, uint8_t* out, size_t cap) {
  ByteWriter w(out, cap);
  w.u8(kTxnVersion);
  w.u8(static_cast<uint8_t>(r.kind));
  w.u8(static_cast<uint8_t>(r.state));
  w.u8(r.synced ? 1 : 0);
  w.u32(r.seq);
  w.text(r.txnId, sizeof(r.txnId));
  w.text(r.card.number, sizeof(r.card.number));
  w.u32(r.itemId);
  w.i32(r.amountMinor);
  w.u32(r.createdEpoch);
  w.i32(r.board);
  w.i32(r.dispensed);
  w.i32(r.etickets);
  return w.finishWithCrc();
}

bool decodeTxn(const uint8_t* in, size_t len, TxnRecord& out) {
  ByteReader r(in, len);
  if (!r.ok() || r.u8() != kTxnVersion) return false;
  TxnRecord t;
  uint8_t kind = r.u8();
  uint8_t state = r.u8();
  t.synced = r.u8() != 0;
  t.seq = r.u32();
  r.text(t.txnId, sizeof(t.txnId));
  r.text(t.card.number, sizeof(t.card.number));
  t.itemId = r.u32();
  t.amountMinor = r.i32();
  t.createdEpoch = r.u32();
  t.board = r.i32();
  t.dispensed = r.i32();
  t.etickets = r.i32();
  if (!r.ok() || kind < 1 || kind > 2 || state < 1 || state > 3) return false;
  t.kind = static_cast<TxnRecord::Kind>(kind);
  t.state = static_cast<TxnRecord::State>(state);
  out = t;
  return true;
}

size_t encodeCard(const CardEntry& e, uint8_t* out, size_t cap) {
  ByteWriter w(out, cap);
  w.u8(kCardVersion);
  w.u8(e.offlineEligible ? 1 : 0);
  w.u8(e.offlinePlays);
  w.u8(0);  // reserved
  w.text(e.card.number, sizeof(e.card.number));
  w.i32(e.balanceMinor);
  w.i32(e.pendingMinor);
  w.u32(e.onlineEpoch);
  return w.finishWithCrc();
}

bool decodeCard(const uint8_t* in, size_t len, CardEntry& out) {
  ByteReader r(in, len);
  if (!r.ok() || r.u8() != kCardVersion) return false;
  CardEntry e;
  e.offlineEligible = r.u8() != 0;
  e.offlinePlays = r.u8();
  r.u8();
  r.text(e.card.number, sizeof(e.card.number));
  e.balanceMinor = r.i32();
  e.pendingMinor = r.i32();
  e.onlineEpoch = r.u32();
  if (!r.ok()) return false;
  out = e;
  return true;
}

size_t encodeMeta(const Meta& m, uint8_t* out, size_t cap) {
  ByteWriter w(out, cap);
  w.u8(kMetaVersion);
  w.u32(m.lastEpoch);
  w.u32(0);  // reserved
  return w.finishWithCrc();
}

bool decodeMeta(const uint8_t* in, size_t len, Meta& out) {
  ByteReader r(in, len);
  if (!r.ok() || r.u8() != kMetaVersion) return false;
  Meta m;
  m.lastEpoch = r.u32();
  r.u32();
  if (!r.ok()) return false;
  out = m;
  return true;
}

}  // namespace wp

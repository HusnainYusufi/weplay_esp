#pragma once
#include <stddef.h>
#include <stdint.h>

#include "CardFrame.h"

namespace wp {

// One entry of the transaction journal: a play or a ticket redemption that
// the server must end up agreeing with. A record is written to flash before
// anything irreversible happens (a debit request leaves the device, or the
// coin line pulses) and deleted only once the server has acknowledged it.
struct TxnRecord {
  enum class Kind : uint8_t { Play = 1, Redemption = 2 };
  enum class State : uint8_t {
    // A debit request may be in flight; the ride has not started. Found at
    // boot, it means power was lost mid-request: it becomes Cancelled.
    Pending = 1,
    // The ride was (or is being) given. The server must record the play.
    Committed = 2,
    // No ride was given. The server must not keep any debit for this id.
    Cancelled = 3,
  };

  static constexpr size_t kIdLen = 36;  // UUID text

  uint32_t seq = 0;  // journal order; also picks the file and slot on flash
  Kind kind = Kind::Play;
  State state = State::Pending;
  bool synced = false;  // the server already knows the final outcome
  char txnId[kIdLen + 1] = {};
  CardId card;
  uint32_t itemId = 0;
  int32_t amountMinor = 0;
  uint32_t createdEpoch = 0;  // 0 if the clock was unknown
  int32_t board = 0;          // redemption counts
  int32_t dispensed = 0;
  int32_t etickets = 0;
};

// What the terminal last learned about a card, for offline decisions.
struct CardEntry {
  CardId card;
  int32_t balanceMinor = 0;   // the server's balance after its last answer
  int32_t pendingMinor = 0;   // offline plays not yet accepted by the server
  uint32_t onlineEpoch = 0;   // when the server last answered for this card
  uint8_t offlinePlays = 0;   // plays approved offline since then
  bool offlineEligible = false;  // money-balance card the server approved

  // What the card can still spend here: the server's balance less what the
  // server has not been told about yet.
  int32_t availableMinor() const { return balanceMinor - pendingMinor; }
};

struct Meta {
  uint32_t lastEpoch = 0;  // last clock estimate, to resume after a reboot
};

constexpr size_t kTxnRecordSize = 100;
constexpr size_t kCardEntrySize = 47;
constexpr size_t kMetaSize = 13;

size_t encodeTxn(const TxnRecord& r, uint8_t* out, size_t cap);
bool decodeTxn(const uint8_t* in, size_t len, TxnRecord& out);
size_t encodeCard(const CardEntry& e, uint8_t* out, size_t cap);
bool decodeCard(const uint8_t* in, size_t len, CardEntry& out);
size_t encodeMeta(const Meta& m, uint8_t* out, size_t cap);
bool decodeMeta(const uint8_t* in, size_t len, Meta& out);

}  // namespace wp

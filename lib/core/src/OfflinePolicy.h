#pragma once
#include <stdint.h>

#include "Records.h"

namespace wp {

struct OfflineLimits {
  uint32_t maxAgeS;   // the card's balance must have been confirmed this recently
  uint8_t maxPlays;   // plays per card before it must be seen online again
};

enum class OfflineDecision : uint8_t {
  Approve,
  NoClock,      // the terminal does not know the time, so cannot judge age
  UnknownCard,  // never approved online here (or evicted)
  NotEligible,  // not a money-balance card (e.g. attempts) or blocked
  Stale,        // balance older than maxAgeS
  PlayLimit,    // already used maxPlays offline
  LowBalance,   // cached balance below the price; the play is refused
};

// Decides a tap while the server cannot be reached. Balances live on the
// server, so an offline play is credit given on trust and settled later;
// these limits bound how much a terminal can give away during an outage.
OfflineDecision decideOffline(const CardEntry* entry, int32_t priceMinor,
                              bool clockValid, uint32_t nowEpoch,
                              const OfflineLimits& limits);

// The cache entry after an offline play is approved.
void applyOfflinePlay(CardEntry& entry, int32_t priceMinor);

}  // namespace wp

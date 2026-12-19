#include "OfflinePolicy.h"

namespace wp {

OfflineDecision decideOffline(const CardEntry* entry, int32_t priceMinor,
                              bool clockValid, uint32_t nowEpoch,
                              const OfflineLimits& limits) {
  if (!clockValid) return OfflineDecision::NoClock;
  if (entry == nullptr) return OfflineDecision::UnknownCard;
  if (!entry->offlineEligible) return OfflineDecision::NotEligible;
  // A clock behind the entry (e.g. restored after a reboot) counts as age 0.
  uint32_t age = nowEpoch > entry->onlineEpoch ? nowEpoch - entry->onlineEpoch : 0;
  if (age > limits.maxAgeS) return OfflineDecision::Stale;
  if (entry->offlinePlays >= limits.maxPlays) return OfflineDecision::PlayLimit;
  if (entry->availableMinor() < priceMinor) return OfflineDecision::LowBalance;
  return OfflineDecision::Approve;
}

void applyOfflinePlay(CardEntry& entry, int32_t priceMinor) {
  entry.pendingMinor += priceMinor;
  if (entry.offlinePlays < 0xFF) ++entry.offlinePlays;
}

}  // namespace wp

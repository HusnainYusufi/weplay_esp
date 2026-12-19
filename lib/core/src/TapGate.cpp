#include "TapGate.h"

namespace wp {

bool TapGate::onRead(const CardId& card, uint32_t nowMs, bool ready) {
  const bool stillInField =
      !seen_.empty() && card == seen_ && nowMs - seenMs_ < config_.presenceGapMs;
  seen_ = card;
  seenMs_ = nowMs;
  if (stillInField || !ready) return false;
  if (!handled_.empty() && card == handled_ &&
      nowMs - handledMs_ < config_.cooldownMs) {
    return false;
  }
  return true;
}

void TapGate::onHandled(const CardId& card, uint32_t nowMs) {
  handled_ = card;
  handledMs_ = nowMs;
}

}  // namespace wp

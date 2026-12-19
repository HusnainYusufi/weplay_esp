#include "Clock.h"

namespace wp {

void Clock::sync(uint32_t epoch, uint32_t nowMs) {
  anchorEpoch_ = epoch;
  anchorMs_ = nowMs;
  valid_ = true;
  synced_ = true;
}

void Clock::restore(uint32_t epoch, uint32_t nowMs) {
  if (synced_ || epoch == 0) return;
  anchorEpoch_ = epoch;
  anchorMs_ = nowMs;
  valid_ = true;
}

uint32_t Clock::now(uint32_t nowMs) {
  if (!valid_) return 0;
  int32_t elapsedMs = static_cast<int32_t>(nowMs - anchorMs_);
  if (elapsedMs < 0) return anchorEpoch_;  // a `now` read before the last sync
  uint32_t elapsedS = static_cast<uint32_t>(elapsedMs) / 1000;
  anchorEpoch_ += elapsedS;
  anchorMs_ += elapsedS * 1000;
  return anchorEpoch_;
}

}  // namespace wp

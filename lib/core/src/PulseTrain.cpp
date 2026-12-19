#include "PulseTrain.h"

namespace wp {

void PulseTrain::start(uint8_t pin1, uint8_t pin2, uint16_t pulseMs, uint8_t pulses,
                       uint32_t nowMs) {
  pin1_ = pin1;
  pin2_ = pin2;
  pulseMs_ = pulseMs;
  phase_ = 0;
  phases_ = static_cast<uint16_t>(pulses * (pin2 == kNoPin ? 2 : 4));
  phaseStartMs_ = nowMs;
  running_ = phases_ > 0;
}

bool PulseTrain::tick(uint32_t nowMs) {
  if (!running_) return false;
  // Signed: a timestamp taken before the phase began (a caller's stale
  // `now`) is "not yet elapsed", never a wrapped-around huge interval.
  if (static_cast<int32_t>(nowMs - phaseStartMs_) < static_cast<int32_t>(pulseMs_)) return true;
  // Next phase starts now, not when this one was due: a late tick lengthens
  // the phase that was running instead of eating into the next.
  phaseStartMs_ = nowMs;
  if (++phase_ >= phases_) running_ = false;
  return running_;
}

uint8_t PulseTrain::highPin() const {
  if (!running_) return kNoPin;
  uint16_t perRound = pin2_ == kNoPin ? 2 : 4;
  uint16_t step = phase_ % perRound;
  if (step == 0) return pin1_;
  if (step == 2) return pin2_;
  return kNoPin;
}

}  // namespace wp

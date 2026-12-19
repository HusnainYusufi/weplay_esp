#pragma once
#include <stdint.h>

#include "RideConfig.h"

namespace wp {

// The coin-line sequence the ride's controller counts as credit, without
// blocking the loop. Each round is: pin1 high, pin1 low, pin2 high, pin2 low,
// every phase pulseMs long (the original's sequence). With no pin2 its two
// phases are skipped.
//
// A phase ends only after it has lasted its full length, measured from when
// it actually began: a stalled loop stretches a pulse but can never shorten
// or skip one, so the controller always sees every coin.
class PulseTrain {
 public:
  void start(uint8_t pin1, uint8_t pin2, uint16_t pulseMs, uint8_t pulses, uint32_t nowMs);
  // Advances the sequence. Returns true while it is still running.
  bool tick(uint32_t nowMs);
  // The pin that must be high now, or kNoPin. At most one is high at a time.
  uint8_t highPin() const;
  bool running() const { return running_; }
  void abort() { running_ = false; }

 private:
  uint8_t pin1_ = kNoPin;
  uint8_t pin2_ = kNoPin;
  uint16_t pulseMs_ = 0;
  uint16_t phase_ = 0;
  uint16_t phases_ = 0;
  uint32_t phaseStartMs_ = 0;
  bool running_ = false;
};

}  // namespace wp

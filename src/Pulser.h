#pragma once
#include <stdint.h>

#include "PulseTrain.h"

// Drives the coin lines from a PulseTrain. Lines are active high and held
// low at all other times.
class Pulser {
 public:
  // Claims the pins as outputs, driven low. Safe to call again with new pins.
  void attach(uint8_t pin1, uint8_t pin2);
  void start(uint16_t pulseMs, uint8_t pulses, uint32_t nowMs);
  // Returns true while pulsing.
  bool tick(uint32_t nowMs);
  void abort();

 private:
  void drive();
  uint8_t pin1_ = wp::kNoPin;
  uint8_t pin2_ = wp::kNoPin;
  wp::PulseTrain train_;
};

#include "Pulser.h"

#include <Arduino.h>

namespace {
void claim(uint8_t pin) {
  if (pin == wp::kNoPin) return;
  digitalWrite(pin, LOW);
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
}
}  // namespace

void Pulser::attach(uint8_t pin1, uint8_t pin2) {
  abort();
  // Pins no longer used stay driven low: a released line would float and
  // the ride's controller could count noise as coins.
  pin1_ = pin1;
  pin2_ = pin2;
  claim(pin1_);
  claim(pin2_);
}

void Pulser::start(uint16_t pulseMs, uint8_t pulses, uint32_t nowMs) {
  train_.start(pin1_, pin2_, pulseMs, pulses, nowMs);
  drive();
}

bool Pulser::tick(uint32_t nowMs) {
  bool running = train_.tick(nowMs);
  drive();
  return running;
}

void Pulser::abort() {
  train_.abort();
  drive();
}

void Pulser::drive() {
  uint8_t high = train_.highPin();
  if (pin1_ != wp::kNoPin) digitalWrite(pin1_, high == pin1_ ? HIGH : LOW);
  if (pin2_ != wp::kNoPin) digitalWrite(pin2_, high == pin2_ ? HIGH : LOW);
}

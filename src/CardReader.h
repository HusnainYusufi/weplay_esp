#pragma once
#include <SoftwareSerial.h>

#include "CardFrame.h"

// The 125 kHz reader on GPIO2 (receive only; GPIO0 held high as its TX).
class CardReader {
 public:
  void begin();
  // Reads what has arrived; stops at the first complete or broken frame.
  wp::CardFrameParser::Event poll();
  const wp::CardId& card() const { return parser_.card(); }
  // Drops everything received so far, so frames read while the terminal
  // was busy never turn into taps later.
  void discard();

 private:
  SoftwareSerial serial_;
  wp::CardFrameParser parser_;
};

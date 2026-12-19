#include "CardReader.h"

#include "config.h"

void CardReader::begin() {
  serial_.begin(cfg::kCardBaud, SWSERIAL_8N1, cfg::kCardRxPin, -1, false, 64);
}

wp::CardFrameParser::Event CardReader::poll() {
  while (serial_.available() > 0) {
    auto event = parser_.feed(static_cast<uint8_t>(serial_.read()));
    if (event != wp::CardFrameParser::Event::None) return event;
  }
  return wp::CardFrameParser::Event::None;
}

void CardReader::discard() {
  while (serial_.available() > 0) serial_.read();
  parser_.reset();
}

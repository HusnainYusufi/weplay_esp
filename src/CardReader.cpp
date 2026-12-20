#include "CardReader.h"

#include "Log.h"
#include "config.h"

#if defined(WP_LOG) && WP_LOG
namespace {
// Bench diagnostics: every byte the reader sends, logged in hex once it has
// been quiet for kRawQuietMs, so a reader's frame format can be seen as-is.
constexpr uint32_t kRawQuietMs = 30;
uint8_t gRaw[48];
size_t gRawLen = 0;
uint32_t gRawLastMs = 0;

void rawByte(uint8_t b) {
  if (gRawLen < sizeof(gRaw)) gRaw[gRawLen++] = b;
  gRawLastMs = millis();
}

void rawFlush() {
  if (gRawLen == 0 || millis() - gRawLastMs < kRawQuietMs) return;
  char hex[sizeof(gRaw) * 3 + 1];
  for (size_t i = 0; i < gRawLen; ++i) snprintf(hex + i * 3, 4, "%02X ", gRaw[i]);
  LOGF("reader %u bytes: %s", static_cast<unsigned>(gRawLen), hex);
  gRawLen = 0;
}
}  // namespace
#else
namespace {
inline void rawByte(uint8_t) {}
inline void rawFlush() {}
}  // namespace
#endif

void CardReader::begin() {
  serial_.begin(cfg::kCardBaud, SWSERIAL_8N1, cfg::kCardRxPin, cfg::kCardTxPin, false, 64);
}

wp::CardFrameParser::Event CardReader::poll() {
  while (serial_.available() > 0) {
    const auto byte = static_cast<uint8_t>(serial_.read());
    rawByte(byte);
    auto event = parser_.feed(byte);
    if (event != wp::CardFrameParser::Event::None) return event;
  }
  rawFlush();
  return wp::CardFrameParser::Event::None;
}

void CardReader::discard() {
  while (serial_.available() > 0) rawByte(static_cast<uint8_t>(serial_.read()));
  parser_.reset();
}

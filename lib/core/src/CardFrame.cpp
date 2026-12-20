#include "CardFrame.h"

#include <string.h>

namespace wp {

namespace {
constexpr uint8_t kStx = 0x02;
constexpr uint8_t kEtx = 0x03;
constexpr uint8_t kCr = 0x0D;
constexpr uint8_t kLf = 0x0A;
constexpr char kPrefix[] = "2";
constexpr char kSuffix[] = "13103";

// The reader sends uppercase hex. Lowercase is rejected: its ASCII codes
// would produce a different (and longer) legacy number for the same card.
int hexValue(uint8_t c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
}  // namespace

bool CardId::operator==(const CardId& other) const {
  return strcmp(number, other.number) == 0;
}

void CardFrameParser::reset() {
  len_ = 0;
  inFrame_ = false;
}

CardFrameParser::Event CardFrameParser::feed(uint8_t byte) {
  if (byte == kStx) {  // every STX starts a new frame, which also resyncs
    len_ = 0;
    lineEnd_ = false;
    inFrame_ = true;
    return Event::None;
  }
  if (!inFrame_) return Event::None;

  if (len_ < kChars) {
    // After the 10 data characters: two checksum characters, or CR LF.
    if (len_ == kDataChars && byte == kCr) {
      lineEnd_ = true;
    } else if (lineEnd_ ? byte != kLf : hexValue(byte) < 0) {
      inFrame_ = false;
      return Event::BadFrame;
    }
    buf_[len_++] = byte;
    return Event::None;
  }

  inFrame_ = false;
  if (byte != kEtx || (!lineEnd_ && !checksumOk())) return Event::BadFrame;
  buildNumber();
  return Event::Card;
}

bool CardFrameParser::checksumOk() const {
  uint8_t x = 0;
  for (size_t i = 0; i < kDataChars; i += 2) {
    x ^= static_cast<uint8_t>(hexValue(buf_[i]) << 4 | hexValue(buf_[i + 1]));
  }
  return x == static_cast<uint8_t>(hexValue(buf_[10]) << 4 | hexValue(buf_[11]));
}

void CardFrameParser::buildNumber() {
  char* p = card_.number;
  memcpy(p, kPrefix, sizeof(kPrefix) - 1);
  p += sizeof(kPrefix) - 1;
  for (size_t i = 0; i < kDataChars; ++i) {  // '0'..'9' = 48..57, 'A'..'F' = 65..70
    *p++ = static_cast<char>('0' + buf_[i] / 10);
    *p++ = static_cast<char>('0' + buf_[i] % 10);
  }
  memcpy(p, kSuffix, sizeof(kSuffix));  // includes the terminator
}

}  // namespace wp

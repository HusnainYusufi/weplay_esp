#pragma once
#include <stddef.h>
#include <stdint.h>

namespace wp {

// A card as the backend knows it.
struct CardId {
  // The 26-character number the original firmware sent as CardNumber:
  // "2" + the decimal ASCII code of each of the 10 data characters + "13103".
  // Every card already issued is registered under this string, so it must
  // not change.
  static constexpr size_t kLen = 26;
  char number[kLen + 1] = {};

  bool empty() const { return number[0] == '\0'; }
  bool operator==(const CardId& other) const;
  bool operator!=(const CardId& other) const { return !(*this == other); }
};

// Streaming parser for the RDM6300-style 125 kHz reader on GPIO2:
// STX(0x02), 10 ASCII hex data characters, 2 ASCII hex checksum characters,
// ETX(0x03). The checksum is the XOR of the five data bytes. The original
// firmware never checked it; a mis-read could charge the wrong card.
class CardFrameParser {
 public:
  enum class Event : uint8_t {
    None,      // need more bytes
    Card,      // a valid frame: card() holds it
    BadFrame,  // a frame started but was malformed or failed its checksum
  };

  Event feed(uint8_t byte);
  const CardId& card() const { return card_; }
  void reset();

 private:
  static constexpr size_t kChars = 12;  // 10 data + 2 checksum
  bool checksumOk() const;
  void buildNumber();

  uint8_t buf_[kChars] = {};
  size_t len_ = 0;
  bool inFrame_ = false;
  CardId card_;
};

}  // namespace wp

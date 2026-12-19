#include "Codec.h"

#include <string.h>

namespace wp {

uint32_t crc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

void ByteWriter::u8(uint8_t v) {
  if (pos_ + 1 > cap_) {
    overflow_ = true;
    return;
  }
  buf_[pos_++] = v;
}

void ByteWriter::u16(uint16_t v) {
  u8(static_cast<uint8_t>(v));
  u8(static_cast<uint8_t>(v >> 8));
}

void ByteWriter::u32(uint32_t v) {
  for (int i = 0; i < 4; ++i) u8(static_cast<uint8_t>(v >> (8 * i)));
}

void ByteWriter::text(const char* s, size_t fieldLen) {
  size_t n = strnlen(s, fieldLen - 1);  // always leaves room for a NUL
  for (size_t i = 0; i < fieldLen; ++i) u8(i < n ? static_cast<uint8_t>(s[i]) : 0);
}

size_t ByteWriter::finishWithCrc() {
  if (overflow_ || pos_ + 4 > cap_) return 0;
  u32(crc32(buf_, pos_));
  return pos_;
}

ByteReader::ByteReader(const uint8_t* buf, size_t len)
    : buf_(buf), len_(len >= 4 ? len - 4 : 0), ok_(len >= 4) {
  if (!ok_) return;
  uint32_t stored = 0;
  for (int i = 0; i < 4; ++i) stored |= static_cast<uint32_t>(buf[len_ + i]) << (8 * i);
  ok_ = stored == crc32(buf, len_);
}

uint8_t ByteReader::u8() {
  if (pos_ + 1 > len_) {
    ok_ = false;
    return 0;
  }
  return buf_[pos_++];
}

uint16_t ByteReader::u16() {
  uint16_t lo = u8();
  return static_cast<uint16_t>(lo | static_cast<uint16_t>(u8()) << 8);
}

uint32_t ByteReader::u32() {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(u8()) << (8 * i);
  return v;
}

void ByteReader::text(char* dst, size_t fieldLen) {
  for (size_t i = 0; i < fieldLen; ++i) dst[i] = static_cast<char>(u8());
  dst[fieldLen - 1] = '\0';
}

}  // namespace wp

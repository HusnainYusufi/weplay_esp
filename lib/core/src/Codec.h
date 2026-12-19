#pragma once
#include <stddef.h>
#include <stdint.h>

namespace wp {

uint32_t crc32(const uint8_t* data, size_t len);

// Little-endian writer over a fixed buffer. Records are written field by
// field (never by memcpy of a struct) so the on-flash format does not depend
// on compiler padding.
class ByteWriter {
 public:
  ByteWriter(uint8_t* buf, size_t cap) : buf_(buf), cap_(cap) {}
  void u8(uint8_t v);
  void u16(uint16_t v);
  void u32(uint32_t v);
  void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
  void text(const char* s, size_t fieldLen);  // fixed width, NUL padded
  // Appends the CRC32 of everything written so far. Returns the total size,
  // or 0 if the buffer overflowed.
  size_t finishWithCrc();

 private:
  uint8_t* buf_;
  size_t cap_;
  size_t pos_ = 0;
  bool overflow_ = false;
};

class ByteReader {
 public:
  // Fails (ok() == false) unless the trailing CRC32 matches.
  ByteReader(const uint8_t* buf, size_t len);
  uint8_t u8();
  uint16_t u16();
  uint32_t u32();
  int32_t i32() { return static_cast<int32_t>(u32()); }
  void text(char* dst, size_t fieldLen);  // dst holds fieldLen bytes
  bool ok() const { return ok_; }

 private:
  const uint8_t* buf_;
  size_t len_;  // excluding the CRC
  size_t pos_ = 0;
  bool ok_;
};

}  // namespace wp

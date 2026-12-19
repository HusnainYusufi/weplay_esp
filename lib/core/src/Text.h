#pragma once
#include <stddef.h>
#include <stdint.h>

namespace wp {

// Copies src into dst (capacity n), truncating, always NUL-terminated.
void copyText(char* dst, size_t n, const char* src);

// Whole currency units of a minor-unit amount, truncated toward zero, as the
// original firmware showed them (it cut the server's "12.99" at the '.').
void formatWholeUnits(char* dst, size_t n, int32_t minor);

// "<prefix><whole units>", e.g. "Rs. 12".
void formatMoney(char* dst, size_t n, const char* prefix, int32_t minor);

// Lowercase hex of `len` bytes into dst (needs 2*len + 1).
void toHex(char* dst, const uint8_t* src, size_t len);

// Parses exactly 2*len hex characters. Returns false on any other input.
bool fromHex(uint8_t* dst, size_t len, const char* hex);

}  // namespace wp

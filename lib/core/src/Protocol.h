#pragma once
#include <stddef.h>
#include <stdint.h>

namespace wp {

// Wire rules shared with the backend (docs/API.md). Every request carries
//   X-Device-Id, X-Timestamp (epoch s), X-Nonce (32 hex), X-Signature
// where X-Signature = hex(HMAC-SHA256(device key, requestStringToSign)).
// The server signs its reply the same way over responseStringToSign, which
// binds the reply to this request's signature: a recorded reply cannot be
// replayed to a later request.

// "METHOD\nPATH\nTIMESTAMP\nNONCE\nSHA256HEX(body)". Returns the length,
// or 0 if it does not fit.
size_t requestStringToSign(char* out, size_t cap, const char* method, const char* path,
                           uint32_t timestamp, const char* nonce, const char* bodySha256Hex);

// "RESP\nREQUEST_SIGNATURE\nSTATUS\nSHA256HEX(body)".
size_t responseStringToSign(char* out, size_t cap, const char* requestSignature, int status,
                            const char* bodySha256Hex);

// Compares two equal-length strings in time independent of their content.
bool constantTimeEqual(const char* a, const char* b, size_t len);

// RFC 4122 version 4 UUID text (36 characters + NUL) from 16 random bytes.
void formatUuidV4(char out[37], const uint8_t random[16]);

}  // namespace wp

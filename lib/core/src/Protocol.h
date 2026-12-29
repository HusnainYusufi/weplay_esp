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

// ---- Wireless setup (docs/API.md, "Setup") --------------------------------
//
// Finding the hub: the terminal broadcasts kDiscoverMessage to UDP port
// kDiscoverPort; a hub answers "WEPLAY-HUB 1 <http port>" from its address.
// Nothing in the answer is trusted beyond where to send requests: every
// reply after it is signed.
//
// Getting a key: the portal shows a 16-digit setup code. Both sides derive
// S = PBKDF2-HMAC-SHA256(code, kSetupKdfSalt, kSetupKdfIterations, 32 bytes).
// The code is long enough (10^16) that a captured request cannot be used to
// search the code space offline, and the iterations slow such a search further. The terminal sends a fresh X25519
// public key T with mac = HMAC(S, setupRequestToSign(T)); the hub answers
// with its own fresh public key H, the device id, the device key XOR
// HMAC(X25519 shared secret, setupPadToSign(T, H)), and a mac over all of it
// keyed with S. The key never crosses the network in the clear, and only a
// side that knows the code can complete the exchange.

constexpr uint16_t kDiscoverPort = 8080;
constexpr char kDiscoverMessage[] = "WEPLAY-DISCOVER 1";
constexpr size_t kSetupCodeDigits = 16;
constexpr char kSetupKdfSalt[] = "weplay-setup-v1";
constexpr uint32_t kSetupKdfIterations = 10000;

// The setup network's password, which the display shows (src/SetupMode.cpp):
// kSetupPassLen characters from the kSetupPassAlphabetLen in
// kSetupPassAlphabet, which leaves out those easily mistaken for others
// (0 O, 1 I) and the wide M and W. 13 of 30 is 63.8 bits, and the password
// alone, with no label, fits the display line that "Pass " and 10
// characters filled (firmware 1.2.1).
constexpr size_t kSetupPassLen = 13;
constexpr char kSetupPassAlphabet[] = "23456789ABCDEFGHJKLNPQRSTUVXYZ";
constexpr size_t kSetupPassAlphabetLen = sizeof(kSetupPassAlphabet) - 1;

// random: one word from the hardware random number generator per character.
// (2^32 is not a multiple of 30; the bias that leaves is under 10^-8.)
void makeSetupPassword(char out[kSetupPassLen + 1], const uint32_t random[kSetupPassLen]);

// Parses a hub's discovery answer. False for anything else.
bool parseHubAnnouncement(const char* msg, size_t len, uint16_t& port);

// Parses the "hub" field of a signed GET /v1/time reply: the address the
// hub took the request on, "a.b.c.d:port". A terminal keeps a found
// address only when the hub's own signed answer names it, so a host that
// answers discovery and relays to the real hub cannot become the address.
bool parseHubAddress(const char* text, uint8_t ip[4], uint16_t& port);

// Keeps the digits of a typed code ("1234 5678-9012 3456"). False unless
// there are exactly 16 digits and nothing but digits, spaces and dashes.
bool normalizeSetupCode(char out[kSetupCodeDigits + 1], const char* typed);

// Room for the longest of the three texts below, NUL included: the reply's,
// with 64-digit keys and box and a 64-character device id (validDeviceId).
constexpr size_t kSetupTextCap = sizeof("SETUP1-REPLY\n") + 4 * 64 + 3;

// "SETUP1\n<T hex>"
size_t setupRequestToSign(char* out, size_t cap, const char* tapperPubHex);
// "SETUP1-KEY\n<T hex>\n<H hex>"
size_t setupPadToSign(char* out, size_t cap, const char* tapperPubHex, const char* hubPubHex);
// "SETUP1-REPLY\n<T hex>\n<H hex>\n<device id>\n<key box hex>"
size_t setupReplyToSign(char* out, size_t cap, const char* tapperPubHex, const char* hubPubHex,
                        const char* deviceId, const char* keyBoxHex);

}  // namespace wp

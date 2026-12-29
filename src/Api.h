#pragma once
#include <ArduinoJson.h>
#include <stdint.h>

#include "Clock.h"
#include "Plans.h"
#include "Records.h"
#include "RideConfig.h"
#include "Settings.h"

class HTTPClient;
class WiFiClient;

// Reads a reply's body into out through the connection itself, at most cap
// bytes: with a Content-Length, exactly that many; without one, until the
// sender closes. False when the body is larger than cap, cut short, or not
// all there within timeoutMs. (HTTPClient::getString() reads a body that
// has no Content-Length without any limit.)
bool readBody(HTTPClient& http, WiFiClient& client, String& out, size_t cap, uint32_t timeoutMs);

// The backend's play API (docs/API.md): JSON over HTTP, every request and
// every reply signed with the device's HMAC-SHA256 key.
class Api {
 public:
  enum class Reply : uint8_t {
    Ok,            // 2xx, signed by the server, body understood
    Rejected,      // signed 4xx: the server refused this request; retrying won't help
    Unauthorized,  // 401 (unsigned, so it may not come from the server): our
                   // signature or timestamp was refused
    Unknown,       // no answer, 408/429/5xx, or an unsigned or unreadable reply:
                   // the server may or may not have acted on it
  };

  struct PlayReply {
    wp::PlayResult result;
    bool offlineEligible = false;
  };

  explicit Api(wp::Clock& clock) : clock_(clock) {}
  void begin(const wp::Settings& settings);
  // Where the hub is now (found again after it moved address).
  void setHub(const uint8_t ip[4], uint16_t port);

  // hub, if given, gets the signed reply's "hub" field: the address the hub
  // took the request on ("" when the reply has none). configRev, if given,
  // gets its "config_rev" ("" when it has none: an older hub).
  Reply getTime(uint32_t timeoutMs, char* hub = nullptr, size_t hubCap = 0, char* configRev = nullptr,
                size_t revCap = 0);
  // configRev gets the reply's "config_rev" whenever the hub answered with
  // a config, valid or not ("" otherwise, or from an older hub).
  Reply getConfig(uint32_t timeoutMs, wp::RideConfig& out, char* configRev, size_t revCap);
  // offline: the ride was already given; the server must record the play.
  Reply postPlay(const wp::TxnRecord& record, bool offline, uint32_t timeoutMs, PlayReply& out);
  Reply voidPlay(const wp::TxnRecord& record, uint32_t timeoutMs);
  Reply postRedemption(const wp::TxnRecord& record, uint32_t timeoutMs, wp::RedemptionReply& out);

 private:
  Reply call(const char* method, const char* path, const String& body, uint32_t timeoutMs,
             JsonDocument& reply);
  void hmacHex(char out[65], const char* data, size_t len) const;

  wp::Clock& clock_;
  uint8_t key_[32] = {};
  char deviceId_[wp::Settings::kIdLen] = {};
  uint8_t hubIp_[4] = {};
  uint16_t hubPort_ = 0;
  // Sent as User-Agent: the firmware version, then "WP-FLEET-BUILD" in a
  // fleet build. The cloud takes only images that carry that marker
  // (docs/FIRMWARE_SIGNING.md); using it here keeps it in the image.
  char userAgent_[48] = {};
};

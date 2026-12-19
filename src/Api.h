#pragma once
#include <ArduinoJson.h>
#include <stdint.h>

#include "Clock.h"
#include "Plans.h"
#include "Records.h"
#include "RideConfig.h"

// The backend's play API (docs/API.md): JSON over HTTP, every request and
// every reply signed with the device's HMAC-SHA256 key.
class Api {
 public:
  enum class Reply : uint8_t {
    Ok,            // 2xx, signed by the server, body understood
    Rejected,      // signed 4xx: the server refused this request; retrying won't help
    Unauthorized,  // 401: our signature or timestamp was refused
    Unknown,       // no answer, 408/429/5xx, or an unsigned or unreadable reply:
                   // the server may or may not have acted on it
  };

  struct PlayReply {
    wp::PlayResult result;
    bool offlineEligible = false;
  };

  explicit Api(wp::Clock& clock) : clock_(clock) {}
  bool begin();  // false if the device key in secrets.h is malformed

  Reply getTime(uint32_t timeoutMs);
  Reply getConfig(uint32_t timeoutMs, wp::RideConfig& out);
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
};

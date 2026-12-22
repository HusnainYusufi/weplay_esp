#include "Api.h"

#include <ESP8266HTTPClient.h>
#include <ESP8266WiFi.h>
#include <bearssl/bearssl.h>

#include "Log.h"
#include "Protocol.h"
#include "Text.h"
#include "config.h"

namespace {

constexpr size_t kMaxReplyBytes = 2048;
const char* const kSignatureHeader = "X-Signature";

void sha256Hex(char out[65], const char* data, size_t len) {
  br_sha256_context ctx;
  uint8_t digest[32];
  br_sha256_init(&ctx);
  br_sha256_update(&ctx, data, len);
  br_sha256_out(&ctx, digest);
  wp::toHex(out, digest, sizeof(digest));
}

Api::Reply classify(int status, bool signedOk) {
  if (status <= 0) return Api::Reply::Unknown;
  if (status == 401) return Api::Reply::Unauthorized;
  if (status == 408 || status == 429 || status >= 500) return Api::Reply::Unknown;
  // An unsigned answer may not come from the server: trusting a forged
  // refusal would drop a record the server never saw.
  if (!signedOk) return Api::Reply::Unknown;
  if (status >= 200 && status < 300) return Api::Reply::Ok;
  return Api::Reply::Rejected;
}

void putDeviceTime(JsonDocument& doc, uint32_t epoch) {
  if (epoch != 0) {
    doc["device_time"] = epoch;
  } else {
    doc["device_time"] = nullptr;
  }
}

}  // namespace

void Api::begin(const wp::Settings& settings) {
  memcpy(key_, settings.key, sizeof(key_));
  wp::copyText(deviceId_, sizeof(deviceId_), settings.deviceId);
  setHub(settings.hubIp, settings.hubPort);
}

void Api::setHub(const uint8_t ip[4], uint16_t port) {
  memcpy(hubIp_, ip, sizeof(hubIp_));
  hubPort_ = port;
}

void Api::hmacHex(char out[65], const char* data, size_t len) const {
  br_hmac_key_context kc;
  br_hmac_context hc;
  uint8_t mac[32];
  br_hmac_key_init(&kc, &br_sha256_vtable, key_, sizeof(key_));
  br_hmac_init(&hc, &kc, 0);
  br_hmac_update(&hc, data, len);
  br_hmac_out(&hc, mac);
  wp::toHex(out, mac, sizeof(mac));
}

Api::Reply Api::call(const char* method, const char* path, const String& body,
                     uint32_t timeoutMs, JsonDocument& reply) {
  if (WiFi.status() != WL_CONNECTED || hubPort_ == 0) return Reply::Unknown;

  uint8_t nonceBytes[16];
  ESP.random(nonceBytes, sizeof(nonceBytes));
  char nonce[33];
  wp::toHex(nonce, nonceBytes, sizeof(nonceBytes));
  uint32_t timestamp = clock_.now(millis());
  char bodyHash[65];
  sha256Hex(bodyHash, body.c_str(), body.length());
  char toSign[256];
  size_t toSignLen = wp::requestStringToSign(toSign, sizeof(toSign), method, path, timestamp,
                                             nonce, bodyHash);
  if (toSignLen == 0) return Reply::Unknown;
  char signature[65];
  hmacHex(signature, toSign, toSignLen);

  WiFiClient client;
  HTTPClient http;
  http.setTimeout(static_cast<uint16_t>(timeoutMs));
  http.setReuse(false);
  IPAddress hub(hubIp_[0], hubIp_[1], hubIp_[2], hubIp_[3]);
  if (!http.begin(client, hub.toString(), hubPort_, path)) return Reply::Unknown;
  const char* collect[] = {kSignatureHeader};
  http.collectHeaders(collect, 1);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Id", deviceId_);
  http.addHeader("X-Timestamp", String(timestamp));
  http.addHeader("X-Nonce", nonce);
  http.addHeader("X-Signature", signature);

  int status = http.sendRequest(method, body);
  if (status <= 0) {
    LOGF("%s %s: %s", method, path, HTTPClient::errorToString(status).c_str());
    http.end();
    return Reply::Unknown;
  }
  int size = http.getSize();
  if (size > static_cast<int>(kMaxReplyBytes)) {
    http.end();
    return Reply::Unknown;
  }
  String payload = http.getString();
  String replySignature = http.header(kSignatureHeader);
  http.end();
  if (payload.length() > kMaxReplyBytes) return Reply::Unknown;

  char payloadHash[65];
  sha256Hex(payloadHash, payload.c_str(), payload.length());
  char expect[65];
  char respToSign[192];
  size_t respLen = wp::responseStringToSign(respToSign, sizeof(respToSign), signature, status,
                                            payloadHash);
  bool signedOk = false;
  if (respLen > 0 && replySignature.length() == 64) {
    hmacHex(expect, respToSign, respLen);
    signedOk = wp::constantTimeEqual(expect, replySignature.c_str(), 64);
  }
  Reply result = classify(status, signedOk);
  LOGF("%s %s -> %d%s", method, path, status, signedOk ? "" : " (unsigned)");
  if (result != Reply::Ok) return result;

  if (deserializeJson(reply, payload) != DeserializationError::Ok) return Reply::Unknown;
  // Every signed reply carries the server's clock.
  if (reply["now"].is<uint32_t>()) clock_.sync(reply["now"].as<uint32_t>(), millis());
  return Reply::Ok;
}

Api::Reply Api::getTime(uint32_t timeoutMs, char* hub, size_t hubCap) {
  if (hub != nullptr && hubCap > 0) hub[0] = '\0';
  JsonDocument doc;
  Reply r = call("GET", "/v1/time", String(), timeoutMs, doc);
  if (r == Reply::Ok && !doc["now"].is<uint32_t>()) return Reply::Unknown;
  if (r == Reply::Ok && hub != nullptr && hubCap > 0) wp::copyText(hub, hubCap, doc["hub"] | "");
  return r;
}

Api::Reply Api::getConfig(uint32_t timeoutMs, wp::RideConfig& out) {
  char path[96];
  snprintf(path, sizeof(path), "/v1/devices/%s/config", deviceId_);
  JsonDocument doc;
  Reply r = call("GET", path, String(), timeoutMs, doc);
  if (r != Reply::Ok) return r;

  wp::RideConfig c;
  c.itemId = doc["item_id"] | uint32_t{0};
  c.status = doc["status"] | uint8_t{0};
  wp::copyText(c.gameName, sizeof(c.gameName), doc["game_name"] | "");
  wp::copyText(c.unit, sizeof(c.unit), doc["unit"] | "");
  c.priceMinor = doc["price"] | int32_t{-1};
  c.pulsePin1 = doc["pulse_pin_1"] | wp::kNoPin;
  c.pulsePin2 = doc["pulse_pin_2"].isNull() ? wp::kNoPin : (doc["pulse_pin_2"] | wp::kNoPin);
  c.pulseMs = doc["pulse_ms"] | uint16_t{0};
  c.settleMs = doc["settle_ms"] | uint16_t{0};
  c.pulses = doc["pulses"] | uint8_t{0};
  c.redemptionInfo = doc["redemption_info"] | uint16_t{0};
  const char* why = "";
  if (!wp::validateRideConfig(c, &why)) {
    LOGF("config refused: bad %s", why);
    return Reply::Rejected;
  }
  out = c;
  return Reply::Ok;
}

Api::Reply Api::postPlay(const wp::TxnRecord& record, bool offline, uint32_t timeoutMs,
                         PlayReply& out) {
  JsonDocument req;
  req["txn_id"] = record.txnId;
  req["card"] = record.card.number;
  req["item_id"] = record.itemId;
  req["mode"] = offline ? "offline" : "online";
  req["amount"] = record.amountMinor;
  putDeviceTime(req, record.createdEpoch);
  String body;
  serializeJson(req, body);

  JsonDocument doc;
  Reply r = call("POST", "/v1/plays", body, timeoutMs, doc);
  if (r != Reply::Ok) return r;
  if (!doc["result"].is<uint8_t>()) return Reply::Unknown;
  PlayReply p;
  p.result.code = doc["result"].as<uint8_t>();
  p.result.balanceMinor = doc["balance"] | int32_t{0};
  p.result.attempts = doc["attempts"] | int32_t{0};
  p.result.redemptionInfo = doc["redemption_info"] | uint16_t{0};
  p.result.promo = doc["promo"] | false;
  p.offlineEligible = doc["offline_eligible"] | false;
  out = p;
  return Reply::Ok;
}

Api::Reply Api::voidPlay(const wp::TxnRecord& record, uint32_t timeoutMs) {
  char path[80];
  snprintf(path, sizeof(path), "/v1/plays/%s/void", record.txnId);
  JsonDocument req;
  req["card"] = record.card.number;
  req["item_id"] = record.itemId;
  putDeviceTime(req, record.createdEpoch);
  String body;
  serializeJson(req, body);
  JsonDocument doc;
  return call("POST", path, body, timeoutMs, doc);
}

Api::Reply Api::postRedemption(const wp::TxnRecord& record, uint32_t timeoutMs,
                               wp::RedemptionReply& out) {
  JsonDocument req;
  req["txn_id"] = record.txnId;
  if (record.card.empty()) {
    req["card"] = nullptr;
  } else {
    req["card"] = record.card.number;
  }
  req["item_id"] = record.itemId;
  req["board"] = record.board;
  req["dispensed"] = record.dispensed;
  req["etickets"] = record.etickets;
  putDeviceTime(req, record.createdEpoch);
  String body;
  serializeJson(req, body);

  JsonDocument doc;
  Reply r = call("POST", "/v1/redemptions", body, timeoutMs, doc);
  if (r != Reply::Ok) return r;
  wp::RedemptionReply rr;
  rr.received = true;
  rr.eticketsCount = doc["etickets_count"] | int32_t{0};
  rr.ticketBalance = doc["ticket_balance"] | int32_t{0};
  out = rr;
  return Reply::Ok;
}

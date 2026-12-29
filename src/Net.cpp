#include "Net.h"

#include <ArduinoOTA.h>
#include <BearSSLHelpers.h>
#include <ESP8266WiFi.h>
#include <Updater.h>
#include <bearssl/bearssl.h>
#include <new>

#include "FirmwareKey.h"  // made by tools/firmware_key.py from keys/firmware-public.pem
#include "Log.h"
#include "Text.h"

// Belt and braces: tools/firmware_key.py stops a release build without the
// key first. A release build must never take updates it cannot check.
#if !WP_FIRMWARE_KEY && !(defined(WP_LOG) && WP_LOG)
#error "release build without the firmware signing key: see docs/FIRMWARE_SIGNING.md"
#endif

namespace {
Net::OtaStart gOnOtaStart = nullptr;

#if WP_FIRMWARE_KEY
constexpr size_t kMinKeyBytes = 256;            // RSA-2048 and up
constexpr uint32_t kVerifierHeapBytes = 7 * 1024;  // BearSSL's second stack (6.2 KB) and some

// Makes the updater refuse any image not signed with the fleet key
// (docs/FIRMWARE_SIGNING.md): Update.end() checks the RSA signature over the
// image's SHA-256 (the core's signing.py layout) before the new image may
// boot, and an image that fails stays unused. Made at the first update, not
// at start: the verifier holds a 6.2 KB stack for BearSSL as long as it
// lives. False if it cannot be made; the update must then be refused.
bool requireSignedImages() {
  static BearSSL::PublicKey* key = nullptr;
  static BearSSL::HashSHA256* hash = nullptr;
  static BearSSL::SigningVerifier* verifier = nullptr;
  if (verifier == nullptr) {
    if (key == nullptr) {
      uint8_t* der = new (std::nothrow) uint8_t[sizeof(kFirmwareKeyDer)];
      if (der == nullptr) return false;
      memcpy_P(der, kFirmwareKeyDer, sizeof(kFirmwareKeyDer));
      key = new (std::nothrow) BearSSL::PublicKey(der, sizeof(kFirmwareKeyDer));
      delete[] der;
      if (key == nullptr) return false;
    }
    if (!key->isRSA() || key->getRSA()->nlen < kMinKeyBytes) return false;
    // The verifier's stack comes from the heap, and running out of it there
    // stops the terminal: check first.
    if (ESP.getMaxFreeBlockSize() < kVerifierHeapBytes) return false;
    if (hash == nullptr) hash = new (std::nothrow) BearSSL::HashSHA256();
    if (hash == nullptr) return false;
    verifier = new (std::nothrow) BearSSL::SigningVerifier(key);
    if (verifier == nullptr) return false;
  }
  Update.installSignature(hash, verifier);
  return true;
}
#endif

#if defined(WP_LOG) && WP_LOG
// Bench diagnostics: why the station is not joining (201: network not found,
// 202 or 15: wrong password). Logged once per change, not on every retry.
WiFiEventHandler gGotIp;
WiFiEventHandler gDisconnected;
int gLastReason = -1;

void logWifiEvents() {
  gGotIp = WiFi.onStationModeGotIP([](const WiFiEventStationModeGotIP& e) {
    gLastReason = -1;
    LOGF("wifi joined, ip %s", e.ip.toString().c_str());
  });
  gDisconnected = WiFi.onStationModeDisconnected([](const WiFiEventStationModeDisconnected& e) {
    if (e.reason == gLastReason) return;
    gLastReason = e.reason;
    LOGF("wifi not joined, reason %d", static_cast<int>(e.reason));
  });
}
#else
void logWifiEvents() {}
#endif
}  // namespace

void Net::begin(const wp::Settings& settings, OtaStart onOtaStart) {
  gOnOtaStart = onOtaStart;
  // "weplay-<device id>", cut to the 32 characters a DHCP host name may have.
  snprintf(hostname_, sizeof(hostname_), "weplay-%.25s", settings.deviceId);
  // A per-terminal OTA password nobody has to keep: whoever holds the
  // device key can derive it, nobody else can.
  br_hmac_key_context kc;
  br_hmac_context hc;
  uint8_t mac[32];
  br_hmac_key_init(&kc, &br_sha256_vtable, settings.key, sizeof(settings.key));
  br_hmac_init(&hc, &kc, 0);
  br_hmac_update(&hc, "weplay-ota", 10);
  br_hmac_out(&hc, mac);
  wp::toHex(otaPassword_, mac, 16);

  WiFi.persistent(false);  // credentials live in /settings, not the SDK's flash area
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.hostname(hostname_);
  logWifiEvents();
  WiFi.begin(settings.ssid, settings.pass);
}

bool Net::connected() const { return WiFi.status() == WL_CONNECTED; }

void Net::rssiText(char* out, unsigned n) const {
  if (connected()) {
    snprintf(out, n, "%d", WiFi.RSSI());
  } else if (n > 0) {
    out[0] = '\0';
  }
}

// Over-the-air updates need the per-terminal password to start and an image
// signed with the fleet key to finish. A build without the key (a bench
// build only, see above) takes no update over the air at all.
void Net::handleOta() {
#if WP_FIRMWARE_KEY
  if (!connected()) return;
  if (!otaStarted_) {
    ArduinoOTA.setHostname(hostname_);
    ArduinoOTA.setPassword(otaPassword_);
    ArduinoOTA.onStart([]() {
      // A filesystem image would erase the unsynced journal: refuse it.
      if (ArduinoOTA.getCommand() != U_FLASH) {
        LOGF("OTA: filesystem update refused");
        ESP.restart();
      }
      if (!requireSignedImages()) {
        LOGF("OTA: cannot check the image's signature; update refused");
        ESP.restart();
      }
      if (gOnOtaStart != nullptr) gOnOtaStart();
      LOGF("OTA: firmware update started");
    });
    ArduinoOTA.onError([](ota_error_t error) {
      if (Update.getError() == UPDATE_ERROR_SIGN) {
        LOGF("OTA: image not signed with the fleet key; refused, still running this one");
      } else {
        LOGF("OTA error %u", error);
      }
    });
    ArduinoOTA.begin();
    otaStarted_ = true;
  }
  ArduinoOTA.handle();
#else
  if (!otaStarted_) {
    otaStarted_ = true;
    LOGF("OTA off: built without the firmware signing key (docs/FIRMWARE_SIGNING.md)");
  }
#endif
}

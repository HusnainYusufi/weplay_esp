#include "Net.h"

#include <ArduinoOTA.h>
#include <ESP8266WiFi.h>
#include <bearssl/bearssl.h>

#include "Log.h"
#include "Text.h"

namespace {
Net::OtaStart gOnOtaStart = nullptr;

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

void Net::handleOta() {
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
      if (gOnOtaStart != nullptr) gOnOtaStart();
      LOGF("OTA: firmware update started");
    });
    ArduinoOTA.onError([](ota_error_t error) { LOGF("OTA error %u", error); });
    ArduinoOTA.begin();
    otaStarted_ = true;
  }
  ArduinoOTA.handle();
}

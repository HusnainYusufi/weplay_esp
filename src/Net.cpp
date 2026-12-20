#include "Net.h"

#include <ArduinoOTA.h>
#include <ESP8266WiFi.h>

#include "Log.h"
#include "config.h"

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

void Net::begin(OtaStart onOtaStart) {
  gOnOtaStart = onOtaStart;
  WiFi.persistent(false);  // credentials come from secrets.h, not flash
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.hostname(WP_OTA_HOSTNAME);
#ifdef WP_STATIC_IP
  WiFi.config(IPAddress(WP_STATIC_IP), IPAddress(WP_STATIC_GATEWAY), IPAddress(WP_STATIC_SUBNET),
              IPAddress(WP_STATIC_DNS));
#endif
  logWifiEvents();
  WiFi.begin(WP_WIFI_SSID, WP_WIFI_PASS);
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
    ArduinoOTA.setHostname(WP_OTA_HOSTNAME);
    ArduinoOTA.setPassword(WP_OTA_PASSWORD);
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

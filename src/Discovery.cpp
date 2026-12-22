#include "Discovery.h"

#include <ESP8266WiFi.h>
#include <WiFiUdp.h>
#include <string.h>

#include "Log.h"
#include "Protocol.h"

size_t discoverHubs(HubAddress out[kMaxHubAnswers], uint32_t timeoutMs) {
  if (WiFi.status() != WL_CONNECTED) return 0;
  WiFiUDP udp;
  // A random high local port, so answers to an earlier search are not taken
  // for answers to this one.
  uint16_t local = static_cast<uint16_t>(49152 + (ESP.random() % 16000));
  if (!udp.begin(local)) return 0;

  const IPAddress broadcast = WiFi.broadcastIP();
  const uint32_t start = millis();
  uint32_t lastSend = 0;
  bool sent = false;
  size_t count = 0;
  // Listen for the whole window: the first answer may not be the hub's.
  while (millis() - start < timeoutMs) {
    if (!sent || millis() - lastSend >= 500) {
      udp.beginPacket(broadcast, wp::kDiscoverPort);
      udp.write(reinterpret_cast<const uint8_t*>(wp::kDiscoverMessage), sizeof(wp::kDiscoverMessage) - 1);
      udp.endPacket();
      lastSend = millis();
      sent = true;
    }
    int size = udp.parsePacket();
    if (size > 0) {
      char msg[32];
      int n = udp.read(msg, sizeof(msg) - 1);
      HubAddress found = {};
      if (count < kMaxHubAnswers && n > 0 && size < static_cast<int>(sizeof(msg)) &&
          wp::parseHubAnnouncement(msg, static_cast<size_t>(n), found.port)) {
        IPAddress from = udp.remoteIP();
        for (uint8_t i = 0; i < 4; ++i) found.ip[i] = from[i];
        bool seen = false;
        for (size_t i = 0; i < count && !seen; ++i) {
          seen = memcmp(out[i].ip, found.ip, sizeof(found.ip)) == 0 && out[i].port == found.port;
        }
        if (!seen) {
          out[count++] = found;
          LOGF("hub answer from %u.%u.%u.%u:%u", found.ip[0], found.ip[1], found.ip[2], found.ip[3],
               found.port);
        }
      }
      udp.flush();
    }
    delay(10);
  }
  udp.stop();
  return count;
}

bool proveHub(Api& api, HubAddress& addr, uint32_t timeoutMs) {
  HubAddress tried = addr;
  for (uint8_t hop = 0; hop < 2; ++hop) {
    api.setHub(tried.ip, tried.port);
    char named[24] = {};
    if (api.getTime(timeoutMs, named, sizeof(named)) != Api::Reply::Ok) return false;
    HubAddress said = {};
    if (!wp::parseHubAddress(named, said.ip, said.port)) return false;
    if (memcmp(said.ip, tried.ip, sizeof(said.ip)) == 0 && said.port == tried.port) {
      addr = tried;
      LOGF("hub proved at %u.%u.%u.%u:%u", addr.ip[0], addr.ip[1], addr.ip[2], addr.ip[3], addr.port);
      return true;
    }
    tried = said;
  }
  return false;
}

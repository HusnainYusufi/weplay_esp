#include "Discovery.h"

#include <ESP8266WiFi.h>
#include <WiFiUdp.h>

#include "Log.h"
#include "Protocol.h"

bool discoverHub(uint8_t ip[4], uint16_t& port, uint32_t timeoutMs) {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiUDP udp;
  // A random high local port, so answers to an earlier search are not taken
  // for answers to this one.
  uint16_t local = static_cast<uint16_t>(49152 + (ESP.random() % 16000));
  if (!udp.begin(local)) return false;

  const IPAddress broadcast = WiFi.broadcastIP();
  const uint32_t start = millis();
  uint32_t lastSend = 0;
  bool sent = false;
  bool found = false;
  while (!found && millis() - start < timeoutMs) {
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
      uint16_t answeredPort = 0;
      if (n > 0 && size < static_cast<int>(sizeof(msg)) &&
          wp::parseHubAnnouncement(msg, static_cast<size_t>(n), answeredPort)) {
        IPAddress from = udp.remoteIP();
        for (uint8_t i = 0; i < 4; ++i) ip[i] = from[i];
        port = answeredPort;
        found = true;
      }
      udp.flush();
    }
    delay(10);
  }
  udp.stop();
  if (found) LOGF("hub found at %u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], port);
  return found;
}

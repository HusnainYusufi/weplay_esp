#pragma once
#include <stddef.h>
#include <stdint.h>

#include "Api.h"

// Finds the site hub on the local network (docs/API.md, "Setup"): a UDP
// broadcast that any hub answers with its HTTP port. An answer only says
// where a hub might be; any host on the network can send one, so a caller
// keeps an address only once the hub has proved it (proveHub, or the setup
// exchange).

struct HubAddress {
  uint8_t ip[4];
  uint16_t port;
};

constexpr size_t kMaxHubAnswers = 4;

// Listens for the whole of timeoutMs and returns how many different
// addresses answered, at most kMaxHubAnswers, in the order they answered.
// Needs the station joined to the site Wi-Fi.
size_t discoverHubs(HubAddress out[kMaxHubAnswers], uint32_t timeoutMs);

// Asks the address for the time, signed with this terminal's key. True when
// the signed reply names that same address as the one it was taken on. When
// it names another (the address relays to the hub), that one is tried once
// instead, and on success written back to addr. Leaves api pointed at addr
// on success; the caller points it back where it was otherwise.
bool proveHub(Api& api, HubAddress& addr, uint32_t timeoutMs);

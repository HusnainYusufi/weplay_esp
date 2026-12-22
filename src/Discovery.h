#pragma once
#include <stdint.h>

// Finds the site hub on the local network (docs/API.md, "Setup"): a UDP
// broadcast that any hub answers with its HTTP port. The answer only says
// where to send requests; it proves nothing, so a caller keeps a newly found
// address only once a signed reply has come from it.
//
// Blocks for up to timeoutMs. Needs the station joined to the site Wi-Fi.
bool discoverHub(uint8_t ip[4], uint16_t& port, uint32_t timeoutMs);

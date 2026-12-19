#pragma once
// Copy to include/secrets.h (git-ignored) and fill in per terminal.
// Never commit real values.

// Wi-Fi.
#define WP_WIFI_SSID "your-ssid"
#define WP_WIFI_PASS "your-password"

// Optional static address. Leave WP_STATIC_IP undefined to use DHCP.
// #define WP_STATIC_IP      192, 168, 1, 10
// #define WP_STATIC_GATEWAY 192, 168, 1, 1
// #define WP_STATIC_SUBNET  255, 255, 255, 0
// #define WP_STATIC_DNS     192, 168, 1, 1

// Backend (docs/API.md).
#define WP_API_HOST "192.168.1.201"
#define WP_API_PORT 8080

// This terminal's identity and its 32-byte HMAC key, as 64 hex characters.
// The backend holds the same key for this device id. Generate one per
// device, for example: python -c "import secrets; print(secrets.token_hex(32))"
#define WP_DEVICE_ID "terminal-0001"
#define WP_DEVICE_KEY_HEX "0000000000000000000000000000000000000000000000000000000000000000"

// Over-the-air updates. Use a long random password per site.
#define WP_OTA_HOSTNAME "wp-terminal-0001"
#define WP_OTA_PASSWORD "change-me"

# The original firmware, as v2 reproduces it

This records what was recovered from the unit's flash dump (SHA-256 `AFFA7C27…7DD847`, verified on-chip against the board) and its decompilation. v2 depends on these facts. Where they differ from the earlier RE dossier, the dossier is wrong; the corrections are listed at the end.

## Board

| | |
|---|---|
| SoC | ESP8266EX, 160 MHz, 26 MHz crystal |
| Flash | 4 MB, XTX (manufacturer 0x0B, device 0x4016) |
| USB-UART | CP210x |
| Build | `HED_ERed_IP192_300923`, Arduino core, 4M layout, EEPROM sector at 0x3FB000 |

| GPIO | Use |
|---|---|
| 1 / 3 | UART0 to the Nextion, 9600 baud. Debug text shared the port; each debug line ended with FF FF FF. |
| 2 | Card reader RX (SoftwareSerial, 9600). TX on GPIO0 was declared but unused. |
| 5 / 4 | I²C SDA / SCL, clock stretch limit 40000 µs |
| 14, 12 | Coin pulse lines 1 and 2, active high |
| 13, 15, 16 | Free |

EEPROM values on this unit, int32s at offsets 0/4/8/12/16: pin1 = 14, pin2 = 12, pulse = 200 ms, balance delay = 3000 ms, pulses = 1. v2 uses these as its defaults until the server sends a config.

## Card reader

The reader sends RDM6300-style frames: `02`, ten ASCII hex data characters, two ASCII hex checksum characters, `03`. The card number sent to the server was `"2"`, then the decimal ASCII code of each data character, then `"13103"`, 26 characters in all. The checksum was never checked.

## Display

Commands are `page N` and `Field.txt="value"`, each followed by FF FF FF.

| Page | Fields |
|---|---|
| 0 boot | SSID, ItemID, FVer0 |
| 1 idle | GameName, Unit, GamePrice, TError, FVer, RSSI |
| 2 balance | TitleText, BalanceValue, RSSI2 |
| 3 tickets / info | TitleText1, Ticket, RSSI3 |
| 4 error | ErrorMessage, Contact, To, RSSI4 |

- The RSSI fields hold `WiFi.RSSI()` as plain decimal text.
- Money was shown as `"Rs. "` plus the server's balance cut at the decimal point.
- Page 1 variants:
  - "Server Ping Failed" or "Networt Issue" in GameName, with "Wait!" in GamePrice;
  - "Out Of Ticket" in TError.
- Page 3 showed "Please Wait!" during a transaction, and "Tap Again!" for 1 s after a bad read.

## I²C

Address 5 is the redemption module; address 4 is the indicator.

- **Reads:** `requestFrom(addr, 2)`, little-endian 16-bit. 0xFF00 means busy.
- **Game over:** status 0xFA. The firmware then sent 0xFB and read the board count 50 ms later, then sent 0xFC and read the dispensed count 50 ms later. On a failed read it substituted 250.
- **Commands:**

| Command | Sent |
|---|---|
| 5 ← 0x10 | after results 1 (non-ticket ride), 2, 6, 7, 8, 9 |
| 5 ← 0x0F | promo play on a ticket ride |
| 4 ← 0x2A | approved |
| 4 ← 0x29 | error screens |

## Server (SOAP, replaced)

- Endpoint: `192.168.1.201:8088/Service1.asmx`. Operations:
  - `CardTransaction(CardNumber, ItemID)`
  - `GetRideVariables`
  - `RideItemByItemId`
  - `RedeemPointsLog(ItemID, Quantity, BoardValue, Etickets, CardNo)`
- No authentication, and no transaction id.
- HTTP timeout 15 s. `Content-Length` was hard-coded to 380.
- Polling:
  - pinged about every 20 s, retrying faster after 3 failures;
  - refreshed the ride item about every 30 minutes.
- `ErrorID` codes 1 to 9 as in [API.md](API.md).

## Corrections to the RE dossier

- The flash chip is XTX (0x0B), not a GD25Q32C.
- Debug output is on UART0, shared with the display, not UART1.
- There is no HTTP Basic authentication to the server.
- The reader's RX pin is GPIO2 (the dossier had it as TBD).

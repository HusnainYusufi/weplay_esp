# Weplay ride terminal firmware v2 (ESP8266)

This is replacement firmware for the Integrado "E-Red" card terminal: the ESP8266 board with a Nextion display, a 125 kHz card reader, coin-pulse outputs and an I²C redemption module. It runs on the existing board as-is, with the same pins, display project and peripherals. It talks to the new Weplay backend (`fse_backend`: NestJS and PostgreSQL) through a signed JSON API ([docs/API.md](docs/API.md)) instead of the vendor's SOAP service.

**Status: written, built and unit-tested. Not yet run on hardware.** Work through the [bench checklist](#bench-checklist) before installing it on a ride.

## What changes for players and operators

| | Original (HED_ERed_IP192_300923) | v2 |
|---|---|---|
| Same card tapped twice, or held on the reader | Could be charged twice | One tap. The card must leave the reader, and the same card is ignored for 2.5 s after its result. |
| Server slow or down | Shows "Transaction Error", but the server may already have charged the card: charged, no ride | Decided by the offline policy, then settled with the server under the same transaction id. Charged exactly once, and only if the ride was given. |
| Wi-Fi down | Whole terminal stuck in a reconnect loop | Keeps selling to known cards (see [offline play](#offline-play)) and shows "Offline" on the idle screen. |
| Power cut mid-transaction | Lost | Journal on flash. On restart, unfinished requests are voided and given rides are recorded. |
| Misread card | Frame never checked: could charge another card | Frame shape checked, and the checksum when the reader sends one (the E-Red reader ends its frames CR LF instead). A bad read shows "Tap Again!". |
| Coin pulses | Blocking. Everything froze during pulses and screen holds. | Non-blocking. A pulse can be stretched by a slow loop but never shortened or skipped. |
| Ride settings | EEPROM, set by the vendor | From the server, range-checked, cached on flash |
| Ticket counts the module can't read | Recorded as 250 | Retried; never invented |
| Credentials | Hard-coded in the binary | Nothing compiled in. Set up from a phone; the key comes from the site hub, encrypted (see [Setting up a terminal](#setting-up-a-terminal)) |
| Server trust | None (anyone on the LAN could answer) | HMAC-signed requests and replies, per device key |

Screens, texts, pages and I²C commands are the original's (see [Parity](#parity-with-the-original)). The deliberate changes:

- "Networt Issue" is spelled "Network Issue".
- The idle screen shows "Offline" instead of blocking play.
- An empty ticket dispenser now also sets the idle screen's "Out Of Ticket" flag.

## Build and test

Requires PlatformIO (`pip install platformio`).

```sh
pio run -e esp8266                 # release build (warnings are errors in src/)
pio run -e esp8266-debug           # with the debug log (see below)
pio test -e native                 # host unit tests for lib/core (needs g++)
```

On Windows without a host compiler, `pio pkg install -g -t platformio/toolchain-gccmingw32` provides one. Put `~/.platformio/packages/toolchain-gccmingw32/bin` on `PATH` before running `pio test`.

Current numbers: 436 KB flash (42% of the sketch area) and 39.9 KB static RAM. There are 30 host tests and all pass.

### Flashing

USB: `pio run -e esp8266 -t upload`, over the CP210x port at 115200 baud. Keep the full-flash dump of the original (`esp8266_a4cf12f0afa0_full.bin`) as the rollback image.

- **Never** run `pio run -t uploadfs` on a terminal in service. It replaces the filesystem and erases plays not yet sent to the server. Over-the-air filesystem updates are refused for the same reason.
- The first boot formats an empty LittleFS area by itself. The old EEPROM sector is not read.

### Debug log

The Nextion display and the debug log share UART0, as in the original. `esp8266-debug` builds print log lines at 9600 baud, each ended with `FF FF FF` so the display ignores them. Release builds print nothing.

## Setting up a terminal

One firmware image serves every terminal: nothing about the site or the terminal is compiled in. A terminal is set up from a phone, with nothing plugged into it.

1. In the portal, register the terminal (Terminals, Register terminal). The portal shows a 16-digit **setup code**. It works once, for 24 hours; "Setup code" on the terminal's row makes a new one.
2. Switch the terminal on. A terminal with no settings opens its own Wi-Fi network, `Weplay-Setup-XXXX`, and shows the name, a 10-character password and the address `192.168.4.1` on its screen. To set up a terminal again, switch its power off and on three times, each time within 10 s of it starting.
3. On a phone, join that network. The setup page opens by itself (or go to `192.168.4.1`). Choose the site Wi-Fi, type its password and the setup code.
4. The terminal joins the Wi-Fi, finds the site hub by UDP broadcast, and swaps the code for its identity and key ([docs/API.md](docs/API.md#setup)). It saves them in `/settings` and restarts.

Leaving the code empty when a terminal is already set up keeps its identity and only changes the Wi-Fi; the hub must still prove itself with a reply signed for that identity. Setup gives up after 15 minutes when there are settings to go back to. The address comes from DHCP; if the hub moves, the terminal searches again after a few calls with no signed answer, and keeps a new address only when the hub's signed reply names it.

The OTA password is derived from the device key (the first 32 hex characters of HMAC-SHA256(key, "weplay-ota")), so nobody has to keep one per terminal.

Everything about the ride (name, price, pulse pins and timings, ticket mode) comes from the server. Fixed tunables (timeouts, tap timings, offline limits) are in [src/config.h](src/config.h).

## Architecture

```
lib/core/   pure C++, no Arduino: unit-tested on the host
  CardFrame     reader frame parser (CR LF or checksum frames); legacy 26-char card number
  TapGate       turns reads into taps (presence gap + per-card cooldown)
  OfflinePolicy decides a tap without the server
  Plans         result code -> screens, I2C commands, ride; redemption screens
  PulseTrain    coin pulse sequence, non-blocking, never shortens a pulse
  Records       flash record formats (versioned, CRC32 per record)
  RideConfig    ride settings, with range checks
  Clock         server time anchored to millis(), survives millis() wrap
  Protocol      request/reply signing strings, UUID v4

src/        the board
  Terminal      the state machine: taps, journal, settlement, background sync
  Api           signed JSON client (ESP8266HTTPClient, BearSSL HMAC-SHA256)
  Store         LittleFS: journal, card cache, config, clock estimate
  Hmi           Nextion pages and fields
  CardReader    SoftwareSerial on GPIO2
  Peripherals   I2C indicator (addr 4) and redemption module (addr 5)
  Pulser        coin lines
  Net           Wi-Fi (non-blocking) and OTA
```

### A tap

1. The reader frame is well formed (and passes its checksum, if it has one), and `TapGate` accepts it as a new tap. Reads that arrive while the terminal is busy are dropped, never queued.
2. The screen shows "Please Wait!".
3. **Server reachable.** A `Pending` record with a fresh transaction id is written to flash, then `POST /v1/plays` is sent.
   - **Approved:** the record becomes `Committed`, the card cache is updated, the coin lines pulse, and the record is dropped.
   - **Declined:** the record is dropped and the original's error screen for that code is shown.
   - **No usable answer:** the offline policy decides.
     - *Approve:* the record becomes `Committed` and unsynced, and is sent later as an offline play.
     - *Refuse:* the record becomes `Cancelled` and is sent later as a void. If the server had charged the card, the void refunds it.
4. **Server known to be down.** The offline policy decides straight away. A ride is given only after its `Committed` record is on flash.
5. After the result screen, the same card is ignored until it has left the reader, and for 2.5 s after its result.

On boot, every `Pending` record becomes `Cancelled` (a void), because power was lost before any ride was given. A `Committed` record the server already has is dropped. Unsettled records are sent oldest first, one at a time, whenever the terminal is idle and the server answers. Records the server refuses for good (a signed 4xx) are dropped so they can't hold up the queue.

### Offline play

When the server can't be reached, a card plays only if all of these hold:
- the server approved this card here within the last 24 h, and marked it `offline_eligible`;
- its last known balance, less offline plays not yet accepted by the server, covers the price;
- it has played offline fewer than 3 times since that approval;
- the terminal has a clock, and the ride's status is "selling".

Anything else shows "Network Issue / Contact / Admin", or the low-balance screens.

Without power the board has no clock. After a reboot with no network, it resumes from the last time it saved (every 5 minutes) plus 6 h for the unknown time it was off, and saves that at once. Switching the power off and on therefore uses up the 24 h limit instead of stretching it. The server's time replaces the estimate at its first answer.

### Storage

LittleFS (1 MB, `eagle.flash.4m1m.ld`):
- The journal is grouped 16 records per file, and the card cache is 16 buckets of 16 cards (256 cards; the oldest is evicted).
- Each change rewrites one small file. LittleFS commits a file atomically on close, and every write is read back before it is trusted.
- Every record carries a CRC. A damaged record is dropped, never misread.

## Parity with the original

The pins, display, I²C protocol and result handling are matched to the decompiled original. The details are in [docs/ORIGINAL_FIRMWARE.md](docs/ORIGINAL_FIRMWARE.md).

| Result | Screens | I²C |
|---|---|---|
| 1 Approved | page 2 "Card Balance" / "Rs. N", coin pulses, hold | 5←0x10 unless ticket ride (promo: 5←0x0F); 4←0x2A |
| 9 Attempts | page 2 "Attempts Remaining" / N, coin pulses | 5←0x10; 4←0x2A |
| 2, 6 | page 4 message / Contact / Integrado | 5←0x10; 4←0x29 |
| 7 | page 4 "Account Not Available" / Contact / Admin | 5←0x10; 4←0x29 |
| 3, 4, 5 | page 4 message / Contact / Admin | 4←0x29 |
| 8 Low balance | page 4 "Low Balance / Recharge / Your Card" for 2 s, then "Card Balance / Rs. N" | 5←0x10; 4←0x29 |
| Request failed | page 4 "Transaction Error / Contact / Integrado", 2 s | none |
| Game over (ticket ride) | "Ticket Win", "Ticket END", "Out Of Ticket", "E-Ticket Win", "Ticket Balance" as the original | reads 0xFB/0xFC after status 0xFA |

The support name "Integrado" is `kSupportName` in [lib/core/src/Plans.cpp](lib/core/src/Plans.cpp). Change it there if support moves in-house.

## Bench checklist

These could not be verified without the hardware. Check each one on a spare board before a ride sees this firmware:

1. **Card numbers.** Tap known cards and compare the logged 26-character numbers with the old system's records. Done on one terminal (2026-12-20): its reader sends `02`, 10 hex characters, `0D 0A`, `03`, and the debug build logs every reader frame in hex.
2. **Coin pulses.** Lines are active high, 200 ms high / 200 ms low per line by default. Check on a scope or against the ride controller that one play credits exactly one play.
3. **Redemption module.** Confirm that after status 0xFA the module clears its status once 0xFB/0xFC have been read. If it doesn't, each game would be reported twice. Also check what 0x10 and 0x0F do on a ticket ride.
4. **Indicator (I²C address 4).** Confirm that 0x2A and 0x29 do what the original's did.
5. **Display.** Walk every screen (codes 1 to 9, offline, Tap Again, redemption). Check that the RSSI fields accept the plain dBm number (for example `-67`), as the original sent it.
6. **Power cut.** Pull power during "Please Wait!" and again during pulses. After restart, the backend should show exactly one settled outcome per tap.
7. **Outage.** Take the server down, play known and unknown cards, bring it back, and confirm the queue drains and balances reconcile.
8. **OTA.** Update over the air with the derived password (see [Setting up a terminal](#setting-up-a-terminal)).
9. **Wireless setup.** From a phone: set up a new terminal, a terminal again (three power cycles), a Wi-Fi change with no code, and a wrong code.

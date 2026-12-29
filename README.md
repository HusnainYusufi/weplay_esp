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
pio run -e esp8266-fleet           # the image the cloud rolls out (signed: docs/FIRMWARE_SIGNING.md)
pio test -e native                 # host unit tests for lib/core (needs g++)
```

Release and fleet builds need the firmware signing public key in `keys/firmware-public.pem` and stop without it: the terminal installs only images signed with its private key over the air. A debug build without the key takes no update over the air at all. [docs/FIRMWARE_SIGNING.md](docs/FIRMWARE_SIGNING.md) has the steps for making the key pair and signing a release.

On Windows without a host compiler, `pio pkg install -g -t platformio/toolchain-gccmingw32` provides one. Put `~/.platformio/packages/toolchain-gccmingw32/bin` on `PATH` before running `pio test`.

Current numbers (1.3.0, release build with a key): 473 KB flash (45% of the sketch area) and 40.6 KB static RAM. There are 39 host tests and all pass.

### Flashing

USB: `pio run -e esp8266 -t upload`, over the CP210x port at 115200 baud. Keep the full-flash dump of the original (`esp8266_a4cf12f0afa0_full.bin`) as the rollback image.

- **Never** run `pio run -t uploadfs` on a terminal in service. It replaces the filesystem and erases plays not yet sent to the server. Over-the-air filesystem updates are refused for the same reason.
- The first boot formats an empty LittleFS area by itself. The old EEPROM sector is not read.

### Debug log

The Nextion display and the debug log share UART0, as in the original. `esp8266-debug` builds print log lines at 9600 baud, each ended with `FF FF FF` so the display ignores them. Release builds print nothing.

## Setting up a terminal

One firmware image serves every terminal: nothing about the site or the terminal is compiled in. A terminal is set up from a phone, with nothing plugged into it.

1. In the portal, register the terminal (Terminals, Register terminal). The portal shows a 16-digit **setup code**. It works once, for 24 hours; "Setup code" on the terminal's row makes a new one.
2. Switch the terminal on. A terminal with no settings opens its own Wi-Fi network, `Weplay-Setup-XXXX`. Its screen shows three lines: the network name, the network's password (13 letters and digits) and the address `192.168.4.1`.
3. On a phone, join that network. The setup page opens by itself (or go to `192.168.4.1`). Choose the site Wi-Fi, type its password and the setup code.
4. The terminal joins the Wi-Fi, finds the site hub by UDP broadcast, and swaps the code for its identity and key ([docs/API.md](docs/API.md#setup)). It saves them in `/settings` and restarts.

A terminal that is already set up opens setup again in one of two ways. Each start must come within 10 s of the one before; waiting about 2 s between them is right.

- **Wi-Fi only: switch the power off and on 3 times.** The page then changes only the Wi-Fi. There is no setup code field: the terminal keeps its identity and takes only a hub that proves, with a reply signed with that identity's key, that it knows the terminal. A stranger at the plug cannot pair it with a hub of their own.
- **Full setup: open the case and press the reset button (RST) on the board 3 times.** The page then takes a setup code as well, which gives the terminal a new identity and key (for example after moving it to another ride or site, or after the hub was reinstalled). A new code always means full setup. A terminal that still has plays to send refuses a new identity until they are sent.

Setup gives up after 15 minutes when there are settings to go back to. The address comes from DHCP; if the hub moves, the terminal searches again after a few calls with no signed answer, and keeps a new address only when the hub's signed reply names it.

Updates over the air need two things: the OTA password, derived from the device key (the first 32 hex characters of HMAC-SHA256(key, "weplay-ota")), so nobody has to keep one per terminal; and an image signed with Tritech's firmware key ([docs/FIRMWARE_SIGNING.md](docs/FIRMWARE_SIGNING.md)). Send `firmware.bin.signed`; the plain `firmware.bin` is refused.

Everything about the ride (name, price, pulse pins and timings, ticket mode, offline plays per card) comes from the server. A change in the portal reaches the terminal within about 20 s on a hub that sends `config_rev`, otherwise within 30 minutes. Fixed tunables (timeouts, tap timings, the 24 h offline age) are in [src/config.h](src/config.h).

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
- the server approved this card here within the last 24 h, and marked it `offline_eligible`, and no later reply said otherwise;
- its last known balance, less offline plays not yet accepted by the server, covers the price;
- it has played offline fewer times since that approval than the owner's limit (`offline_grace_plays` in the ride config, 0 to 10; 0 turns offline play off; 3 when the hub does not send it);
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
8. **OTA.** Update over the air with the derived password and `firmware.bin.signed`; then check that an unsigned `firmware.bin`, and one signed with another key, are refused and the terminal keeps running.
9. **Wireless setup.** From a phone: set up a new terminal, a Wi-Fi change (three power cycles: no code field), full setup with a new code (three reset-button presses), and a wrong code. Check that the 13-character password fits the setup screen's second line.
10. **Reset reasons.** With the debug build, read the logged start reason for a power cycle, a reset-button press, and a quick dip of the supply voltage (a brownout) through the outside plug. Only the button may count as a reset-button press; if a dip does too, full setup is reachable from outside the case.

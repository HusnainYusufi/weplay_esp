# Terminal API v1

This is the contract between the ride terminal firmware (ESP8266, this repo) and the backend. It replaces the vendor's SOAP service (`/Service1.asmx`). The firmware in `src/Api.cpp` is the reference client. Anything here marked **must** is something the firmware relies on for correct money handling.

## Principles

- **JSON over HTTP**, UTF-8, `Content-Type: application/json`. The terminals are on the site LAN, so the transport is plain HTTP. Every request and every reply is signed, so nothing can be forged or replayed. Traffic is not encrypted: card numbers are visible on the LAN.
- **Money is integer minor units** (paisa): `15000` means Rs. 150.00. There are no floats anywhere.
- **The terminal generates the transaction id** (a UUID v4) before it sends anything. That id is the idempotency key, and every retry reuses it.
- **Every play ends up settled.** Each play the terminal starts reaches the server in one of two forms:
  - as a play: the ride was given;
  - as a void: no ride was given.
  
  This holds however many timeouts, retries and reboots happen along the way.
- **User-Agent** is `WP2-ESP8266-<version>`, with ` WP-FLEET-BUILD` added in fleet builds. It is for logs only; nothing is signed over it.

## Authentication

Each terminal has a `device_id` (`[A-Za-z0-9_-]{1,64}`) and its own 32-byte secret key. The backend stores the key per device. Generate a fresh one for each terminal; never share a key between terminals.

### Request headers

| Header | Value |
|---|---|
| `X-Device-Id` | the device id |
| `X-Timestamp` | the terminal's clock, Unix seconds (`0` if it has no clock yet) |
| `X-Nonce` | 32 lowercase hex characters, random per request |
| `X-Signature` | `hex(HMAC-SHA256(key, string_to_sign))`, lowercase |

```
string_to_sign = METHOD + "\n" + PATH + "\n" + TIMESTAMP + "\n" + NONCE + "\n" + hex(SHA256(body))
```

- `PATH` is the request path exactly as sent, for example `/v1/plays`. The API uses no query strings.
- `TIMESTAMP` is the decimal text of `X-Timestamp`.
- For a GET request the body is empty. Its SHA-256 is `e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855`.

The server **must**:
1. Look up the key by `X-Device-Id`. If the device is unknown, answer `401`.
2. Recompute the signature and compare it in constant time. If it doesn't match, answer `401`.
3. Except on `GET /v1/time`, reject a timestamp more than 300 s away from server time (answer `401`).
4. Except on `GET /v1/time`, reject a `(device_id, nonce)` pair already seen within the last 600 s (answer `401`).

`GET /v1/time` skips checks 3 and 4 because a terminal that has just booted has no clock. Replay of that reply is still impossible, because the reply is bound to the request's random nonce (see below).

### Reply signature

Every reply other than `401` **must** carry:

```
X-Signature: hex(HMAC-SHA256(key, "RESP\n" + request_signature + "\n" + STATUS + "\n" + hex(SHA256(reply_body))))
```

- `request_signature` is the `X-Signature` the terminal sent.
- `STATUS` is the HTTP status code in decimal.

This binds the reply to the request, so a recorded reply cannot be replayed to a later request.

The terminal treats an unsigned or wrongly signed reply as *no reply*. That is deliberate: a forged "declined" or "rejected" must never make the terminal drop a play. It applies to 4xx replies too. An unsigned 4xx is retried, never acted on.

### Test vector

```
key        000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f
request    POST /v1/plays
timestamp  1765800000
nonce      00112233445566778899aabbccddeeff
body       {"txn_id":"0f8fad5b-d9cb-469f-a165-70867728950e","card":"24870484849546856675113103","item_id":1271,"mode":"online","amount":15000,"device_time":1765800000}
body sha   abe69fa87cd482df4776144d3df3703caa01e5ffa80243a3402b162dff58e262
signature  97856bb0a9d00c6b9a3c8a206cd1ae2c8ed0859185d225f2f71499a244671f59

reply      200
body       {"result":1,"balance":12500,"attempts":0,"redemption_info":0,"promo":false,"offline_eligible":true,"now":1765800001}
body sha   bdeb517bff73aff381ddb40945f37440cb201e0e2f9ee981dded1e4c0922e4b7
signature  be3d7341ae2a880e8207144b3143e1c9ec4701282513d8a070f5a2f2b719835e
```

Sign the bytes as sent and received, never a re-serialised JSON value.

## How the terminal reads status codes

| Status | Terminal behaviour |
|---|---|
| 2xx, signed | Success. Every success body **must** include `now` (server Unix seconds); the terminal sets its clock from it. |
| 401 | Its signature or clock was refused. A 401 is unsigned, so the terminal cannot tell it came from the server: it resyncs time with `GET /v1/time` and counts it as no answer when deciding whether to search for the hub. A play tap shows "Transaction Error" and gives no ride; the play is kept as cancelled and voided once the server answers signed, in case it was charged on the way. Queued records are retried. |
| 408, 429, 5xx, no answer, bad signature | Outcome unknown. A play is decided by the offline policy and settled later with the same `txn_id`. Queued records are retried with backoff (2 s doubling to 60 s). |
| Other 4xx, signed | Final: the server refused this request and did not act on it. A tap shows "Transaction Error"; a queued record is dropped. Use it only when retrying can never succeed, such as 409 (conflict) or 422 (invalid body). |

Error bodies may be `{"error": "<code>", "message": "<text>"}`. The terminal only logs them.

## Endpoints

### `GET /v1/time`

Gives the server time and serves as the health check. The terminal calls it when idle and nothing else has reached the server for 20 s.

```json
{ "now": 1765800000, "hub": "192.168.1.20:8080", "config_rev": "3f9a0c21d4e5b678" }
```

A site hub adds `hub`: the address and port it took the request on, as it sees them. The reply is signed, so a terminal can use it to check that an address found by search is the hub itself and not a host relaying to it (see Setup). The cloud leaves it out.

`config_rev` (optional): 16 lowercase hex digits that change whenever this terminal's config would (the hub uses the first 16 hex digits of the SHA-256 of the config reply without `now`; when there is no config, such as no ride yet, it reflects that error). The config reply carries the same value. When `/v1/time` gives a revision other than that of the config the terminal fetched last, the terminal fetches its config at once, so a change in the portal reaches it within the 20 s health interval. A fetch answered with an error records `/v1/time`'s revision instead, so the same error is not fetched again until the revision changes. The terminal keeps the revision in RAM and fetches its config once at every start. Without `config_rev` (an older hub), or with anything but 16 hex digits, it fetches every 30 minutes.

### `GET /v1/devices/{device_id}/config`

Gives the ride this terminal sells. The terminal fetches it at start, every 30 minutes, when `/v1/time` shows a new `config_rev`, and after a play declined with result `2` (the price it showed is gone). It keeps the last good one on flash so it can sell offline.

```json
{
  "item_id": 1271,
  "status": 1,
  "game_name": "Bumper Cars",
  "unit": "Rs.",
  "price": 15000,
  "pulse_pin_1": 14,
  "pulse_pin_2": 12,
  "pulse_ms": 200,
  "settle_ms": 3000,
  "pulses": 1,
  "redemption_info": 0,
  "offline_grace_plays": 3,
  "config_rev": "3f9a0c21d4e5b678",
  "now": 1765800000
}
```

| Field | Meaning and limits (the terminal rejects the whole config if any is out of range) |
|---|---|
| `item_id` | the ride's item id, > 0 |
| `status` | `1` selling; `3` paused (shows "Wait!" as the price); anything else means the ride is unavailable ("Connection Error") |
| `game_name` | up to 32 characters, shown on the idle screen |
| `unit` | currency label, up to 8 characters |
| `price` | price per play in minor units, 0 to 10,000,000 |
| `pulse_pin_1` | coin line GPIO: one of 12, 13, 14, 15, 16 |
| `pulse_pin_2` | second coin line GPIO from the same set and different from `pulse_pin_1`, or `null` for none |
| `pulse_ms` | coin pulse high and low time, 20 to 1000 |
| `settle_ms` | how long the result screen stays up, 0 to 10000 |
| `pulses` | coin pulses per play, 1 to 10 |
| `redemption_info` | `15` for a ticket-redemption ride, otherwise any other value (legacy RedemptionInfo) |
| `config_rev` | optional, as in `/v1/time`; read even when the config is refused, so a bad config is not fetched again until it changes |
| `offline_grace_plays` | offline plays a card may have before it must be seen online again, 0 to 10; `0` turns offline play off. Optional: without it the terminal allows 3. Any other value (out of range, not a whole number) fails the config |

A config that fails these checks gets a signed `422` or `200` with the bad value. Either way the terminal keeps running its previous config and logs which field it refused.

### `POST /v1/plays`

A card was tapped (`mode: "online"`), or a ride was already given while the server was unreachable (`mode: "offline"`).

```json
{
  "txn_id": "0f8fad5b-d9cb-469f-a165-70867728950e",
  "card": "24870484849546856675113103",
  "item_id": 1271,
  "mode": "online",
  "amount": 15000,
  "device_time": 1765800000
}
```

- `card` is the 26-character legacy card number, unchanged from the old system: `"2"`, then the decimal ASCII code of each of the 10 tag characters, then `"13103"`. Existing card records match it as they are.
- `amount` is the price the terminal showed.
- `device_time` is when the tap happened by the terminal's clock, or `null` if it had none.

Reply `200`:

```json
{
  "result": 1,
  "balance": 12500,
  "attempts": 0,
  "redemption_info": 0,
  "promo": false,
  "offline_eligible": true,
  "now": 1765800001
}
```

| Field | Meaning |
|---|---|
| `result` | legacy result code (table below) |
| `balance` | card balance after this play, minor units. Shown for codes 1 and 8. |
| `attempts` | plays left on an attempts card. Shown for code 9. |
| `redemption_info` | as in config; the per-play value wins when online |
| `promo` | free promotional play (was the message "Enjoy, Promo its free!") |
| `offline_eligible` | whether this terminal may let this card play offline later. Send `true` only for money-balance cards in good standing. |

| `result` | Meaning | Ride |
|---|---|---|
| 1 | Approved | yes |
| 2 | Price not available | no |
| 3 | Card disabled | no |
| 4 | Non-promotional game | no |
| 5 | Ride disabled | no |
| 6 | Invalid card | no |
| 7 | Account not available | no |
| 8 | Low balance (`balance` shown) | no |
| 9 | Approved on an attempts card (`attempts` shown) | yes |

Any other code shows "Transaction Error", with no ride.

#### Idempotency and settlement (**must**)

The server keys plays by `(device_id, txn_id)`.

1. **First `online` request.** Decide the play, store the reply, and return it. Codes 1 and 9 debit the card; all other codes leave it unchanged.
2. **Repeat of the same `txn_id`.**
   - If `card` and `item_id` match, return the stored reply unchanged. Never decide or debit again.
   - If they differ, return `409`.
3. **`offline` request.** The ride has been given. The server must record it whatever its balance rules say, even if that takes the balance below zero. Return `200`.
   - **New `txn_id`:** debit `amount` and record the play.
   - **`txn_id` already approved online** (this happens when the terminal timed out but the server had processed the request): change nothing and return the stored reply.
   - **`txn_id` that was declined online:** turn it into a recorded play, debit `amount`, and return `200` with `result: 1`.
4. **Voided `txn_id`.** Any later play request returns `409`.

The terminal sends `offline` plays oldest first, one at a time, as soon as the server answers again. When an offline play has gone through, it ignores the reply body.

### `POST /v1/plays/{txn_id}/void`

No ride was given for this `txn_id`. It covers two cases:
- the terminal lost power mid-request;
- the reply never came and the offline policy refused the tap.

```json
{ "card": "24870484849546856675113103", "item_id": 1271, "device_time": 1765800000 }
```

The server **must**:
- if the play was approved and debited, reverse the debit and mark it voided;
- if the play was declined, or the server never saw it, record a tombstone so that a delayed copy of the original request cannot debit the card later.

In every case it replies `200` with `{ "voided": true, "now": ... }`. Voiding an already-voided id is a no-op that also returns `200`. Voiding an id that has been recorded as an `offline` play returns `409`. The terminal never sends both for the same id.

### `POST /v1/redemptions`

A game ended on a ticket-redemption ride. The redemption module reports how many tickets were won (`board`) and how many came out of the dispenser (`dispensed`). The difference is credited as e-tickets.

```json
{
  "txn_id": "b3f1c2de-1111-4a2b-9c3d-123456789abc",
  "card": "24870484849546856675113103",
  "item_id": 1271,
  "board": 10,
  "dispensed": 7,
  "etickets": 3,
  "device_time": 1765800100
}
```

- `card` is the card that paid for the game, or `null` if no card paid since the last game (for example a coin play).
- Idempotent per `(device_id, txn_id)`: a repeat returns the stored reply.

Reply `200`:

```json
{ "etickets_count": 3, "ticket_balance": 120, "now": 1765800101 }
```

The terminal shows "E-Ticket Win" and "Ticket Balance" only when both values are above zero. Redemptions recorded while the server was unreachable are sent later, like offline plays.

## Setup

How a terminal with no settings finds the site hub and gets its identity and key, from a 16-digit setup code typed into its setup page (README, "Setting up a terminal"). Site hubs only; the cloud does not serve it.

### Finding the hub

The terminal broadcasts the 17 bytes `WEPLAY-DISCOVER 1` to UDP port **8080** of its subnet. Each hub answers, from its own address, `WEPLAY-HUB 1 <port>`: the HTTP port of the terminal API. Any host on the network can answer, so the answer proves nothing. The terminal listens for the whole search (1.5 s in service, 4 s in setup) and keeps up to four different answers. It then uses an address only once the hub has proved it:

- In service, and in setup without a code, it calls `GET /v1/time` signed with its own key. Setup opened by power cycles is always of this kind: a terminal that already has an identity takes a setup code only in full setup, opened from the reset button inside its case (README, "Setting up a terminal"). So a host that answers the search cannot become a terminal's hub by inventing a code. The address is kept only if the signed reply's `hub` names that same address; if it names another, that one is tried instead. Until an address is proved the terminal keeps the last proved one.
- In setup with a code, the `POST /v1/setup` reply is keyed by the code, so only the real hub can answer it. Each answer is tried in turn.

A terminal in service searches again after three calls in a row with no signed answer (no answer, an unsigned reply or a 401), at most once a minute.

### `POST /v1/setup`

Unsigned: the setup code takes the place of the device signature. With `S = PBKDF2-HMAC-SHA256(code, "weplay-setup-v1", 10000 iterations, 32 bytes)`, where `code` is the 16 digits without spaces (10^16 codes, each costing 10000 PBKDF2 iterations, so a captured request cannot be searched offline):

```json
{ "version": 1, "tapper_pub": "<T: 64 hex>", "mac": "<hex HMAC-SHA256(S, \"SETUP1\\n\" + T)>" }
```

`T` is a fresh X25519 public key (the raw 32-byte u-coordinate, lowercase hex). The reply, `200`:

```json
{ "device_id": "ride-01", "hub_pub": "<H: 64 hex>", "key_box": "<64 hex>", "mac": "<64 hex>" }
```

- `H` is the hub's fresh X25519 public key.
- `key_box` = device key XOR HMAC-SHA256(X25519 shared secret, `"SETUP1-KEY\n" + T + "\n" + H`).
- `mac` = HMAC-SHA256(S, `"SETUP1-REPLY\n" + T + "\n" + H + "\n" + device_id + "\n" + key_box`).

The terminal **must** check `mac` before using anything in the reply, and refuse an all-zero shared secret. Each code works once: the hub marks it used before it answers. Errors: `403` wrong, used or expired code; `422` malformed body or unusable public key; `429` too many tries (6 a minute per IPv4 address or IPv6 /64); `503` the hub has not loaded its configuration yet.

## What the terminal does on its own

The server can rely on these limits. They are set in `src/config.h`.

- **Offline plays.** A card may play offline only if all of these hold:
  - an online reply in the last 24 h said `offline_eligible: true`;
  - its last known balance, less offline plays not yet accepted by the server, covers the price;
  - it has played offline fewer times since that reply than `offline_grace_plays` (3 when the config has none; 0 means never).
  
  A later reply for the card with `offline_eligible` false, whatever its result, takes it off the terminal's offline list.
  
  Unknown cards are refused offline.
- **Queue.** At most 240 unsettled records, all kept on flash. When the queue is full, new taps are refused ("Transaction Error") rather than played without a record.
- **Timeouts.** 4 s for a tap (a player is waiting), 2.5 s for background calls.
- **Taps.** The same card is ignored for 2.5 s after its result, and while it stays on the reader. A different card is served immediately.

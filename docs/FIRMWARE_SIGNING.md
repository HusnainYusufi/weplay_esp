# Signed firmware

From firmware 1.3.0 a terminal installs an update over the air only if the image is signed with Tritech's firmware signing key. The OTA password (derived from each terminal's device key) still decides who may start an update; the signature decides what may be installed. Someone who learns a device key can no longer put their own firmware on a terminal from the park Wi-Fi.

## The format

The same one the cloud already checks (fse_backend, `src/platform/firmware-image.ts`) and the ESP8266 core's `tools/signing.py` writes:

```
image bytes | RSA PKCS#1 v1.5 signature of SHA-256(image) | signature length, 4 bytes little-endian
```

The key is RSA, 2048 bits or more (use 3072). The terminal checks the signature with the public key compiled into its firmware (`BearSSL::SigningVerifier`), after the image is written and before it may boot. An image that fails is never started, and the terminal carries on with the firmware it has.

## Once: make the key pair (Tritech)

Do this once, on a trusted PC. `openssl` comes with Git for Windows (`C:\Program Files\Git\usr\bin\openssl.exe`).

```sh
openssl genrsa -out weplay-firmware-private.pem 3072
openssl rsa -in weplay-firmware-private.pem -pubout -out firmware-public.pem
openssl pkey -pubin -in firmware-public.pem -outform DER | openssl dgst -sha256
```

The last line prints the key's fingerprint. Write it down: every build prints it too.

**The private key** (`weplay-firmware-private.pem`):

- never goes into git, this folder, a build server, the cloud server or a chat. The build refuses a signing key inside this folder, and `.gitignore` ignores `*.key`, `*private*.pem` and everything in `keys/` except the public key;
- lives on an encrypted USB drive (for example BitLocker To Go), plugged in only to sign, with a second copy in a safe. If it is lost, terminals can no longer be updated over the air, only over USB.

**The public key** (`firmware-public.pem`) is not secret:

1. Put it in this repository as `keys/firmware-public.pem` and commit it. Every build compiles it in.
2. Put the same file on the cloud server as `deploy/secrets/firmware-public.pem` with `FIRMWARE_PUBLIC_KEY_FILE` set (fse_backend `deploy/README.md`, step 3). The cloud then accepts only images signed with the pair.

## Every release

With the USB drive plugged in (PowerShell):

```powershell
$env:WEPLAY_SIGNING_KEY = 'E:\weplay-firmware-private.pem'
python -m platformio run -e esp8266-fleet
Remove-Item Env:WEPLAY_SIGNING_KEY
```

The build writes `.pio/build/esp8266-fleet/firmware.bin.signed` and checks it against `keys/firmware-public.pem`; a private key that is not the pair of that public key stops the build. Upload `firmware.bin.signed` in the admin app (Firmware). The private key is only handed to `openssl` by its path; the build never reads or prints it. If `openssl` is not on `PATH` or in Git for Windows' usual folder, set `WEPLAY_OPENSSL` to its full path.

To update one terminal from a laptop on the same Wi-Fi, build `esp8266` the same way and send the signed file:

```sh
python ~/.platformio/packages/framework-arduinoespressif8266/tools/espota.py -i <terminal IP> -a <OTA password> -f .pio/build/esp8266/firmware.bin.signed
```

`pio run -t upload --upload-port <IP>` sends the unsigned `firmware.bin`, which the terminal refuses.

Signing on another PC: build without `WEPLAY_SIGNING_KEY`, copy `firmware.bin` there and run the core's tool (`tools/signing.py` in the ESP8266 core):

```sh
python signing.py --mode sign --privatekey weplay-firmware-private.pem --bin firmware.bin --out firmware.bin.signed
```

## Builds and keys

| Build | Without `keys/firmware-public.pem` | With it |
|---|---|---|
| `esp8266` (release) | stops with a message | takes only signed images over the air |
| `esp8266-fleet` (for the cloud) | stops with a message | the same, marked `WP-FLEET-BUILD`, which the cloud requires |
| `esp8266-debug` (bench) | builds, and takes **no** update over the air (USB only) | takes only signed images over the air |

The build also refuses a key file that holds a private key, is not PEM, is not RSA, or is under 2048 bits. `WEPLAY_FIRMWARE_PUBLIC_KEY` may name a different public key file, for tests; the fingerprint the build prints shows which key went in.

Over USB the terminal does not check signatures: USB needs the case open. Both `firmware.bin` and `firmware.bin.signed` flash fine over USB.

## Moving to signed updates, and changing the key

- Terminals on 1.2.x do not check signatures. They take 1.3.0 over the air with their OTA password, as before; from then on they take only signed images.
- If the private key leaks: make a new pair, build a release with the new public key, sign it with the **old** key (the terminals still trust that one) and roll it out. Then change the public key on the cloud and retire the old key.

## Not yet

The cloud names a release for each site (`fw_version` in the terminal config) and serves it at `/v1/firmware/<version>`, but the terminal does not fetch it yet: updates reach terminals by ArduinoOTA (`espota.py`) only. When that fetch is added it goes through the same updater, so the same signature check applies.

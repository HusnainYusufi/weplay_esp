# PlatformIO pre-build script (platformio.ini, extra_scripts). See
# docs/FIRMWARE_SIGNING.md.
#
# 1. Compiles the firmware signing public key into the build: the terminal
#    then installs, over the air, only images signed with the matching
#    private key. The key is keys/firmware-public.pem, an RSA public key of
#    at least 2048 bits in PEM ("BEGIN PUBLIC KEY"). It is not a secret and
#    is kept in git. WEPLAY_FIRMWARE_PUBLIC_KEY may name another file.
#    A release build (custom_firmware_key = required, the default) stops if
#    the key is missing or wrong. A bench build (optional) goes on without
#    one, and that firmware then takes no update over the air at all.
#
# 2. After the build, if WEPLAY_SIGNING_KEY names the private key (a file
#    outside this repository), signs firmware.bin into firmware.bin.signed
#    with the ESP8266 core's tools/signing.py, and checks the result against
#    the public key compiled in. The private key is only ever passed to
#    openssl by its path; nothing here reads or prints it.

Import("env")  # noqa: F821 (SCons)

import base64
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys

PROJECT_DIR = env.subst("$PROJECT_DIR")  # noqa: F821
BUILD_DIR = env.subst("$BUILD_DIR")  # noqa: F821
DEFAULT_KEY = os.path.join(PROJECT_DIR, "keys", "firmware-public.pem")
RSA_OID = bytes.fromhex("2a864886f70d010101")
MIN_BITS = 2048
DOC = "docs/FIRMWARE_SIGNING.md"


def stop(message):
    sys.stderr.write("\n*** Firmware signing key: %s\n*** See %s\n\n" % (message, DOC))
    env.Exit(1)  # noqa: F821


def der_item(data, pos):
    """One DER item at pos: (tag, contents, position after it)."""
    if pos + 2 > len(data):
        raise ValueError("truncated")
    tag = data[pos]
    length = data[pos + 1]
    pos += 2
    if length & 0x80:
        n = length & 0x7F
        if n == 0 or n > 4 or pos + n > len(data):
            raise ValueError("bad length")
        length = int.from_bytes(data[pos:pos + n], "big")
        pos += n
    if pos + length > len(data):
        raise ValueError("truncated")
    return tag, data[pos:pos + length], pos + length


def rsa_bits(der):
    """Modulus size of an RSA SubjectPublicKeyInfo; ValueError otherwise."""
    tag, spki, end = der_item(der, 0)
    if tag != 0x30 or end != len(der):
        raise ValueError("not a public key")
    tag, algorithm, pos = der_item(spki, 0)
    if tag != 0x30:
        raise ValueError("not a public key")
    tag, oid, _ = der_item(algorithm, 0)
    if tag != 0x06 or oid != RSA_OID:
        raise ValueError("not an RSA key (the cloud and the terminal take RSA only)")
    tag, bits, _ = der_item(spki, pos)
    if tag != 0x03 or not bits or bits[0] != 0:
        raise ValueError("not a public key")
    tag, rsa, _ = der_item(bits, 1)
    if tag != 0x30:
        raise ValueError("not an RSA key")
    tag, modulus, _ = der_item(rsa, 0)
    modulus = modulus.lstrip(b"\0")
    if tag != 0x02 or not modulus:
        raise ValueError("not an RSA key")
    return (len(modulus) - 1) * 8 + modulus[0].bit_length()


def read_public_key(path):
    """(DER bytes, modulus bits) of the PEM public key at path, or stops."""
    with open(path, "r", encoding="ascii", errors="replace") as f:
        text = f.read()
    if "PRIVATE" in text:
        stop("%s holds a PRIVATE key. Delete it now, never commit it, and keep the private key "
             "only where %s says. The build needs the public key only." % (path, DOC))
    m = re.search(r"-----BEGIN PUBLIC KEY-----(.*?)-----END PUBLIC KEY-----", text, re.S)
    if not m:
        stop("%s is not a PEM public key (-----BEGIN PUBLIC KEY-----)" % path)
    try:
        der = base64.b64decode("".join(m.group(1).split()), validate=True)
        bits = rsa_bits(der)
    except ValueError as e:
        stop("%s: %s" % (path, e))
    if bits < MIN_BITS:
        stop("%s is a %d-bit RSA key; use %d bits or more" % (path, bits, MIN_BITS))
    return der, bits


def write_if_changed(path, text):
    old = None
    if os.path.exists(path):
        with open(path, "r", encoding="ascii") as f:
            old = f.read()
    if old != text:
        with open(path, "w", encoding="ascii", newline="\n") as f:
            f.write(text)


def header(der, bits, fingerprint, source):
    rows = []
    for i in range(0, len(der), 16):
        rows.append("    " + " ".join("0x%02x," % b for b in der[i:i + 16]))
    return (
        "#pragma once\n"
        "// Made by tools/firmware_key.py from %s. Do not edit.\n"
        "#include <pgmspace.h>\n"
        "#include <stdint.h>\n\n"
        "#define WP_FIRMWARE_KEY 1\n"
        "// RSA-%d. SHA-256 of the key (DER): %s\n"
        "static const uint8_t kFirmwareKeyDer[] PROGMEM = {\n%s\n};\n"
        % (source, bits, fingerprint, "\n".join(rows))
    )


key_path = os.environ.get("WEPLAY_FIRMWARE_PUBLIC_KEY") or DEFAULT_KEY
mode = env.GetProjectOption("custom_firmware_key", "required")  # noqa: F821
gen_dir = os.path.join(BUILD_DIR, "wp_key")
os.makedirs(gen_dir, exist_ok=True)
env.Append(CPPPATH=[gen_dir])  # noqa: F821
key_der = None
key_bits = 0

if os.path.isfile(key_path):
    key_der, key_bits = read_public_key(key_path)
    fingerprint = hashlib.sha256(key_der).hexdigest()
    source = os.path.relpath(key_path, PROJECT_DIR).replace("\\", "/")
    write_if_changed(os.path.join(gen_dir, "FirmwareKey.h"), header(key_der, key_bits, fingerprint, source))
    print("Firmware signing key: %s, RSA-%d, SHA-256 %s" % (source, key_bits, fingerprint))
elif mode == "optional":
    write_if_changed(os.path.join(gen_dir, "FirmwareKey.h"),
                     "#pragma once\n// Made by tools/firmware_key.py: no key. Do not edit.\n"
                     "#define WP_FIRMWARE_KEY 0\n")
    print("Firmware signing key: none (%s missing). This bench build takes NO update over the air."
          % key_path)
else:
    stop("%s is missing. A release build must carry the public key, or the terminal could not "
         "check the images it is sent." % key_path)


# ---- signing ----------------------------------------------------------------

def find_openssl():
    """Directory holding openssl: on PATH, WEPLAY_OPENSSL, or Git for Windows'."""
    named = os.environ.get("WEPLAY_OPENSSL")
    if named:
        return os.path.dirname(os.path.abspath(named))
    found = shutil.which("openssl")
    if found:
        return os.path.dirname(found)
    for d in (r"C:\Program Files\Git\usr\bin", r"C:\Program Files\Git\mingw64\bin"):
        if os.path.isfile(os.path.join(d, "openssl.exe")):
            return d
    return None


def sign_image(source, target, env):
    firmware = target[0].get_abspath()
    signed = firmware + ".signed"
    if os.path.exists(signed):
        os.remove(signed)  # never leave an older signed image beside a new build
    private_key = os.environ.get("WEPLAY_SIGNING_KEY")
    if not private_key:
        print("firmware.bin is NOT signed; terminals take it over USB only. To sign it, set "
              "WEPLAY_SIGNING_KEY (%s)." % DOC)
        return 0
    if key_der is None:
        sys.stderr.write("*** Cannot sign: this build has no public key to check against.\n")
        return 1
    private_key = os.path.abspath(private_key)
    if not os.path.isfile(private_key):
        sys.stderr.write("*** WEPLAY_SIGNING_KEY: no such file\n")
        return 1
    project = os.path.normcase(os.path.abspath(PROJECT_DIR)) + os.sep
    if os.path.normcase(private_key).startswith(project):
        sys.stderr.write("*** The private key is inside the project folder. Move it out (it must never "
                         "reach git), then build again. See %s\n" % DOC)
        return 1
    openssl_dir = find_openssl()
    if openssl_dir is None:
        sys.stderr.write("*** openssl not found: put it on PATH or set WEPLAY_OPENSSL. See %s\n" % DOC)
        return 1
    run_env = dict(os.environ)
    run_env["PATH"] = openssl_dir + os.pathsep + run_env.get("PATH", "")
    signing_py = os.path.join(env.PioPlatform().get_package_dir("framework-arduinoespressif8266"),
                              "tools", "signing.py")
    subprocess.run([env.subst("$PYTHONEXE"), signing_py, "--mode", "sign", "--privatekey", private_key,
                    "--bin", firmware, "--out", signed], env=run_env, capture_output=True)
    if not os.path.isfile(signed):
        sys.stderr.write("*** Signing failed (openssl could not use the private key?)\n")
        return 1

    # Check what signing.py wrote: the image, the signature, its length.
    with open(firmware, "rb") as f:
        image = f.read()
    with open(signed, "rb") as f:
        data = f.read()
    sig_len = struct.unpack("<I", data[-4:])[0] if len(data) >= 4 else 0
    sig = data[len(image):len(data) - 4]
    problem = None
    if sig_len != key_bits // 8 or data[:len(image)] != image or len(sig) != sig_len:
        problem = "the signed image does not have the layout the terminal expects"
    else:
        sig_file = os.path.join(BUILD_DIR, "firmware.sig")
        with open(sig_file, "wb") as f:
            f.write(sig)
        verify = subprocess.run(["openssl", "dgst", "-sha256", "-verify", key_path, "-signature", sig_file,
                                 firmware], env=run_env, capture_output=True, text=True)
        os.remove(sig_file)
        if verify.returncode != 0 or "Verified OK" not in verify.stdout:
            problem = ("the signature does not match %s: that private key is not the pair of the "
                       "public key compiled in" % os.path.relpath(key_path, PROJECT_DIR))
    if problem:
        os.remove(signed)
        sys.stderr.write("*** Not signed: %s.\n" % problem)
        return 1
    print("Signed: %s (RSA-%d, checked against the public key)" % (signed, key_bits))
    return 0


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", sign_image)  # noqa: F821

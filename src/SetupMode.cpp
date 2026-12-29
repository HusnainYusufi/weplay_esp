#include "SetupMode.h"

#include <ArduinoJson.h>
#include <DNSServer.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <bearssl/bearssl.h>
#include <new>

#include "Api.h"
#include "Discovery.h"
#include "Log.h"
#include "Protocol.h"
#include "Text.h"
#include "config.h"

namespace {

constexpr uint32_t kGiveUpMs = 15UL * 60 * 1000;  // only when there are settings to go back to
constexpr uint32_t kJoinTimeoutMs = 20000;
constexpr uint32_t kFindTimeoutMs = 4000;
constexpr uint16_t kClaimTimeoutMs = 10000;
constexpr uint32_t kRestartAfterMs = 8000;  // lets the phone show the result first
constexpr size_t kMaxReplyBytes = 1024;
constexpr uint8_t kMaxNetworks = 20;
const IPAddress kApIp(192, 168, 4, 1);
const char kNeedsFullSetup[] =
    "A setup code needs full setup: open the case and press the reset button 3 times.";

enum class Step : uint8_t { Form, Joining, Finding, Claiming, Done, Failed };

struct Job {
  Step step = Step::Form;
  char ssid[wp::Settings::kSsidLen] = {};
  char pass[wp::Settings::kPassLen] = {};
  char code[wp::kSetupCodeDigits + 1] = {};  // empty: keep the identity we have
  uint32_t stepStartMs = 0;
  HubAddress hubs[kMaxHubAnswers] = {};  // what answered the search
  size_t hubCount = 0;
  uint8_t hubIp[4] = {};                 // the one that proved it is our hub
  uint16_t hubPort = 0;
  char message[96] = {};
  char deviceId[wp::Settings::kIdLen] = {};
};

struct Context {
  Hmi* hmi = nullptr;
  Store* store = nullptr;
  const wp::Settings* current = nullptr;
  bool full = false;  // a setup code may be used
  ESP8266WebServer* server = nullptr;
  char apName[24] = {};
  char apPass[wp::kSetupPassLen + 1] = {};
  char networks[kMaxNetworks][wp::Settings::kSsidLen] = {};
  uint8_t networkCount = 0;
  bool scanning = false;
  Job job;
  uint32_t doneMs = 0;
};

Context ctx;

void wipe(void* p, size_t n) {
  volatile uint8_t* b = static_cast<volatile uint8_t*>(p);
  while (n-- > 0) *b++ = 0;
}

// ---- display ------------------------------------------------------------

void showLines(const char* a, const char* b, const char* c) {
  wp::Screen s;
  s.page = wp::Page::Error;
  wp::copyText(s.line1, sizeof(s.line1), a);
  wp::copyText(s.line2, sizeof(s.line2), b);
  wp::copyText(s.line3, sizeof(s.line3), c);
  ctx.hmi->showScreen(s, "");
}

// Network, password, address. The password alone fills the line that
// "Pass " and 10 characters did (makeSetupPassword).
void showJoinInfo() { showLines(ctx.apName, ctx.apPass, "192.168.4.1"); }

void setStep(Step step, const char* message) {
  ctx.job.step = step;
  ctx.job.stepStartMs = millis();
  wp::copyText(ctx.job.message, sizeof(ctx.job.message), message);
  LOGF("setup: %s", message);
  switch (step) {
    case Step::Joining:
    case Step::Finding:
    case Step::Claiming:
      showLines("Setting up", message, "");
      break;
    case Step::Done:
      showLines("Set up as", ctx.job.deviceId, "Restarting");
      break;
    case Step::Failed:
    case Step::Form:
      showJoinInfo();
      break;
  }
}

// ---- crypto -------------------------------------------------------------
//
// The terminal has a 4 KB stack, shared with the Wi-Fi interrupts. BearSSL's
// m15 X25519 took 2.6 KB of it and, inlined into the setup loop, the helpers
// and buffers here 1.8 KB more: the stack overran, wrote over what the core
// needs to pause, and the watchdog restarted the terminal in "Getting the
// key". So: the i15 X25519, which needs 0.8 KB, the helpers out of line, and
// a claim's buffers on the heap (Exchange).

[[gnu::noinline]] void hmacSha256(uint8_t out[32], const uint8_t* key, size_t keyLen, const char* data,
                                  size_t len) {
  br_hmac_key_context kc;
  br_hmac_context hc;
  br_hmac_key_init(&kc, &br_sha256_vtable, key, keyLen);
  br_hmac_init(&hc, &kc, 0);
  br_hmac_update(&hc, data, len);
  br_hmac_out(&hc, out);
}

// PBKDF2-HMAC-SHA256 with one 32-byte output block.
[[gnu::noinline]] void setupSecret(uint8_t out[32], const char* code) {
  br_hmac_key_context kc;
  br_hmac_context hc;
  br_hmac_key_init(&kc, &br_sha256_vtable, code, strlen(code));
  uint8_t u[32];
  br_hmac_init(&hc, &kc, 0);
  br_hmac_update(&hc, wp::kSetupKdfSalt, sizeof(wp::kSetupKdfSalt) - 1);
  static const uint8_t kBlockOne[4] = {0, 0, 0, 1};
  br_hmac_update(&hc, kBlockOne, sizeof(kBlockOne));
  br_hmac_out(&hc, u);
  memcpy(out, u, sizeof(u));
  for (uint32_t i = 1; i < wp::kSetupKdfIterations; ++i) {
    br_hmac_init(&hc, &kc, 0);
    br_hmac_update(&hc, u, sizeof(u));
    br_hmac_out(&hc, u);
    for (uint8_t j = 0; j < 32; ++j) out[j] ^= u[j];
    if ((i & 0x3FF) == 0) yield();  // keeps the watchdog and Wi-Fi fed
  }
  wipe(u, sizeof(u));
}

// point <- scalar * point (X25519). point is a little-endian u-coordinate.
[[gnu::noinline]] bool x25519(uint8_t point[32], const uint8_t scalar[32]) {
  const uint32_t startMs = millis();
  uint32_t done = br_ec_c25519_i15.mul(point, 32, scalar, 32, BR_EC_curve25519);
  LOGF("setup: X25519 took %lu ms", static_cast<unsigned long>(millis() - startMs));
  if (done == 0) return false;
  uint8_t any = 0;
  for (uint8_t i = 0; i < 32; ++i) any |= point[i];
  return any != 0;  // all zero: a low-order point was sent
}

// ---- the work, once the form is sent ----------------------------------

const char kNoKey[] = "The terminal could not make a key. Try again.";

// What a claim works with: on the heap, for the stack's sake (see crypto).
struct Exchange {
  wp::Settings settings;  // the identity and key, once a hub gives them
  uint8_t secret[32];     // from the setup code
  uint8_t scalar[32];     // this try's X25519 private key
  uint8_t tapperPub[32];
  uint8_t hubPub[32];  // then the shared secret
  uint8_t box[32];
  uint8_t mac[32];
  char tapperHex[65];
  char hubHex[65];
  char macHex[65];
  char text[wp::kSetupTextCap];
};

// The claim's JSON, signed with the setup code's secret.
[[gnu::noinline]] String requestBody(Exchange& x) {
  size_t n = wp::setupRequestToSign(x.text, sizeof(x.text), x.tapperHex);
  hmacSha256(x.mac, x.secret, sizeof(x.secret), x.text, n);
  wp::toHex(x.macHex, x.mac, sizeof(x.mac));
  JsonDocument req;
  req["version"] = 1;
  req["tapper_pub"] = x.tapperHex;
  req["mac"] = x.macHex;
  String body;
  serializeJson(req, body);
  return body;
}

// Sends the claim. Returns the HTTP status (0 or less: no answer) and fills
// payload when the answer is small enough to read.
[[gnu::noinline]] int postClaim(const HubAddress& at, const String& body, String& payload) {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(kClaimTimeoutMs);
  http.setReuse(false);
  IPAddress hub(at.ip[0], at.ip[1], at.ip[2], at.ip[3]);
  if (!http.begin(client, hub.toString(), at.port, "/v1/setup")) return 0;
  http.addHeader("Content-Type", "application/json");
  int status = http.POST(body);
  // Too big or cut short leaves payload empty: "an unexpected answer".
  if (status > 0 && !readBody(http, client, payload, kMaxReplyBytes, kClaimTimeoutMs)) payload = String();
  http.end();
  return status;
}

// Takes the hub's answer only if its mac is the one keyed by the setup code.
// Fills x.hubHex, x.hubPub, x.box and x.settings.deviceId, or returns what
// went wrong.
[[gnu::noinline]] const char* readReply(Exchange& x, const String& payload) {
  JsonDocument reply;
  if (deserializeJson(reply, payload) != DeserializationError::Ok) {
    return "The hub gave an unexpected answer. Try again.";
  }
  const char* deviceId = reply["device_id"] | "";
  const char* hubHex = reply["hub_pub"] | "";
  const char* boxHex = reply["key_box"] | "";
  const char* replyMacHex = reply["mac"] | "";
  size_t n = wp::setupReplyToSign(x.text, sizeof(x.text), x.tapperHex, hubHex, deviceId, boxHex);
  if (n > 0) {
    hmacSha256(x.mac, x.secret, sizeof(x.secret), x.text, n);
    wp::toHex(x.macHex, x.mac, sizeof(x.mac));  // what the reply's mac must be
  }
  bool genuine = n > 0 && strlen(replyMacHex) == 64 &&
                 wp::constantTimeEqual(x.macHex, replyMacHex, 64);
  if (!genuine || !wp::validDeviceId(deviceId) || !wp::fromHex(x.hubPub, sizeof(x.hubPub), hubHex) ||
      !wp::fromHex(x.box, sizeof(x.box), boxHex)) {
    return "The answer did not come from your hub. Try again.";
  }
  wp::copyText(x.hubHex, sizeof(x.hubHex), hubHex);  // fromHex took exactly 64 digits
  wp::copyText(x.settings.deviceId, sizeof(x.settings.deviceId), deviceId);
  return nullptr;
}

// Swaps the setup code for this terminal's identity and key at one of the
// addresses that answered the search. x.secret must hold the code's secret.
// Fills x.settings' deviceId and key and returns nullptr, or returns what
// went wrong. Only the real hub can answer with a reply keyed by the code.
// Keeps its own frame small: the X25519 runs on top of it.
[[gnu::noinline]] const char* claim(Exchange& x, const HubAddress& at) {
  ESP.random(x.scalar, sizeof(x.scalar));  // a new key pair for each try
  size_t glen = 0;
  const unsigned char* g = br_ec_c25519_i15.generator(BR_EC_curve25519, &glen);
  if (glen != sizeof(x.tapperPub)) return kNoKey;
  memcpy_P(x.tapperPub, g, sizeof(x.tapperPub));  // g is in flash: byte reads there fault
  if (!x25519(x.tapperPub, x.scalar)) return kNoKey;
  wp::toHex(x.tapperHex, x.tapperPub, sizeof(x.tapperPub));

  String payload;
  int status = postClaim(at, requestBody(x), payload);
  if (status <= 0) return "The hub did not answer. Check the hub PC is on and try again.";
  if (status == 403 || status == 401) {
    return "The hub did not accept that setup code. Check it, or make a new one in the portal.";
  }
  if (status == 404) return "That hub cannot set up terminals yet. Update the hub, then try again.";
  if (status == 429) return "Too many tries. Wait a minute, then try again.";
  if (status == 503) return "The hub has not reached the cloud yet. Check its internet, then try again.";
  if (status != 200 || payload.length() > kMaxReplyBytes) {
    return "The hub gave an unexpected answer. Try again.";
  }

  const char* failure = readReply(x, payload);
  if (failure != nullptr) return failure;
  if (!x25519(x.hubPub, x.scalar)) return "The hub sent a bad key. Try again.";

  // hubPub now holds the shared secret; mac becomes the pad.
  size_t n = wp::setupPadToSign(x.text, sizeof(x.text), x.tapperHex, x.hubHex);
  hmacSha256(x.mac, x.hubPub, sizeof(x.hubPub), x.text, n);
  for (uint8_t i = 0; i < 32; ++i) x.settings.key[i] = x.box[i] ^ x.mac[i];
  return nullptr;
}

void fail(const char* message) {
  WiFi.disconnect();  // stop the station retrying a network that did not work
  setStep(Step::Failed, message);
}

void finish(wp::Settings& settings) {
  wp::copyText(settings.ssid, sizeof(settings.ssid), ctx.job.ssid);
  wp::copyText(settings.pass, sizeof(settings.pass), ctx.job.pass);
  memcpy(settings.hubIp, ctx.job.hubIp, sizeof(settings.hubIp));
  settings.hubPort = ctx.job.hubPort;

  const wp::Settings* current = ctx.current;
  bool newIdentity = current == nullptr || strcmp(current->deviceId, settings.deviceId) != 0;
  if (newIdentity) {
    // Plays not yet sent belong to the identity that recorded them: sent
    // under another, they would be charged to the wrong ride and site.
    if (ctx.store->openCount() > 0) {
      char msg[96];
      if (current != nullptr) {
        snprintf(msg, sizeof(msg), "This terminal still has %u plays to send as %.20s. Use a setup code for it.",
                 ctx.store->openCount(), current->deviceId);
      } else {
        snprintf(msg, sizeof(msg), "This terminal has %u unsent plays and lost its settings. Call support.",
                 ctx.store->openCount());
      }
      fail(msg);
      return;
    }
    ctx.store->forgetRide();  // config and card cache were for the other ride
  }
  if (!ctx.store->saveSettings(settings)) {
    fail("The terminal could not save its settings. Try again.");
    return;
  }
  wp::copyText(ctx.job.deviceId, sizeof(ctx.job.deviceId), settings.deviceId);
  setStep(Step::Done, "Done");
  ctx.doneMs = millis();
}

// Same identity and key, new Wi-Fi or hub address: keeps an address only if
// the hub answers it signed with the key the terminal already has.
[[gnu::noinline]] void keepIdentity() {
  Job& job = ctx.job;
  wp::Clock clock;
  Api api(clock);
  api.begin(*ctx.current);
  for (size_t i = 0; i < job.hubCount; ++i) {
    HubAddress addr = job.hubs[i];
    if (!proveHub(api, addr, kClaimTimeoutMs)) continue;
    memcpy(job.hubIp, addr.ip, sizeof(job.hubIp));
    job.hubPort = addr.port;
    wp::Settings settings = *ctx.current;
    finish(settings);
    wipe(&settings, sizeof(settings));
    return;
  }
  fail(ctx.full ? "No hub on this Wi-Fi knows this terminal. Use a setup code from the portal."
                : "No hub on this Wi-Fi knows this terminal. A setup code needs full setup (below).");
}

// Swaps the setup code for an identity and key at the first address that
// gives them.
[[gnu::noinline]] void claimAny() {
  Job& job = ctx.job;
  Exchange* x = new (std::nothrow) Exchange();
  if (x == nullptr) {
    fail(kNoKey);
    return;
  }
  setupSecret(x->secret, job.code);  // once for every address: it takes a while
  const char* failure = "No hub answered. Try again.";
  for (size_t i = 0; i < job.hubCount; ++i) {
    failure = claim(*x, job.hubs[i]);
    if (failure != nullptr) continue;
    memcpy(job.hubIp, job.hubs[i].ip, sizeof(job.hubIp));
    job.hubPort = job.hubs[i].port;
    break;
  }
  LOGF("setup: stack never below %lu bytes free", static_cast<unsigned long>(ESP.getFreeContStack()));
  if (failure == nullptr) {
    finish(x->settings);
  } else {
    fail(failure);
  }
  wipe(x, sizeof(*x));
  delete x;
}

void stepJob() {
  Job& job = ctx.job;
  uint32_t elapsed = millis() - job.stepStartMs;
  switch (job.step) {
    case Step::Joining: {
      wl_status_t st = WiFi.status();
      if (st == WL_CONNECTED) {
        setStep(Step::Finding, "Looking for the hub");
      } else if (st == WL_WRONG_PASSWORD) {
        fail("Wrong Wi-Fi password.");
      } else if (elapsed > kJoinTimeoutMs) {
        fail(st == WL_NO_SSID_AVAIL ? "That Wi-Fi network was not found. Is it in range?"
                                    : "Could not join that Wi-Fi network. Check the password.");
      }
      return;
    }
    case Step::Finding: {
      job.hubCount = discoverHubs(job.hubs, kFindTimeoutMs);
      if (job.hubCount == 0) {
        fail("No hub answered on this Wi-Fi. Check the hub PC is on and on the same network.");
        return;
      }
      if (job.code[0] == '\0') {
        keepIdentity();
        return;
      }
      if (!ctx.full) {  // handleSetup refuses this already
        fail(kNeedsFullSetup);
        return;
      }
      setStep(Step::Claiming, "Getting the key");
      return;
    }
    case Step::Claiming:
      claimAny();
      return;
    default:
      return;
  }
}

// ---- the phone page -----------------------------------------------------

void appendEscaped(String& out, const char* text) {
  for (const char* p = text; *p != '\0'; ++p) {
    switch (*p) {
      case '&': out += F("&amp;"); break;
      case '<': out += F("&lt;"); break;
      case '>': out += F("&gt;"); break;
      case '"': out += F("&quot;"); break;
      case '\'': out += F("&#39;"); break;
      default: out += *p;
    }
  }
}

void collectScan(int found) {
  ctx.networkCount = 0;
  for (int i = 0; i < found && ctx.networkCount < kMaxNetworks; ++i) {
    // Strongest first, each name once, hidden networks left out.
    int best = -1;
    for (int j = 0; j < found; ++j) {
      String name = WiFi.SSID(j);
      if (name.length() == 0 || name.length() >= wp::Settings::kSsidLen) continue;
      bool listed = false;
      for (uint8_t k = 0; k < ctx.networkCount && !listed; ++k) listed = name == ctx.networks[k];
      if (listed) continue;
      if (best < 0 || WiFi.RSSI(j) > WiFi.RSSI(best)) best = j;
    }
    if (best < 0) break;
    wp::copyText(ctx.networks[ctx.networkCount++], wp::Settings::kSsidLen, WiFi.SSID(best).c_str());
  }
  WiFi.scanDelete();
}

const char kHead[] PROGMEM =
    "<!doctype html><html><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Weplay terminal setup</title><style>"
    "body{font:16px/1.4 system-ui,sans-serif;margin:0;background:#fffdf5;color:#111}"
    "header{background:#111;color:#ffd400;padding:14px 18px;font-weight:700}"
    "main{padding:18px;max-width:420px;margin:auto}"
    "label{display:block;margin:14px 0 4px;font-weight:600}"
    "input,select{width:100%;box-sizing:border-box;font-size:17px;padding:10px;border:2px solid #111;border-radius:6px;background:#fff}"
    "button{margin-top:20px;width:100%;font-size:17px;font-weight:700;padding:12px;border:0;border-radius:6px;background:#ffd400;color:#111}"
    ".note{background:#fff3b0;border-left:4px solid #111;padding:10px 12px;margin:12px 0}"
    ".bad{background:#ffe0dc;border-left-color:#c62828}"
    ".ok{background:#dff5e1;border-left-color:#2e7d32}"
    "small{color:#555}a{color:#111}"
    "</style>";

void sendPage(const String& body, bool refresh) {
  String page;
  page.reserve(2600);
  page += FPSTR(kHead);
  if (refresh) page += F("<meta http-equiv=refresh content=2>");
  page += F("</head><body><header>Weplay terminal setup &middot; ");
  appendEscaped(page, ctx.apName);
  page += F("</header><main>");
  page += body;
  page += F("</main></body></html>");
  ctx.server->sendHeader(F("Cache-Control"), F("no-store"));
  ctx.server->send(200, F("text/html"), page);
}

void handleRoot() {
  ESP8266WebServer& server = *ctx.server;
  if (server.hasArg(F("rescan")) && !ctx.scanning) {
    WiFi.scanNetworks(true);
    ctx.scanning = true;
  }
  if (ctx.scanning) {
    int found = WiFi.scanComplete();
    if (found >= 0) {
      collectScan(found);
      ctx.scanning = false;
    }
  }

  const Job& job = ctx.job;
  String body;
  body.reserve(1800);
  switch (job.step) {
    case Step::Joining:
    case Step::Finding:
    case Step::Claiming:
      body += F("<div class=note>");
      appendEscaped(body, job.message);
      body += F("&hellip;</div><p><small>Your phone may drop off this network for a moment. "
                "If it does, join it again.</small></p>");
      sendPage(body, true);
      return;
    case Step::Done:
      body += F("<div class='note ok'>Done. This terminal is set up as <b>");
      appendEscaped(body, job.deviceId);
      body += F("</b> and is restarting. You can leave this page.</div>");
      sendPage(body, false);
      return;
    case Step::Failed:
      body += F("<div class='note bad'>");
      appendEscaped(body, job.message);
      body += F("</div>");
      break;
    case Step::Form:
      break;
  }

  if (ctx.current != nullptr) {
    body += F("<p>This terminal is set up as <b>");
    appendEscaped(body, ctx.current->deviceId);
    body += ctx.full ? F("</b>. Leave the setup code empty to keep that and only change the Wi-Fi.</p>")
                     : F("</b>. Here you can change its Wi-Fi. It keeps that identity, and works only "
                         "with a hub that knows it.</p>");
  }
  body += F("<form method=post action=/setup><label for=ssid>Site Wi-Fi</label><select id=ssid name=ssid>");
  for (uint8_t i = 0; i < ctx.networkCount; ++i) {
    body += F("<option>");
    appendEscaped(body, ctx.networks[i]);
    body += F("</option>");
  }
  body += F("<option value=''>Other (type it below)</option></select>"
            "<input name=other placeholder='Network name, if not listed' maxlength=32 autocapitalize=off>"
            "<small>");
  body += ctx.scanning ? F("Looking for networks&hellip; ") : F("");
  body += F("<a href='/?rescan=1'>Look again</a></small>"
            "<label for=pass>Wi-Fi password</label>"
            "<input id=pass name=pass type=password maxlength=64 autocomplete=off>");
  if (ctx.full) {
    body += F("<label for=code>Setup code</label>"
              "<input id=code name=code inputmode=numeric autocomplete=off placeholder='1234 5678 9012 3456'>"
              "<small>From the portal: Terminals, then this terminal. Each code works once.</small>"
              "<button>Set up</button></form>");
  } else {
    body += F("<button>Change the Wi-Fi</button></form>"
              "<div class=note>To set this terminal up with a setup code from the portal (a new identity, "
              "for example after moving it to another ride), open its case and press the reset button on "
              "the board 3 times, about 2 seconds apart. The full setup page then opens.</div>");
  }
  if (ctx.current != nullptr) {
    body += F("<form method=post action=/leave><button style='background:#eee'>Leave setup, change nothing</button></form>");
  }
  sendPage(body, ctx.scanning);
}

void redirectHome() {
  ctx.server->sendHeader(F("Location"), F("http://192.168.4.1/"));
  ctx.server->send(303, F("text/plain"), F(""));
}

void handleSetup() {
  ESP8266WebServer& server = *ctx.server;
  Job& job = ctx.job;
  if (job.step == Step::Joining || job.step == Step::Finding || job.step == Step::Claiming ||
      job.step == Step::Done) {
    redirectHome();
    return;
  }
  String ssid = server.arg(F("other"));
  ssid.trim();
  if (ssid.length() == 0) ssid = server.arg(F("ssid"));
  String pass = server.arg(F("pass"));
  String code = server.arg(F("code"));
  code.trim();

  const char* problem = nullptr;
  if (ssid.length() == 0 || ssid.length() >= wp::Settings::kSsidLen) {
    problem = "Choose the site Wi-Fi network.";
  } else if (pass.length() != 0 && (pass.length() < 8 || pass.length() >= wp::Settings::kPassLen)) {
    problem = "A Wi-Fi password has 8 to 63 characters.";
  } else if (code.length() != 0 && !ctx.full) {
    problem = kNeedsFullSetup;
  } else if (code.length() == 0 && ctx.current == nullptr) {
    problem = "Enter the setup code from the portal.";
  } else if (code.length() != 0 && !wp::normalizeSetupCode(job.code, code.c_str())) {
    problem = "A setup code has 16 digits.";
  }
  if (problem != nullptr) {
    setStep(Step::Failed, problem);
    redirectHome();
    return;
  }
  if (code.length() == 0) job.code[0] = '\0';
  wp::copyText(job.ssid, sizeof(job.ssid), ssid.c_str());
  wp::copyText(job.pass, sizeof(job.pass), pass.c_str());

  WiFi.disconnect();
  WiFi.begin(job.ssid, job.pass[0] != '\0' ? job.pass : nullptr);
  setStep(Step::Joining, "Joining the Wi-Fi");
  redirectHome();
}

void handleLeave() {
  if (ctx.current == nullptr) {
    redirectHome();
    return;
  }
  sendPage(F("<div class=note>Leaving setup. The terminal is going back to work.</div>"), false);
  delay(500);
  ESP.restart();
}

// Phones check for a captive portal by fetching a known page from the
// internet; answering every such request with a redirect to this page makes
// them open it by themselves.
void handleOther() {
  String host = ctx.server->hostHeader();
  if (host != F("192.168.4.1")) {
    redirectHome();
    return;
  }
  ctx.server->send(404, F("text/plain"), F("Not found"));
}

// With the radio on, ESP.random() draws on RF noise: 13 characters from 30
// easy-to-read ones, 63.8 bits (makeSetupPassword). Out of line: run()'s
// frame stays under everything setup does.
[[gnu::noinline]] void makeApPass() {
  uint32_t random[wp::kSetupPassLen];
  for (uint32_t& r : random) r = ESP.random();
  wp::makeSetupPassword(ctx.apPass, random);
  wipe(random, sizeof(random));
}

}  // namespace

SetupMode::SetupMode(Hmi& hmi, Store& store, const wp::Settings* current, bool full)
    : hmi_(hmi), store_(store), current_(current), full_(full || current == nullptr) {}

void SetupMode::run() {
  ctx.hmi = &hmi_;
  ctx.store = &store_;
  ctx.current = current_;
  ctx.full = full_;

  snprintf(ctx.apName, sizeof(ctx.apName), "Weplay-Setup-%04X",
           static_cast<unsigned>(ESP.getChipId() & 0xFFFF));

  WiFi.persistent(false);
  WiFi.mode(WIFI_AP_STA);
  makeApPass();
  WiFi.disconnect();
  collectScan(WiFi.scanNetworks());
  WiFi.softAPConfig(kApIp, kApIp, IPAddress(255, 255, 255, 0));
  WiFi.softAP(ctx.apName, ctx.apPass);

  DNSServer dns;
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", kApIp);

  ESP8266WebServer server(80);
  ctx.server = &server;
  server.on(F("/"), HTTP_GET, handleRoot);
  server.on(F("/setup"), HTTP_POST, handleSetup);
  server.on(F("/leave"), HTTP_POST, handleLeave);
  server.onNotFound(handleOther);
  server.begin();

  setStep(Step::Form, "Waiting for a phone");
  LOGF("setup mode: %s, %s", ctx.apName, ctx.full ? "full" : "Wi-Fi only");
  const uint32_t startMs = millis();
  for (;;) {
    dns.processNextRequest();
    server.handleClient();
    stepJob();
    if (ctx.job.step == Step::Done && millis() - ctx.doneMs > kRestartAfterMs) break;
    bool busy = ctx.job.step == Step::Joining || ctx.job.step == Step::Finding ||
                ctx.job.step == Step::Claiming;
    if (ctx.current != nullptr && !busy && millis() - startMs > kGiveUpMs) {
      LOGF("setup: nothing done, back to work");
      break;
    }
    delay(2);
  }
  server.stop();
  dns.stop();
  ESP.restart();
  for (;;) {
  }
}

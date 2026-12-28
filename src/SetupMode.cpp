#include "SetupMode.h"

#include <ArduinoJson.h>
#include <DNSServer.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <bearssl/bearssl.h>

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
  ESP8266WebServer* server = nullptr;
  char apName[24] = {};
  char apPass[11] = {};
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

void showJoinInfo() {
  char pass[24];
  snprintf(pass, sizeof(pass), "Pass %s", ctx.apPass);
  showLines(ctx.apName, pass, "192.168.4.1");
}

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

void hmacSha256(uint8_t out[32], const uint8_t* key, size_t keyLen, const char* data, size_t len) {
  br_hmac_key_context kc;
  br_hmac_context hc;
  br_hmac_key_init(&kc, &br_sha256_vtable, key, keyLen);
  br_hmac_init(&hc, &kc, 0);
  br_hmac_update(&hc, data, len);
  br_hmac_out(&hc, out);
}

// PBKDF2-HMAC-SHA256 with one 32-byte output block.
void setupSecret(uint8_t out[32], const char* code) {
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
bool x25519(uint8_t point[32], const uint8_t scalar[32]) {
  const br_ec_impl* ec = &br_ec_c25519_m15;
  if (ec->mul(point, 32, scalar, 32, BR_EC_curve25519) == 0) return false;
  uint8_t any = 0;
  for (uint8_t i = 0; i < 32; ++i) any |= point[i];
  return any != 0;  // all zero: a low-order point was sent
}

// ---- the work, once the form is sent ----------------------------------

// Swaps the setup code for this terminal's identity and key at one of the
// addresses that answered the search. Fills the settings' deviceId and key
// and returns nullptr, or returns what went wrong. Only the real hub can
// answer with a reply keyed by the setup code.
const char* claim(wp::Settings& out, const HubAddress& at) {
  uint8_t secret[32];
  setupSecret(secret, ctx.job.code);

  uint8_t scalar[32];
  ESP.random(scalar, sizeof(scalar));
  size_t glen = 0;
  const unsigned char* g = br_ec_c25519_m15.generator(BR_EC_curve25519, &glen);
  uint8_t tapperPub[32];
  memcpy(tapperPub, g, sizeof(tapperPub));
  char tapperHex[65];
  bool ok = glen == 32 && x25519(tapperPub, scalar);
  wp::toHex(tapperHex, tapperPub, sizeof(tapperPub));

  char text[200];
  uint8_t mac[32];
  char macHex[65];
  size_t n = wp::setupRequestToSign(text, sizeof(text), tapperHex);
  hmacSha256(mac, secret, sizeof(secret), text, n);
  wp::toHex(macHex, mac, sizeof(mac));

  JsonDocument req;
  req["version"] = 1;
  req["tapper_pub"] = tapperHex;
  req["mac"] = macHex;
  String body;
  serializeJson(req, body);

  int status = 0;
  String payload;
  if (ok) {
    WiFiClient client;
    HTTPClient http;
    http.setTimeout(kClaimTimeoutMs);
    http.setReuse(false);
    IPAddress hub(at.ip[0], at.ip[1], at.ip[2], at.ip[3]);
    if (http.begin(client, hub.toString(), at.port, "/v1/setup")) {
      http.addHeader("Content-Type", "application/json");
      status = http.POST(body);
      if (status > 0 && http.getSize() <= static_cast<int>(kMaxReplyBytes)) payload = http.getString();
      http.end();
    }
  }

  const char* failure = nullptr;
  if (!ok) {
    failure = "The terminal could not make a key. Try again.";
  } else if (status <= 0) {
    failure = "The hub did not answer. Check the hub PC is on and try again.";
  } else if (status == 403 || status == 401) {
    failure = "The hub did not accept that setup code. Check it, or make a new one in the portal.";
  } else if (status == 404) {
    failure = "That hub cannot set up terminals yet. Update the hub, then try again.";
  } else if (status == 429) {
    failure = "Too many tries. Wait a minute, then try again.";
  } else if (status == 503) {
    failure = "The hub has not reached the cloud yet. Check its internet, then try again.";
  } else if (status != 200 || payload.length() > kMaxReplyBytes) {
    failure = "The hub gave an unexpected answer. Try again.";
  }

  JsonDocument reply;
  const char* deviceId = "";
  const char* hubHex = "";
  const char* boxHex = "";
  const char* replyMacHex = "";
  if (failure == nullptr) {
    if (deserializeJson(reply, payload) != DeserializationError::Ok) {
      failure = "The hub gave an unexpected answer. Try again.";
    } else {
      deviceId = reply["device_id"] | "";
      hubHex = reply["hub_pub"] | "";
      boxHex = reply["key_box"] | "";
      replyMacHex = reply["mac"] | "";
    }
  }

  uint8_t hubPub[32];
  uint8_t box[32];
  if (failure == nullptr) {
    char expectHex[65];
    n = wp::setupReplyToSign(text, sizeof(text), tapperHex, hubHex, deviceId, boxHex);
    if (n > 0) {
      hmacSha256(mac, secret, sizeof(secret), text, n);
      wp::toHex(expectHex, mac, sizeof(mac));
    }
    bool genuine = n > 0 && strlen(replyMacHex) == 64 &&
                   wp::constantTimeEqual(expectHex, replyMacHex, 64);
    if (!genuine || !wp::validDeviceId(deviceId) || !wp::fromHex(hubPub, sizeof(hubPub), hubHex) ||
        !wp::fromHex(box, sizeof(box), boxHex)) {
      failure = "The answer did not come from your hub. Try again.";
    } else if (!x25519(hubPub, scalar)) {
      failure = "The hub sent a bad key. Try again.";
    }
  }

  if (failure == nullptr) {
    // hubPub now holds the shared secret.
    uint8_t pad[32];
    n = wp::setupPadToSign(text, sizeof(text), tapperHex, hubHex);
    hmacSha256(pad, hubPub, sizeof(hubPub), text, n);
    for (uint8_t i = 0; i < 32; ++i) out.key[i] = box[i] ^ pad[i];
    wp::copyText(out.deviceId, sizeof(out.deviceId), deviceId);
    wipe(pad, sizeof(pad));
  }
  wipe(secret, sizeof(secret));
  wipe(scalar, sizeof(scalar));
  wipe(hubPub, sizeof(hubPub));
  return failure;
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
        // Same identity and key, new Wi-Fi or hub address: keep an address
        // only if the hub answers it signed with the key we already have.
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
        fail("No hub on this Wi-Fi knows this terminal. Use a setup code from the portal.");
        return;
      }
      setStep(Step::Claiming, "Getting the key");
      return;
    }
    case Step::Claiming: {
      wp::Settings settings;
      const char* failure = "No hub answered. Try again.";
      for (size_t i = 0; i < job.hubCount; ++i) {
        failure = claim(settings, job.hubs[i]);
        if (failure != nullptr) continue;
        memcpy(job.hubIp, job.hubs[i].ip, sizeof(job.hubIp));
        job.hubPort = job.hubs[i].port;
        break;
      }
      if (failure == nullptr) {
        finish(settings);
      } else {
        fail(failure);
      }
      wipe(&settings, sizeof(settings));
      return;
    }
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
    body += F("</b>. Leave the setup code empty to keep that and only change the Wi-Fi.</p>");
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
            "<input id=pass name=pass type=password maxlength=64 autocomplete=off>"
            "<label for=code>Setup code</label>"
            "<input id=code name=code inputmode=numeric autocomplete=off placeholder='1234 5678 9012 3456'>"
            "<small>From the portal: Terminals, then this terminal. Each code works once.</small>"
            "<button>Set up</button></form>");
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

}  // namespace

SetupMode::SetupMode(Hmi& hmi, Store& store, const wp::Settings* current)
    : hmi_(hmi), store_(store), current_(current) {}

void SetupMode::run() {
  ctx.hmi = &hmi_;
  ctx.store = &store_;
  ctx.current = current_;

  snprintf(ctx.apName, sizeof(ctx.apName), "Weplay-Setup-%04X",
           static_cast<unsigned>(ESP.getChipId() & 0xFFFF));

  WiFi.persistent(false);
  WiFi.mode(WIFI_AP_STA);
  // With the radio on, ESP.random() draws on RF noise. 10 characters from
  // 30 easy-to-read ones: 49 bits, beyond guessing in the minutes that
  // setup stays open. Ten, without the wide M and W, so "Pass " and the
  // password fit the display's line in full.
  static const char kAlphabet[] = "23456789ABCDEFGHJKLNPQRSTUVXYZ";
  for (size_t i = 0; i + 1 < sizeof(ctx.apPass); ++i) {
    ctx.apPass[i] = kAlphabet[ESP.random() % (sizeof(kAlphabet) - 1)];
  }
  ctx.apPass[sizeof(ctx.apPass) - 1] = '\0';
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
  LOGF("setup mode: %s", ctx.apName);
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

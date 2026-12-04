// Demo mode's settings page. The board runs its own open Wi-Fi network (PORTAL_SSID) and answers every
// web address with the page (so phones open it on joining), and keeps its Wi-Fi connection to the home
// network going as well when there is one, for the town search. Nothing listens outside demo mode.
//
//   GET  /                 the page
//   GET  /api/settings     everything but the Wi-Fi password (only whether one is saved)
//   POST /api/settings     change any of them (JSON); kept on the board
//   GET  /api/scan         nearby Wi-Fi networks (scanning takes a few seconds: ask again)
//   POST /api/wifi         {ssid, pass}: keep them and join
//   GET  /api/status       the Wi-Fi connection: none / connecting / connected / failed
//   GET  /api/places?q=    towns matching q (Open-Meteo's geocoding; needs the internet)
//   GET  /api/update       this version, and the latest release (checks GitHub when asked: ?check=1)
//   POST /api/update       install the latest release (then it restarts)
//   GET  /api/notes        what's new in the last 3 releases (fetched from GitHub by the board)
//   POST /api/restart      leave demo mode
#pragma once
#include <WebServer.h>
#include <DNSServer.h>
#include "zones.h"
#include "updater.h"

static const char *PORTAL_SSID = "weather32";
static const IPAddress PORTAL_IP(192, 168, 4, 1);

// in weather32.ino
void applySettings(bool forecastChanged);

namespace portal {

WebServer server(80);
DNSServer dns;
bool on = false;
volatile bool pageOpened = false;  // the settings page has been opened (on a phone): the screen shows the demo
volatile uint32_t restartAt = 0;  // Wi-Fi set from the page and joined: the board restarts then (loop())
bool joinFromPage = false;        // (demo mode's own join as it starts doesn't restart it)
volatile int joinState = 0;  // 0 none, 1 connecting, 2 connected, 3 failed
uint32_t joinSince = 0;
uint32_t restartApAt = 0;  // a new password for the settings network: restart it then (after the page's answer)

void startAp() {
  WiFi.softAP(PORTAL_SSID, apPass[0] ? apPass : nullptr);  // WPA2 with a password; open without
  USBSerial.printf("portal: Wi-Fi \"%s\" %s\n", PORTAL_SSID, apPass[0] ? "with a password" : "open");
}

#include "page.h"  // the page itself: web/page.html, built by tools/make_page.py

const char *ruleFor(const char *name) {  // the POSIX rule for an IANA zone name, or nullptr
  int lo = 0, hi = N_ZONES - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2, c = strcmp(name, ZONES[mid].name);
    if (!c) return ZONES[mid].rule;
    if (c < 0) hi = mid - 1;
    else lo = mid + 1;
  }
  return nullptr;
}

void sendJson(int code, JsonDocument &doc) {
  String out;
  serializeJson(doc, out);
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", out);
}

void handleSettingsGet() {
  JsonDocument d;
  d["ssid"] = cfg.ssid;
  d["passSaved"] = cfg.pass[0] != 0;  // never the password itself
  d["apPassSet"] = apPass[0] != 0;    // nor this one
  d["place"] = cfg.place;
  d["lat"] = cfg.lat;
  d["lon"] = cfg.lon;
  d["tzName"] = cfg.tzName;
  d["fahrenheit"] = cfg.fahrenheit;
  d["wind"] = cfg.wind;
  d["dayBright"] = cfg.dayBright;
  d["nightBright"] = cfg.nightBright;
  d["dimMode"] = cfg.dimMode;
  d["dimStart"] = cfg.dimStart;
  d["dimEnd"] = cfg.dimEnd;
  d["fadeMinutes"] = cfg.fadeMinutes;
  d["sleepMin"] = sleepMin;
  d["mono"] = cfg.mono;
  d["sound"] = cfg.sound;
  d["volume"] = cfg.volume;
  d["soundWhenDim"] = cfg.soundWhenDim;
  d["chime"] = cfg.chime;
  sendJson(200, d);
}

bool validCoord(const char *s, float lim) {
  char *end;
  float v = strtof(s, &end);
  return *s && !*end && !isnan(v) && fabsf(v) <= lim;
}

void handleSettingsPost() {
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain"))) {
    server.send(400, "text/plain", "not JSON");
    return;
  }
  Settings s = cfg;
  bool forecast = false;
  if (in["lat"].is<const char *>() || in["lon"].is<const char *>()) {
    const char *la = in["lat"] | cfg.lat, *lo = in["lon"] | cfg.lon;
    if (!validCoord(la, 90) || !validCoord(lo, 180)) {
      server.send(400, "text/plain", "latitude -90 to 90 and longitude -180 to 180, as decimal numbers");
      return;
    }
    forecast |= strcmp(la, s.lat) || strcmp(lo, s.lon);
    strlcpy(s.lat, la, sizeof s.lat);
    strlcpy(s.lon, lo, sizeof s.lon);
  }
  if (in["place"].is<const char *>()) strlcpy(s.place, in["place"], sizeof s.place);
  if (in["tzName"].is<const char *>()) {
    const char *rule = ruleFor(in["tzName"]);
    if (rule) {
      strlcpy(s.tzName, in["tzName"], sizeof s.tzName);
      strlcpy(s.tz, rule, sizeof s.tz);
    }
  }
  if (in["fahrenheit"].is<bool>()) forecast |= s.fahrenheit != (s.fahrenheit = in["fahrenheit"]);
  if (in["wind"].is<int>()) forecast |= s.wind != (s.wind = constrain((int)in["wind"], 0, 3));
  if (in["dayBright"].is<int>()) s.dayBright = constrain((int)in["dayBright"], 10, 255);
  if (in["nightBright"].is<int>()) s.nightBright = constrain((int)in["nightBright"], 1, 255);
  if (in["dimMode"].is<int>()) s.dimMode = constrain((int)in["dimMode"], 0, 2);
  if (in["dimStart"].is<int>()) s.dimStart = constrain((int)in["dimStart"], 0, 23);
  if (in["dimEnd"].is<int>()) s.dimEnd = constrain((int)in["dimEnd"], 0, 23);
  if (in["fadeMinutes"].is<int>()) s.fadeMinutes = constrain((int)in["fadeMinutes"], 0, 120);
  if (in["sleepMin"].is<int>() && validSleep(in["sleepMin"])) saveSleep(in["sleepMin"]);
  if (in["mono"].is<bool>()) s.mono = in["mono"];
  if (in["sound"].is<bool>()) s.sound = in["sound"];
  if (in["volume"].is<int>()) s.volume = constrain((int)in["volume"], 0, 2);
  if (in["soundWhenDim"].is<bool>()) s.soundWhenDim = in["soundWhenDim"];
  if (in["chime"].is<bool>()) s.chime = in["chime"];
  cfg = s;
  saveSoon(500);
  applySettings(forecast);
  server.send(200, "text/plain", "ok");
}

void handleScan() {
  int n = WiFi.scanComplete();
  JsonDocument d;
  if (n == WIFI_SCAN_FAILED) {
    WiFi.scanNetworks(true);  // in the background
    d["scanning"] = true;
  } else if (n == WIFI_SCAN_RUNNING) {
    d["scanning"] = true;
  } else {
    d["scanning"] = false;
    JsonArray a = d["networks"].to<JsonArray>();
    // strongest first, each name once
    for (int pass = 0; pass < n && a.size() < 20; pass++) {
      int best = -1;
      for (int i = 0; i < n; i++) {
        String s = WiFi.SSID(i);
        if (!s.length()) continue;
        bool seen = false;
        for (JsonObject o : a) seen |= s == (const char *)o["ssid"];
        if (!seen && (best < 0 || WiFi.RSSI(i) > WiFi.RSSI(best))) best = i;
      }
      if (best < 0) break;
      JsonObject o = a.add<JsonObject>();
      o["ssid"] = WiFi.SSID(best);
      o["rssi"] = WiFi.RSSI(best);
      o["open"] = WiFi.encryptionType(best) == WIFI_AUTH_OPEN;
    }
    WiFi.scanDelete();  // the next ask starts a new scan
  }
  sendJson(200, d);
}

void join() {
  WiFi.disconnect(false);
  if (!cfg.ssid[0]) {
    joinState = 0;
    return;
  }
  WiFi.begin(cfg.ssid, cfg.pass);
  joinState = 1;
  joinSince = millis();
}

void handleWifi() {
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain")) || !in["ssid"].is<const char *>()) {
    server.send(400, "text/plain", "need ssid");
    return;
  }
  strlcpy(cfg.ssid, in["ssid"], sizeof cfg.ssid);
  strlcpy(cfg.pass, in["pass"] | "", sizeof cfg.pass);
  saveSoon(500);
  server.send(200, "text/plain", "ok");
  join();
  joinFromPage = true;
}

// the settings network's own password: {"pass": "..."} sets it, {"pass": ""} makes it open again
void handleApPass() {
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain")) || !in["pass"].is<const char *>()) {
    server.send(400, "text/plain", "need pass");
    return;
  }
  const char *p = in["pass"];
  if (*p && !validApPass(p)) {
    server.send(400, "text/plain", "8 to 63 letters, digits or symbols, no spaces");
    return;
  }
  saveApPass(p);
  server.send(200, "text/plain", "ok");
  restartApAt = millis() + 1500 | 1;  // once the answer has reached the page
}

void handleStatus() {
  JsonDocument d;
  static const char *names[] = {"none", "connecting", "connected", "failed"};
  d["state"] = names[joinState];
  d["ssid"] = cfg.ssid;
  sendJson(200, d);
}

void handlePlaces() {
  if (WiFi.status() != WL_CONNECTED) {
    server.send(503, "text/plain", "no internet");
    return;
  }
  String q = server.arg("q");
  q.trim();
  if (!q.length() || q.length() > 60) {
    server.send(400, "text/plain", "q");
    return;
  }
  String enc;
  for (char c : q) {
    if (isalnum((uint8_t)c) || c == '-' || c == '.') enc += c;
    else {
      char b[4];
      snprintf(b, sizeof b, "%%%02X", (uint8_t)c);
      enc += b;
    }
  }
  NetworkClientSecure client;
  client.setInsecure();  // a public place-name lookup; nothing private is sent
  client.setHandshakeTimeout(10);
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(10000);
  if (!http.begin(client, "https://geocoding-api.open-meteo.com/v1/search?count=8&language=en&format=json&name=" + enc)) {
    server.send(502, "text/plain", "lookup failed");
    return;
  }
  int code = http.GET();
  if (code != 200) {
    http.end();
    server.send(502, "text/plain", "lookup failed");
    return;
  }
  JsonDocument src;
  DeserializationError err = deserializeJson(src, http.getString());
  http.end();
  JsonDocument out;
  JsonArray a = out.to<JsonArray>();
  if (!err)
    for (JsonObject r : src["results"].as<JsonArray>()) {
      const char *tz = r["timezone"] | "";
      if (!ruleFor(tz)) continue;  // a zone the board doesn't know
      JsonObject o = a.add<JsonObject>();
      String name = r["name"] | "";
      for (const char *k : {"admin1", "country"})
        if (r[k].is<const char *>() && strlen(r[k]) && name.indexOf((const char *)r[k]) < 0) name += String(", ") + (const char *)r[k];
      o["name"] = name;
      char la[16], lo[16];
      snprintf(la, sizeof la, "%.4f", (float)(r["latitude"] | 0.0));
      snprintf(lo, sizeof lo, "%.4f", (float)(r["longitude"] | 0.0));
      o["lat"] = la;
      o["lon"] = lo;
      o["timezone"] = tz;
    }
  sendJson(200, out);
}

// the last 3 releases' notes: {"state":"ready","releases":[...]}, or fetching (ask again) or failed
void handleNotes() {
  using namespace updater;
  if (notesState == 0 || (notesState == 3 && server.hasArg("again"))) {
    notesState = 1;
    wantNotes = true;
  }
  String out = notesState == 2 ? "{\"state\":\"ready\",\"releases\":" + notesJson + "}"
                               : String("{\"state\":\"") + (notesState == 3 ? "failed" : "fetching") + "\"}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", out);
}

void handleUpdateGet() {
  using namespace updater;
  static const char *names[] = {"idle", "checking", "up_to_date", "available", "no_release", "offline",
                                "check_failed", "installing", "install_failed", "done"};
  if (server.hasArg("check") && state != CHECKING && state != INSTALLING && state != DONE) {
    state = CHECKING;
    wantCheck = true;
  }
  JsonDocument d;
  d["version"] = FW_VERSION;
  d["state"] = names[state];
  d["latest"] = latest;
  d["progress"] = progress;
  d["error"] = error;
  sendJson(200, d);
}

void handleUpdatePost() {
  if (updater::state != updater::AVAILABLE) {
    server.send(409, "text/plain", "no update to install");
    return;
  }
  updater::state = updater::INSTALLING;
  updater::progress = 0;
  updater::wantInstall = true;
  server.send(200, "text/plain", "ok");
}

// the conditions demo mode shows (DEMO[] in weather32.ino): all in turn, or just one
void handleDemoGet() {
  static const char *TOD[3] = {"night", "day", "dusk"};
  JsonDocument d;
  d["pick"] = demoPick;
  JsonArray a = d["list"].to<JsonArray>();
  for (int i = 0; i < N_DEMO; i++)
    a.add(DEMO[i][0] == CODE_BLANK ? String("None (the screen before the forecast loads)")
                                   : String(describe(DEMO[i][0])) + ", " + TOD[DEMO[i][1]]);
  sendJson(200, d);
}

void handleDemoPost() {
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain")) || !in["pick"].is<int>()) {
    server.send(400, "text/plain", "bad request");
    return;
  }
  int p = in["pick"];
  demoPick = p >= 0 && p < N_DEMO ? p : -1;
  server.send(200, "text/plain", "ok");
}

// the sounds, to listen to on the board's speaker
void handleSoundsGet() {
  JsonDocument d;
  d["playing"] = audio::sampling() ? audio::samplePlaying : -1;
  JsonArray a = d["list"].to<JsonArray>();
  for (int i = 0; i < audio::N_SAMPLES; i++) {
    String name;
    float secs;
    audio::sampleInfo(i, name, secs);
    JsonObject o = a.add<JsonObject>();
    o["name"] = name;
    o["secs"] = roundf(secs * 10) / 10;
    o["group"] = i <= N_RAIN ? "Rain and wind" : i <= N_RAIN + N_THUNDER ? "Thunder" : "Tones";
  }
  sendJson(200, d);
}

void handleSoundsPost() {  // {"play": n} or {"stop": true}
  JsonDocument in;
  if (deserializeJson(in, server.arg("plain"))) {
    server.send(400, "text/plain", "bad request");
    return;
  }
  if (!audio::ok) {
    server.send(503, "text/plain", "no sound on this board");
    return;
  }
  if (in["play"].is<int>()) audio::playSample(in["play"]);
  else audio::stopSample();
  server.send(200, "text/plain", "ok");
}

void handleOther() {  // any other address (phones checking for a captive portal): the page
  server.sendHeader("Location", String("http://") + PORTAL_IP.toString() + "/", true);
  server.send(302, "text/plain", "");
}

void begin() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(PORTAL_IP, PORTAL_IP, IPAddress(255, 255, 255, 0));
  startAp();
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", PORTAL_IP);
  server.on("/", HTTP_GET, [] {
    pageOpened = true;  // the settings screen gives way to the demo, for good (until demo mode ends)
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "text/html", (const char *)PAGE_GZ, sizeof PAGE_GZ);
  });
  server.on("/api/settings", HTTP_GET, handleSettingsGet);
  server.on("/api/settings", HTTP_POST, handleSettingsPost);
  server.on("/api/scan", HTTP_GET, handleScan);
  server.on("/api/wifi", HTTP_POST, handleWifi);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/appass", HTTP_POST, handleApPass);
  server.on("/api/places", HTTP_GET, handlePlaces);
  server.on("/api/update", HTTP_GET, handleUpdateGet);
  server.on("/api/notes", HTTP_GET, handleNotes);
  server.on("/api/update", HTTP_POST, handleUpdatePost);
  server.on("/api/demo", HTTP_GET, handleDemoGet);
  server.on("/api/demo", HTTP_POST, handleDemoPost);
  server.on("/api/sounds", HTTP_GET, handleSoundsGet);
  server.on("/api/sounds", HTTP_POST, handleSoundsPost);
  server.on("/api/restart", HTTP_POST, [] {
    server.send(200, "text/plain", "ok");
    delay(300);
    ESP.restart();
  });
  server.onNotFound(handleOther);
  server.begin();
  on = true;
  USBSerial.printf("portal: Wi-Fi \"%s\", http://%s/\n", PORTAL_SSID, PORTAL_IP.toString().c_str());
}

// called often from the network task while in demo mode
void poll() {
  if (!on) return;
  dns.processNextRequest();
  server.handleClient();
  if (restartApAt && (long)(millis() - restartApAt) >= 0) {
    restartApAt = 0;
    startAp();  // phones on it drop off, and join again with the new password
  }
  // joining the home network: give up after 20 s (and stop retrying, which would make the board's own
  // network hop channels and drop phones)
  if (joinState == 1) {
    wl_status_t st = WiFi.status();
    if (st == WL_CONNECTED) {
      joinState = 2;
      if (joinFromPage) {  // joined: restart out of demo mode once the page has said so
        restartAt = millis() + 4000 | 1;
        USBSerial.println("portal: joined, restarting in 4 s");
      }
    }
    else if (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL || millis() - joinSince > 20000) {
      joinState = 3;
      WiFi.disconnect(false);
    }
  } else if (joinState == 2 && WiFi.status() != WL_CONNECTED) {
    joinState = 3;
  }
}

}  // namespace portal

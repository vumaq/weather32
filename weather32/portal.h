// Demo mode's settings page. The board runs its own Wi-Fi network ("weather32") and answers every
// web address with the page (so phones open it on joining), and keeps its Wi-Fi connection to the home
// network going as well when there is one, for the town search. Nothing listens outside demo mode.
//
//   GET  /                 the page
//   GET  /api/settings     everything but the Wi-Fi password (only whether one is saved)
//   POST /api/settings     change any of them (JSON); kept on the board
//   GET  /api/scan, POST /api/wifi, GET /api/status, POST /api/appass: Wi-Fi and the settings network's password,
//                          and GET /api/places?q=: the town search (uiFramework32's ui32_setup.h and ui32_places.h)
//   GET  /api/update       this version, and the latest release (checks GitHub when asked: ?check=1)
//   POST /api/update       install the latest release (then it restarts)
//   GET  /api/notes        what's new in the last 3 releases (fetched from GitHub by the board)
//   POST /api/restart      leave demo mode
#pragma once
#include <WebServer.h>
#include <DNSServer.h>
#include "updater.h"
#include <ui32_setup.h>
#include <ui32_places.h>


// in weather32.ino
void applySettings(bool forecastChanged);

namespace portal {

static const char *SSID = "weather32";  // the settings network
WebServer server(80);
ui32::Setup net;  // the settings network, and joining the home Wi-Fi (uiFramework32)
bool on = false;

#include "page.h"  // the page itself: web/page.html, built by tools/make_page.py


void sendJson(int code, JsonDocument &doc) { ui32::sendJson(server, code, doc); }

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
  d["plugSleepMin"] = ui32::pluggedSleep(sleepMin);
  d["hour24"] = hour24;
  d["mono"] = cfg.mono;
  d["sound"] = cfg.sound;
  d["volume"] = cfg.volume;
  d["soundWhenDim"] = cfg.soundWhenDim;
  d["chime"] = cfg.chime;
  sendJson(200, d);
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
    if (!ui32::validCoord(la, 90) || !ui32::validCoord(lo, 180)) {
      server.send(400, "text/plain", "latitude -90 to 90 and longitude -180 to 180, as decimal numbers");
      return;
    }
    forecast |= strcmp(la, s.lat) || strcmp(lo, s.lon);
    strlcpy(s.lat, la, sizeof s.lat);
    strlcpy(s.lon, lo, sizeof s.lon);
  }
  if (in["place"].is<const char *>()) strlcpy(s.place, in["place"], sizeof s.place);
  if (in["tzName"].is<const char *>()) {
    const char *rule = ui32::tzRule(in["tzName"]);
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
  if (in["plugSleepMin"].is<int>()) ui32::savePluggedSleep(in["plugSleepMin"]);
  if (in["hour24"].is<bool>()) saveHour24(in["hour24"]);
  if (in["mono"].is<bool>()) s.mono = in["mono"];
  if (in["sound"].is<bool>()) s.sound = in["sound"];
  if (in["volume"].is<int>()) s.volume = constrain((int)in["volume"], 0, 2);
  if (in["soundWhenDim"].is<bool>()) s.soundWhenDim = in["soundWhenDim"];
  if (in["chime"].is<bool>()) s.chime = in["chime"];
  brightPreview.changed(cfg.dayBright, s.dayBright, cfg.nightBright, s.nightBright);  // (shown on the screen)
  cfg = s;
  saveSoon(500);
  applySettings(forecast);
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


void begin() {
  net.ssid = SSID;
  net.home(cfg.ssid, sizeof cfg.ssid, cfg.pass, sizeof cfg.pass, [] { saveSoon(200); });
  net.startAp();
  server.on("/", HTTP_GET, [] {
    net.pageServed();  // the settings screen gives way to the demo, for good (until demo mode ends)
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "text/html", (const char *)PAGE_GZ, sizeof PAGE_GZ);
  });
  server.on("/api/settings", HTTP_GET, handleSettingsGet);
  server.on("/api/settings", HTTP_POST, handleSettingsPost);
  net.routes(server);         // Wi-Fi, the settings network's password, other addresses
  ui32::placesRoute(server);  // the town search
  updater::routes(server);  // /api/update and /api/notes
  server.on("/api/demo", HTTP_GET, handleDemoGet);
  server.on("/api/demo", HTTP_POST, handleDemoPost);
  server.on("/api/sounds", HTTP_GET, handleSoundsGet);
  server.on("/api/sounds", HTTP_POST, handleSoundsPost);
  server.on("/api/restart", HTTP_POST, [] {
    server.send(200, "text/plain", "ok");
    delay(300);
    ESP.restart();
  });
  server.begin();
  on = true;
}

// called often from the network task while in demo mode
void poll() {
  if (!on) return;
  server.handleClient();
  net.poll();  // (and once a network set on the page has joined, a restart on it: out of demo mode)
}

}  // namespace portal

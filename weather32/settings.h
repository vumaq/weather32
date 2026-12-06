// Settings, kept on the board (NVS flash) and changed from the settings page in demo mode (portal.h).
// The Wi-Fi password is kept but never sent back out: to change it, enter it again.
#pragma once
#include <Preferences.h>

struct Settings {
  uint16_t version;
  // Wi-Fi
  char ssid[33];
  char pass[65];
  // where the forecast is for, and its local time (POSIX TZ rules, from uiFramework32's ui32_zones.h)
  char place[64];
  char lat[16], lon[16];
  char tzName[48];
  char tz[64];
  // units
  bool fahrenheit;
  uint8_t wind;  // 0 km/h, 1 mph, 2 m/s, 3 knots
  // brightness: full by day; at night it fades down to nightBright over fadeMinutes (and goes black and
  // white once fully dim, if mono), then back up so it's fully bright when the night ends
  uint8_t dayBright, nightBright;
  uint8_t dimMode;  // 0 never dims, 1 between the hours, 2 sunset to sunrise
  uint8_t dimStart, dimEnd, fadeMinutes;
  bool mono;
  // sound
  bool sound;         // on (a hold on the screen turns it off and on)
  uint8_t volume;     // 0-2: which of VOLUME_LEVELS (a tap steps through them)
  bool soundWhenDim;  // keep playing while dimmed for the night
  bool chime;         // two soft bell notes on the hour
};

static const uint16_t SETTINGS_VERSION = 1;
static const int VOLUME_LEVELS[3] = {35, 52, 70};  // codec volume (0-100) for each step

// a new board: Christchurch, NZ; metric; dim 11pm-5am
Settings defaults() {
  Settings s;
  memset(&s, 0, sizeof s);
  s.version = SETTINGS_VERSION;
  strlcpy(s.place, "Christchurch, Canterbury, New Zealand", sizeof s.place);
  strlcpy(s.lat, "-43.5321", sizeof s.lat);
  strlcpy(s.lon, "172.6362", sizeof s.lon);
  strlcpy(s.tzName, "Pacific/Auckland", sizeof s.tzName);
  strlcpy(s.tz, "NZST-12NZDT,M9.5.0,M4.1.0/3", sizeof s.tz);
  s.fahrenheit = false;
  s.wind = 0;
  s.dayBright = 255;
  s.nightBright = 18;
  s.dimMode = 1;
  s.dimStart = 23;
  s.dimEnd = 5;
  s.fadeMinutes = 30;
  s.mono = true;
  s.sound = true;
  s.volume = 1;
  s.soundWhenDim = false;
  s.chime = false;
  return s;
}

Settings cfg;
Preferences store;

// the settings network's password (demo mode): uiFramework32's, made up by the board (which the screen shows) or
// typed on the page (never shown). Kept on its own, not in Settings
#include <ui32_appass.h>
using ui32::apPass;
using ui32::apPassMade;
using ui32::newApPass;

// goes dark after this many minutes untouched (uiFramework32's choices; 0: never); a touch then only wakes it. And
// the 24-hour clock. Each kept on its own, not in Settings, so boards from before keep their settings
#include <ui32_screen.h>
using ui32::validSleep;
uint8_t sleepMin = 0;
bool hour24 = false;
void saveHour24(bool on) {
  if (on == hour24) return;
  hour24 = on;
  store.putBool("hour24", on);
}
void saveSleep(uint8_t m) {
  if (m == sleepMin) return;
  sleepMin = m;
  store.putUChar("sleepmin", m);
}

void loadSettings() {
  store.begin("weather32");
  cfg = defaults();
  Settings s;
  if (store.getBytesLength("cfg") == sizeof s && store.getBytes("cfg", &s, sizeof s) == sizeof s &&
      s.version == SETTINGS_VERSION)
    cfg = s;
  // make sure every string ends
  cfg.ssid[sizeof cfg.ssid - 1] = cfg.pass[sizeof cfg.pass - 1] = 0;
  cfg.place[sizeof cfg.place - 1] = cfg.lat[sizeof cfg.lat - 1] = cfg.lon[sizeof cfg.lon - 1] = 0;
  cfg.tzName[sizeof cfg.tzName - 1] = cfg.tz[sizeof cfg.tz - 1] = 0;
  cfg.volume = min<uint8_t>(cfg.volume, 2);
  ui32::loadApPass(store);  // a new board: a password of its own (demo mode shows it)
  sleepMin = store.getUChar("sleepmin", 0);
  if (!validSleep(sleepMin)) sleepMin = 0;
  hour24 = store.getBool("hour24", false);
}

// writing to flash stalls the screen for a moment, so changes are kept a few seconds after the last one
uint32_t saveAt = 0;
void saveSoon(uint32_t ms = 3000) { saveAt = millis() + ms | 1; }
void saveIfDue() {
  if (!saveAt || (long)(millis() - saveAt) < 0) return;
  saveAt = 0;
  Settings s;
  if (store.getBytes("cfg", &s, sizeof s) == sizeof s && !memcmp(&s, &cfg, sizeof s)) return;  // unchanged
  store.putBytes("cfg", &cfg, sizeof cfg);
}

// units
float windPerKmh() { return cfg.wind == 1 ? 0.6214f : cfg.wind == 2 ? 0.2778f : cfg.wind == 3 ? 0.54f : 1; }
const char *windLabel() { return cfg.wind == 1 ? "mph" : cfg.wind == 2 ? "m/s" : cfg.wind == 3 ? "kn" : "km/h"; }
const char *windApi() { return cfg.wind == 1 ? "mph" : cfg.wind == 2 ? "ms" : cfg.wind == 3 ? "kn" : "kmh"; }

// Settings, kept on the board (NVS flash) and changed from the settings page in demo mode (portal.h).
// The Wi-Fi password is kept but never sent back out: to change it, enter it again.
#pragma once
#include <Preferences.h>

struct Settings {
  uint16_t version;
  // Wi-Fi
  char ssid[33];
  char pass[65];
  // where the forecast is for, and its local time (POSIX TZ rules, from zones.h)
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

// the settings network's password (demo mode): empty for an open network, else 8-63 characters (WPA2). Never shown Kept on its
// own, not in Settings, so boards from before keep their settings
char apPass[64] = "";
bool validApPass(const char *p) {
  size_t n = strlen(p);
  if (n < 8 || n > 63) return false;
  for (; *p; p++)
    if (*p < 0x21 || *p > 0x7E) return false;  // letters, digits and symbols: easy to type on a phone
  return true;
}
bool apPassMade = false;  // the board made the password up (newApPass): the screen shows it. One typed on the page it doesn't
void saveApPass(const char *p, bool made = false) {
  strlcpy(apPass, p, sizeof apPass);
  apPassMade = made;
  store.putString("appass", apPass);
  store.putBool("apmade", made);
}
// a new password for it: 8 random lowercase letters and digits, leaving out the ones that are easily mixed up
// (0 o, 1 l i), for typing on a phone from what the screen shows. A new board makes up its own
static const char AP_PASS_CHARS[] = "abcdefghjkmnpqrstuvwxyz23456789";
void newApPass() {
  char p[9];
  for (int i = 0; i < 8; i++) p[i] = AP_PASS_CHARS[esp_random() % (sizeof AP_PASS_CHARS - 1)];
  p[8] = 0;
  saveApPass(p, true);
}

// goes dark after this many minutes untouched (0: never); a touch then only wakes it. Kept on its own, not in
// Settings, so boards from before keep their settings
uint8_t sleepMin = 0;
static const uint8_t SLEEP_CHOICES[] = {1, 5, 10, 30, 0};
bool validSleep(int m) {
  for (uint8_t c : SLEEP_CHOICES)
    if (m == c) return true;
  return false;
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
  if (!store.isKey("appass")) newApPass();  // a new board: a password of its own (demo mode shows it)
  store.getString("appass", apPass, sizeof apPass);
  if (apPass[0] && !validApPass(apPass)) apPass[0] = 0;
  if (store.isKey("apmade")) apPassMade = store.getBool("apmade", false);
  else {  // (from before this was kept) one of its own is 8 of AP_PASS_CHARS
    apPassMade = strlen(apPass) == 8;
    for (const char *c = apPass; *c; c++) apPassMade &= strchr(AP_PASS_CHARS, *c) != nullptr;
  }
  sleepMin = store.getUChar("sleepmin", 0);
  if (!validSleep(sleepMin)) sleepMin = 0;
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

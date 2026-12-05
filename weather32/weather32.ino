// weather32: local weather at a glance on the Waveshare ESP32-S3-Touch-AMOLED-1.8
// (original SH8601 or V2 CO5300 panel, detected at start-up). Landscape.
//
// Shows the conditions and temperature now, the overnight low (10pm-7am) and the next day's high,
// from Open-Meteo (no API key), refreshed every 15 minutes, over a sky that matches the weather
// with layered full-screen effects (rain with splashes and drops on the glass, snow, fog, drifting
// clouds, stars, lightning). Icons: Meteocons. Text: Inter, anti-aliased.
// The time comes from the internet (NTP) and is kept in the onboard PCF85063 RTC.
//
// Overnight (10pm-7am) the screen dims and turns black and white. Hold a finger on it for about a
// second to wake it to full colour for 2 minutes.
//
// USB serial commands:
//   T<unix seconds>  set the time (see set-time.py)
//   ?                print status
//   W<code>          preview a WMO weather code, e.g. W63 rain, W75 snow, W95 storm, W45 fog, W0 clear
//   W                back to the real weather
//   N / D / E / A    preview night / day / evening (dusk) / automatic
//   M                toggle the overnight dim black-and-white mode, to preview it
//   S                send a screenshot (see tools/screenshot.py)
//   H<ms>            touch the screen for that long: a tap (H100), or the 3 s hold that opens the settings (H3500)
#include "esp_app_desc.h"
#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <ArduinoJson.h>
#include <time.h>
#include <sys/time.h>
#include "esp_sntp.h"
#include "esp_heap_caps.h"
#include "driver/spi_master.h"
#include "HWCDC.h"
#include "Arduino_GFX_Library.h"
#include "SensorPCF85063.hpp"
#include "pin_config.h"
#include "audio.h"
#include "types.h"
#include "settings.h"  // kept on the board; changed from the settings page in demo mode
#include "icons.h"
#include <ui32_hold.h>  // uiFramework32: the 3 s hold that opens the settings
#include "fonts.h"

// ---- settings -------------------------------------------------------------
static const int NIGHT_START = 22, NIGHT_END = 7;  // overnight low window, local hours
static const uint32_t WEATHER_EVERY_MS = 15UL * 60 * 1000;
static const uint32_t WAKE_MS = 2UL * 60 * 1000;  // long press wakes it this long
static const uint32_t HOLD_MS = 900;              // how long counts as a long press
#ifndef QSPI_HZ
#define QSPI_HZ 40000000                          // display link speed
#endif

static const uint8_t TOUCH_FT3168 = 0x38;  // original board
static const uint8_t TOUCH_CST820 = 0x15;  // V2 board

// landscape screen
static const int W = LCD_HEIGHT, H = LCD_WIDTH;  // 448 x 368
static const int NW = LCD_WIDTH;                 // native row length (portrait panel)
static const int PAD = 36;
static const uint16_t C_WHITE = 0xFFFF;

HWCDC USBSerial;
SensorPCF85063 rtc;
// shared: the library only sets the panel up; frames go through our own pipelined sender below
Arduino_DataBus *bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3, true);
Arduino_OLED *display = nullptr;  // SH8601 / CO5300

// ---- colour helpers ---------------------------------------------------------------
static inline uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }

// mix src over dst, a = 0..255
static inline uint16_t mix(uint16_t dst, uint16_t src, uint32_t a) {
  uint32_t a5 = (a + 4) >> 3;  // 0..32
  uint32_t fg = src, bg = dst;
  fg = (fg | fg << 16) & 0x07E0F81F;
  bg = (bg | bg << 16) & 0x07E0F81F;
  bg += (((fg - bg) * a5) >> 5);
  bg &= 0x07E0F81F;
  return (uint16_t)(bg | bg >> 16);
}

// ---- frame buffers (double buffered) ----------------------------------------------
// Core 1 draws the next frame while core 0 sends the finished one to the panel.
// We draw straight into the buffers in landscape coordinates; the panel is portrait, so
// landscape (x, y) lives at native row (W-1-x), column y  (same mapping as GFX rotation 3).
uint16_t *fbA = nullptr;    // the two frame buffers
uint16_t *fb = nullptr;     // being drawn
uint16_t *fbOut = nullptr;  // being sent / last sent
uint16_t *sky = nullptr;    // background for the current weather, rebuilt when it changes
uint16_t *skyTo = nullptr;  // a new sky is built here, then dissolved into sky
const uint32_t SKY_FADE_MS = 1500;
uint16_t *fgC = nullptr;    // foreground (icon, text) colour, rebuilt when what it shows changes
uint8_t *fgA = nullptr;     // foreground alpha
uint16_t *base = nullptr;   // sky with the foreground on top: what each frame starts from
bool fgMode = false;        // drawing into the foreground layer instead of fb
bool underMode = false;     // effects go behind the foreground

// Only the parts of a frame that effects drew on are restored from `base` for the next frame.
// Tiles are 16x16 landscape pixels; each of the two buffers keeps its own map.
static const int TS = 16, TILES_X = (LCD_HEIGHT + TS - 1) / TS, TILES_Y = (LCD_WIDTH + TS - 1) / TS;
uint8_t dirtyMap[2][TILES_X * TILES_Y];
bool fullDirty[2] = {true, true};
uint8_t *dirty = dirtyMap[0];  // map for fb
SemaphoreHandle_t bufferFree, frameReady;
uint16_t *volatile frameToSend = nullptr;
volatile bool monoFrame = false;
volatile int wantBrightness = 255;
volatile uint32_t framesSent = 0, flushUsTotal = 0;

static inline size_t idx(int x, int y) { return (size_t)(W - 1 - x) * NW + y; }
static inline uint16_t *px(uint16_t *buf, int x, int y) { return buf + idx(x, y); }
static inline void blend(int x, int y, uint16_t c, uint32_t a) {
  if (fgMode) {  // "over" compositing onto the transparent foreground layer
    if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H || !a) return;
    size_t i = idx(x, y);
    uint32_t A = fgA[i], out = a + A * (255 - a) / 255;
    fgC[i] = A ? mix(fgC[i], c, a * 255 / out) : c;
    fgA[i] = out;
    return;
  }
  if ((unsigned)x < (unsigned)W && (unsigned)y < (unsigned)H && a) {
    size_t i = idx(x, y);
    dirty[(y / TS) * TILES_X + x / TS] = 1;
    if (underMode && (a = a * (255 - fgA[i]) >> 8) == 0) return;
    uint16_t *p = fb + i;
    *p = a >= 255 ? c : mix(*p, c, a);
  }
}

// mark a column span as drawn on
static inline void markSpan(int x, int ya, int yb) {
  for (int t = ya / TS; t <= yb / TS; t++) dirty[t * TILES_X + x / TS] = 1;
}
// blend into a pointer we already have, honouring underMode
static inline void blendAt(uint16_t *p, uint16_t c, uint32_t a) {
  if (underMode) a = a * (255 - fgA[p - fb]) >> 8;
  if (a) *p = mix(*p, c, a);
}

static inline uint16_t toGrey(uint16_t c) {
  uint32_t r = (c >> 11) << 3, g = ((c >> 5) & 0x3F) << 2, b = (c & 0x1F) << 3;
  uint32_t y = (r * 77 + g * 150 + b * 29) >> 8;
  return ((y >> 3) << 11) | ((y >> 2) << 5) | (y >> 3);
}

// ---- sending frames to the panel ---------------------------------------------------------
// The library sends one chunk, waits for it, then byte-swaps the next. This sender byte-swaps
// (and greys, overnight) the next chunk into one DMA buffer while the other is going out.
static const int CHUNK = 8192;  // pixels per transfer
spi_device_handle_t panelSpi;
uint16_t *txBuf[2];
int panelColOffset = 0;  // 16 on the V2 (CO5300) panel

bool panelBegin() {
  spi_device_interface_config_t cfg = {};
  cfg.command_bits = 8;
  cfg.address_bits = 24;
  cfg.mode = 0;
  cfg.clock_source = SPI_CLK_SRC_DEFAULT;
  cfg.clock_speed_hz = QSPI_HZ;
  cfg.spics_io_num = -1;  // chip select by hand: it stays low for the whole frame
  cfg.flags = SPI_DEVICE_HALFDUPLEX;
  cfg.queue_size = 2;
  if (spi_bus_add_device(SPI2_HOST, &cfg, &panelSpi) != ESP_OK) return false;
  for (int i = 0; i < 2; i++) {
    txBuf[i] = (uint16_t *)heap_caps_aligned_alloc(16, CHUNK * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!txBuf[i]) return false;
  }
  return true;
}

static void panelCmd(uint8_t reg, const uint8_t *data, int n) {  // n <= 4
  spi_transaction_t t = {};
  t.flags = (n ? SPI_TRANS_USE_TXDATA : 0) | SPI_TRANS_MULTILINE_CMD | SPI_TRANS_MULTILINE_ADDR;
  t.cmd = 0x02;
  t.addr = (uint32_t)reg << 8;
  if (n) memcpy(t.tx_data, data, n);
  t.length = n * 8;
  digitalWrite(LCD_CS, LOW);
  spi_device_polling_transmit(panelSpi, &t);
  digitalWrite(LCD_CS, HIGH);
}

static void panelWindow() {
  uint16_t x0 = panelColOffset, x1 = panelColOffset + LCD_WIDTH - 1, y1 = LCD_HEIGHT - 1;
  uint8_t ca[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1};
  uint8_t ra[4] = {0, 0, (uint8_t)(y1 >> 8), (uint8_t)y1};
  panelCmd(0x2A, ca, 4);  // column range
  panelCmd(0x2B, ra, 4);  // row range
  panelCmd(0x2C, nullptr, 0);  // memory write
}

void sendFrame(const uint16_t *buf, bool mono) {
  spi_device_acquire_bus(panelSpi, portMAX_DELAY);
  panelWindow();
  static spi_transaction_ext_t tr[2];
  const size_t total = (size_t)W * H;
  size_t done = 0;
  int k = 0, inflight = 0;
  digitalWrite(LCD_CS, LOW);
  while (done < total) {
    int b = k & 1;
    if (inflight == 2) {  // wait for the transfer that used this buffer
      spi_transaction_t *r;
      spi_device_get_trans_result(panelSpi, &r, portMAX_DELAY);
      inflight--;
    }
    size_t n = min((size_t)CHUNK, total - done);
    uint16_t *dst = txBuf[b];
    const uint16_t *src = buf + done;
    if (mono)
      for (size_t i = 0; i < n; i++) dst[i] = __builtin_bswap16(toGrey(src[i]));
    else
      for (size_t i = 0; i < n; i++) dst[i] = __builtin_bswap16(src[i]);
    spi_transaction_ext_t &t = tr[b];
    memset(&t, 0, sizeof t);
    if (k == 0) {
      t.base.flags = SPI_TRANS_MODE_QIO;
      t.base.cmd = 0x32;
      t.base.addr = 0x003C00;
    } else {  // carry on: no command or address, just pixels
      t.base.flags = SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR | SPI_TRANS_VARIABLE_DUMMY;
    }
    t.base.tx_buffer = dst;
    t.base.length = n * 16;
    spi_device_queue_trans(panelSpi, &t.base, portMAX_DELAY);
    inflight++;
    done += n;
    k++;
  }
  while (inflight--) {
    spi_transaction_t *r;
    spi_device_get_trans_result(panelSpi, &r, portMAX_DELAY);
  }
  digitalWrite(LCD_CS, HIGH);
  spi_device_release_bus(panelSpi);
}

void panelBrightness(uint8_t v) {
  spi_device_acquire_bus(panelSpi, portMAX_DELAY);
  panelCmd(0x51, &v, 1);
  spi_device_release_bus(panelSpi);
}

void flushTask(void *) {
  int lastBrightness = -1;
  for (;;) {
    xSemaphoreTake(frameReady, portMAX_DELAY);
    uint32_t t0 = micros();
    sendFrame(frameToSend, monoFrame);
    if (wantBrightness != lastBrightness) {
      lastBrightness = wantBrightness;
      panelBrightness(lastBrightness);
    }
    flushUsTotal += micros() - t0;
    framesSent++;
    xSemaphoreGive(bufferFree);
    vTaskDelay(1);  // let core 0's idle task (and the watchdog) breathe
  }
}

void present() {
  xSemaphoreTake(bufferFree, portMAX_DELAY);  // previous frame has gone out
  uint16_t *done = fb;
  fb = fbOut;
  fbOut = done;
  frameToSend = done;
  xSemaphoreGive(frameReady);
}

// ---- RTC <-> system time --------------------------------------------------
static int64_t daysFromCivil(int y, unsigned m, unsigned d) {  // H. Hinnant
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097LL + (int64_t)doe - 719468;
}

time_t rtcEpoch() {
  RTC_DateTime t = rtc.getDateTime();
  if (t.getYear() < 2025) return 0;  // never set
  return (time_t)(daysFromCivil(t.getYear(), t.getMonth(), t.getDay()) * 86400LL + t.getHour() * 3600 +
                  t.getMinute() * 60 + t.getSecond());
}

void writeRtc(time_t e) {
  struct tm u;
  gmtime_r(&e, &u);
  rtc.setDateTime(u.tm_year + 1900, u.tm_mon + 1, u.tm_mday, u.tm_hour, u.tm_min, u.tm_sec);
}

void setSystemTime(time_t e) {
  struct timeval tv = {e, 0};
  settimeofday(&tv, nullptr);
}

bool timeValid() { return time(nullptr) > 1735689600; }  // after 2025-01-01

volatile bool ntpSynced = false;
time_t lastNtp = 0;
void onNtpSync(struct timeval *) { ntpSynced = true; }

// ---- weather (fetched on core 1, alongside drawing) ------------------------------------------------------
Weather weather;
SemaphoreHandle_t weatherLock;
volatile bool wifiUp = false;
volatile int wifiRssi = 0;
int previewCode = -2;  // -2 = off
const int CODE_BLANK = -3;  // previewCode: the screen before the first forecast (the sky and the top bar only)
int previewDay = -1;   // -1 = auto, 0 night, 1 day, 2 dusk
// demo mode: a 3 s hold on the screen, any time; cycles through the weather and times of day, with the settings
// page on its own Wi-Fi network. A tap ends it
bool demoMode = false;
volatile int demoPick = -1;  // -1 cycles through them all; otherwise the one DEMO[] step to show (settings page)
const uint32_t DEMO_STEP_MS = 8000;
ui32::Hold demoHold;  // held 3 s, any time: demo mode and its settings page (uiFramework32: the screen fades as it's held)
const int8_t DEMO[][2] = {  // weather code, time of day (0 night, 1 day, 2 dusk)
    {0, 1},  {0, 2},  {0, 0},  {2, 1},  {2, 0},  {3, 1},  {45, 1}, {45, 0},
    {53, 1}, {63, 1}, {65, 0}, {73, 1}, {75, 0}, {95, 1}, {95, 0}, {1, 1},
};
const int N_DEMO = sizeof DEMO / sizeof DEMO[0];

// The night we care about: the one we're in (midnight-7am) or the coming one (10pm-7am).
void overnightWindow(time_t now, time_t &start, time_t &end, int &endYear, int &endYday) {
  struct tm lt;
  localtime_r(&now, &lt);
  struct tm e = lt;
  e.tm_hour = NIGHT_END;
  e.tm_min = e.tm_sec = 0;
  if (lt.tm_hour >= NIGHT_END) e.tm_mday += 1;
  e.tm_isdst = -1;
  end = mktime(&e);  // normalises month/year rollover and DST
  struct tm s;
  localtime_r(&end, &s);
  endYear = s.tm_year;
  endYday = s.tm_yday;
  s.tm_mday -= 1;
  s.tm_hour = NIGHT_START;
  s.tm_isdst = -1;
  start = mktime(&s);
}

// ---- conditions -------------------------------------------------------------
Kind kindOf(int c) {
  if (c < 0) return K_NONE;
  if (c <= 1) return K_CLEAR;
  if (c == 2) return K_PARTLY;
  if (c == 3) return K_CLOUDY;
  if (c == 45 || c == 48) return K_FOG;
  if (c >= 51 && c <= 57) return K_DRIZZLE;
  if ((c >= 61 && c <= 67) || (c >= 80 && c <= 82)) return K_RAIN;
  if ((c >= 71 && c <= 77) || c == 85 || c == 86) return K_SNOW;
  if (c >= 95) return K_STORM;
  return K_CLOUDY;
}

const char *describe(int c) {
  switch (c) {
    case 0: return "Clear";
    case 1: return "Mostly clear";
    case 2: return "Partly cloudy";
    case 3: return "Overcast";
    case 45: case 48: return "Fog";
    case 51: case 53: case 55: return "Drizzle";
    case 56: case 57: return "Freezing drizzle";
    case 61: return "Light rain";
    case 63: return "Rain";
    case 65: return "Heavy rain";
    case 66: case 67: return "Freezing rain";
    case 71: return "Light snow";
    case 73: return "Snow";
    case 75: return "Heavy snow";
    case 77: return "Snow grains";
    case 80: return "Light showers";
    case 81: return "Showers";
    case 82: return "Heavy showers";
    case 85: case 86: return "Snow showers";
    case 95: return "Thunderstorm";
    case 96: case 99: return "Thunderstorm, hail";
  }
  return "";
}

int intensity(int c) {  // 1..3
  switch (c) {
    case 51: case 56: case 61: case 71: case 77: case 80: case 85: return 1;
    case 53: case 63: case 73: case 81: case 86: case 66: return 2;
    case 55: case 57: case 65: case 67: case 75: case 82: case 95: case 96: case 99: return 3;
  }
  return 1;
}

// broad groups: a change between groups is worth mentioning
Group groupOf(int c) {
  switch (kindOf(c)) {
    case K_CLEAR: case K_PARTLY: return G_FAIR;
    case K_FOG: return G_FOG;
    case K_DRIZZLE: case K_RAIN: case K_STORM: return G_WET;
    case K_SNOW: return G_SNOW;
    default: return G_CLOUD;
  }
}

// "5pm", "12am"
void hourText(time_t t, char *out, size_t n) {
  struct tm lt;
  localtime_r(&t, &lt);
  int h = lt.tm_hour % 12;
  snprintf(out, n, "%d%s", h ? h : 12, lt.tm_hour >= 12 ? "pm" : "am");
}

// The next notable change in the next 12 hours, e.g. "Clearing at 5pm", "Rain from 9pm".
// A change has to last at least two hours to count, so a one-hour blip isn't reported.
// shorter names for the forecast line, so it has room for the wind after it
const char *shortName(int c) {
  switch (c) {
    case 0: case 1: return "Clear skies";
    case 2: return "Some cloud";
    case 3: return "Cloudy";
    case 56: case 57: return "Icy drizzle";
    case 66: case 67: return "Icy rain";
    case 77: case 85: case 86: return "Snow";
    case 80: case 81: return "Showers";
    case 82: return "Downpours";
    case 95: return "Storms";
    case 96: case 99: return "Hail";
    default: return describe(c);
  }
}

void nextChange(Weather &w, time_t now, JsonArray ht, JsonArray hc, JsonArray hd) {
  Group cur = groupOf(w.code);
  for (size_t i = 0; i + 1 < ht.size(); i++) {
    time_t t = ht[i] | 0L;
    if (t <= now) continue;
    if (t > now + 12 * 3600) break;
    int c = hc[i] | -1, c2 = hc[i + 1] | -1;
    if (c < 0 || groupOf(c) == cur || groupOf(c2) != groupOf(c)) continue;
    char at[8];
    hourText(t, at, sizeof at);
    Group g = groupOf(c);
    if (g == G_FAIR) {
      bool night = (hd[i] | 1) == 0;
      snprintf(w.change, sizeof w.change, (cur == G_WET || cur == G_SNOW) ? "Dry from %s" : night ? "Clear skies from %s" : "Clearing at %s", at);
    } else if (g == G_CLOUD) {
      snprintf(w.change, sizeof w.change, (cur == G_WET || cur == G_SNOW) ? "Easing at %s" : "Cloudy from %s", at);
    } else {
      snprintf(w.change, sizeof w.change, "%s from %s", shortName(c), at);
    }
    return;
  }
  snprintf(w.change, sizeof w.change, "No change for 12h");
}

bool fetchWeather(Weather &w) {
  String url = String("https://api.open-meteo.com/v1/forecast?latitude=") + cfg.lat + "&longitude=" + cfg.lon +
               "&current=temperature_2m,weather_code,is_day,wind_speed_10m,wind_direction_10m&hourly=temperature_2m,weather_code,is_day"
               "&daily=temperature_2m_max,weather_code,sunrise,sunset"
               "&timezone=auto&timeformat=unixtime&past_days=1&forecast_days=3"
               "&temperature_unit=" + (cfg.fahrenheit ? "fahrenheit" : "celsius") + "&wind_speed_unit=" + windApi();
  NetworkClientSecure client;
  client.setInsecure();            // public weather data only; nothing private is sent
  client.setHandshakeTimeout(15);  // seconds; a stalled server must not block the weather forever
  client.setTimeout(15000);
  HTTPClient http;
  http.setConnectTimeout(10000);
  http.setTimeout(15000);
  USBSerial.println("weather: fetching");
  if (!http.begin(client, url)) {
    USBSerial.println("weather: begin failed");
    return false;
  }
  int code = http.GET();
  bool ok = false;
  if (code == 200) {
    String body = http.getString();
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, body);
    if (!err) {
      time_t now = time(nullptr), start, end;
      int endYear, endYday;
      overnightWindow(now, start, end, endYear, endYday);
      struct tm nl;
      localtime_r(&now, &nl);
      w.highIsToday = nl.tm_hour < NIGHT_END;
      w.now = doc["current"]["temperature_2m"] | NAN;
      w.code = doc["current"]["weather_code"] | -1;
      w.isDay = (doc["current"]["is_day"] | 1) == 1;
      w.wind = doc["current"]["wind_speed_10m"] | NAN;
      w.windDir = doc["current"]["wind_direction_10m"] | NAN;
      JsonArray ht = doc["hourly"]["time"], hv = doc["hourly"]["temperature_2m"], hc = doc["hourly"]["weather_code"],
                hd = doc["hourly"]["is_day"];
      int seen[100] = {0};  // hours of each weather code overnight
      for (size_t i = 0; i < ht.size(); i++) {
        time_t t = ht[i] | 0L;
        if (t < start || t > end) continue;
        if (!hv[i].isNull()) {
          float v = hv[i];
          if (isnan(w.low) || v < w.low) w.low = v;
        }
        int c = hc[i] | -1;
        if (c >= 0 && c < 100) seen[c]++;
      }
      // overnight icon: the most significant weather that lasts at least two hours (else the worst at all)
      for (int c = 99; c >= 0; c--)
        if (seen[c] >= 2) { w.lowCode = c; break; }
      if (w.lowCode < 0)
        for (int c = 99; c >= 0; c--)
          if (seen[c]) { w.lowCode = c; break; }
      nextChange(w, now, ht, hc, hd);
      JsonArray dt = doc["daily"]["time"], dv = doc["daily"]["temperature_2m_max"], dc = doc["daily"]["weather_code"],
                sr = doc["daily"]["sunrise"], ss = doc["daily"]["sunset"];
      for (size_t i = 0; i < sr.size() && w.nSun < 4; i++) {
        w.rise[w.nSun] = sr[i] | 0L;
        w.set[w.nSun] = ss[i] | 0L;
        if (w.rise[w.nSun] && w.set[w.nSun]) w.nSun++;
      }
      for (size_t i = 0; i < dt.size(); i++) {
        time_t t = (time_t)(dt[i] | 0L) + 12 * 3600;  // midday of that day
        struct tm d;
        localtime_r(&t, &d);
        if (d.tm_year == endYear && d.tm_yday == endYday && !dv[i].isNull()) {
          w.high = dv[i];
          w.highCode = dc[i] | -1;
        }
      }
      w.at = now;
      w.ok = ok = !isnan(w.now);
      USBSerial.printf("weather: code %d %s, now %.1f, wind %.0f km/h from %.0f, low %.1f (code %d), high %.1f (code %d), next: %s\n", w.code,
                       w.isDay ? "day" : "night", w.now, w.wind, w.windDir, w.low, w.lowCode, w.high, w.highCode, w.change);
    } else {
      USBSerial.printf("weather: JSON error %s\n", err.c_str());
    }
  } else {
    USBSerial.printf("weather: HTTP %d\n", code);
  }
  http.end();
  return ok;
}

#include "portal.h"

// what the network side is doing, shown on the loading screen
enum NetState { NS_WIFI, NS_NO_SSID, NS_JOIN_FAILED, NS_TIME, NS_FETCH, NS_FETCH_FAILED };
volatile int netState = NS_WIFI;
volatile bool refetchWeather = false;  // a new place or units from the settings page
uint32_t lastTouchAt = 0;  // for going dark when left alone (sleepMin)
bool asleep = false;       // gone dark: a touch only wakes it (set by updateMode)
float dimNow = 0;  // 0 day .. 1 fully dimmed for the night (set by updateMode)
const int WIFI_X = -1, WIFI_SEEK = 100;  // drawWifiBars: refused/missing, connecting
int previewLoad = -1;  // serial "L<n>": show the loading screen with message n (-1 off)

void netTask(void *) {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  if (cfg.ssid[0]) WiFi.begin(cfg.ssid, cfg.pass);
  uint32_t lastFetch = 0, lastTick = 0;
  bool fetched = false;
  for (;;) {
    // demo mode: the settings page (its own Wi-Fi network), answered often
    if (demoMode && !portal::on) {
      WiFi.setAutoReconnect(false);  // retrying a network that isn't there makes the setup network drop
      portal::begin();
      portal::join();
    }
    portal::poll();
    if (millis() - lastTick < 1000) {
      vTaskDelay(pdMS_TO_TICKS(demoMode ? 5 : 100));
      continue;
    }
    lastTick = millis();
    if (refetchWeather) {  // a new place or units: fetch now
      refetchWeather = false;
      fetched = false;
    }
    bool up = WiFi.status() == WL_CONNECTED;
    if (up) wifiRssi = WiFi.RSSI();
    if (up != wifiUp) {
      wifiUp = up;
      USBSerial.printf("wifi: %s\n", up ? WiFi.localIP().toString().c_str() : "disconnected");
    }
    if (!up) {
      wl_status_t st = WiFi.status();
      netState = st == WL_NO_SSID_AVAIL ? NS_NO_SSID : st == WL_CONNECT_FAILED ? NS_JOIN_FAILED : NS_WIFI;
    } else if (!timeValid()) {
      netState = NS_TIME;
    } else if (!fetched && netState != NS_FETCH_FAILED) {
      netState = NS_FETCH;
    }
    // (not in demo mode, which shows made-up weather: a fetch would hold up the settings page)
    if (up && timeValid() && !demoMode && (!fetched || millis() - lastFetch > WEATHER_EVERY_MS)) {
      Weather w;
      lastFetch = millis();
      if (!fetched) netState = NS_FETCH;
      if (fetchWeather(w)) {
        fetched = true;
        xSemaphoreTake(weatherLock, portMAX_DELAY);
        weather = w;
        xSemaphoreGive(weatherLock);
      } else {
        lastFetch = millis() - WEATHER_EVERY_MS + 60000;  // retry in a minute
        if (!fetched) netState = NS_FETCH_FAILED;
      }
    }
  }
}

IconId iconFor(int c, bool day) {
  switch (kindOf(c)) {
    case K_CLEAR: return day ? ICON_CLEAR_DAY : ICON_CLEAR_NIGHT;
    case K_PARTLY: return day ? ICON_PARTLY_CLOUDY_DAY : ICON_PARTLY_CLOUDY_NIGHT;
    case K_CLOUDY: return ICON_OVERCAST;
    case K_FOG: return day ? ICON_FOG_DAY : ICON_FOG_NIGHT;
    case K_DRIZZLE: return (c == 56 || c == 57) ? ICON_SLEET : ICON_DRIZZLE;
    case K_RAIN:
      if (c == 66 || c == 67) return ICON_SLEET;
      if (c >= 80) return day ? ICON_PARTLY_CLOUDY_DAY_RAIN : ICON_PARTLY_CLOUDY_NIGHT_RAIN;
      return ICON_RAIN;
    case K_SNOW: return ICON_SNOW;
    case K_STORM: return day ? ICON_THUNDERSTORMS_DAY_RAIN : ICON_THUNDERSTORMS_NIGHT_RAIN;
    default: return ICON_NOT_AVAILABLE;
  }
}

// ---- drawing: icons and anti-aliased text ------------------------------------------------
// draw an icon with the left edge of the picture at `left`, centred vertically on cy
// an icon's shape in one colour (its own colours ignored)
void drawIconTint(const IconImg &ic, int left, int cy, uint16_t c, uint8_t alpha) {
  int y0 = cy - ic.h / 2, i = 0;
  for (int y = 0; y < ic.h; y++)
    for (int x = 0; x < ic.w; x++, i++) {
      uint8_t a4 = (ic.alpha4[i >> 1] >> ((i & 1) ? 0 : 4)) & 0x0F;
      if (a4) blend(left + x, y0 + y, c, a4 * 17 * alpha / 255);
    }
}

void drawIconAt(const IconImg &ic, int left, int cy) {
  int y0 = cy - ic.h / 2, i = 0;
  for (int y = 0; y < ic.h; y++)
    for (int x = 0; x < ic.w; x++, i++) {
      uint8_t a4 = (ic.alpha4[i >> 1] >> ((i & 1) ? 0 : 4)) & 0x0F;
      if (a4) blend(left + x, y0 + y, ic.rgb[i], a4 * 17);
    }
}

const AAGlyph *glyph(const AAFont &f, uint16_t cp) {
  for (int i = 0; i < f.n; i++)
    if (f.glyphs[i].cp == cp) return &f.glyphs[i];
  return nullptr;
}

// decode UTF-8 just enough for ASCII and the degree sign
static int nextCp(const char *&s) {
  uint8_t c = *s++;
  if (c < 0x80) return c;
  if ((c & 0xE0) == 0xC0 && *s) return ((c & 0x1F) << 6) | (*s++ & 0x3F);
  return '?';
}

int textWidth(const AAFont &f, const char *s) {
  int w = 0;
  while (*s) {
    const AAGlyph *g = glyph(f, nextCp(s));
    if (g) w += g->adv;
  }
  return w;
}

int drawText(const AAFont &f, const char *s, int x, int baseline, uint16_t c, Align a = LEFT, uint8_t alpha = 255) {
  int w = textWidth(f, s);
  if (a == CENTER) x -= w / 2;
  if (a == RIGHT) x -= w;
  while (*s) {
    const AAGlyph *g = glyph(f, nextCp(s));
    if (!g) continue;
    const uint8_t *bits = f.bits + g->off;
    int rowBytes = (g->w + 1) / 2;
    for (int gy = 0; gy < g->h; gy++)
      for (int gx = 0; gx < g->w; gx++) {
        uint8_t a4 = (bits[gy * rowBytes + (gx >> 1)] >> ((gx & 1) ? 0 : 4)) & 0x0F;
        if (a4) blend(x + g->dx + gx, baseline + g->dy + gy, c, a4 * 17 * alpha / 255);
      }
    x += g->adv;
  }
  return w;
}

// an arrow pointing along compass bearing `to` (radians, 0 = up/north, clockwise), `len` px long,
// centred on (cx, cy): an anti-aliased shaft with a solid head
void drawArrow(float cx, float cy, float to, float len, uint16_t c, uint8_t alpha) {
  float dx = sinf(to), dy = -cosf(to), px_ = -dy, py_ = dx;
  float tx = cx + dx * len / 2, ty = cy + dy * len / 2;             // tip
  float bx = cx - dx * len / 2, by = cy - dy * len / 2;             // tail
  const float HL = 7, HW = 5, SW = 1.1f;                            // head length, head half-width, shaft half-width
  float hx = tx - dx * HL, hy = ty - dy * HL;                       // middle of the head's base
  float ax = hx + px_ * HW, ay = hy + py_ * HW, ex = hx - px_ * HW, ey = hy - py_ * HW;
  auto edge = [](float x0, float y0, float x1, float y1, float x, float y) {  // signed distance, + inside (clockwise order)
    float ux = x1 - x0, uy = y1 - y0, l = sqrtf(ux * ux + uy * uy);
    return ((x - x0) * uy - (y - y0) * ux) / l;
  };
  // keep the triangle's corners clockwise so "inside" is positive for every edge
  if ((ax - tx) * (ey - ty) - (ay - ty) * (ex - tx) > 0) { float t = ax; ax = ex; ex = t; t = ay; ay = ey; ey = t; }
  int r = (int)(len / 2) + 3;
  for (int y = (int)cy - r; y <= (int)cy + r; y++)
    for (int x = (int)cx - r; x <= (int)cx + r; x++) {
      float fx = x + 0.5f, fy = y + 0.5f;
      // shaft: distance to the segment from the tail to the head's base
      float vx = hx - bx, vy = hy - by, t = constrain(((fx - bx) * vx + (fy - by) * vy) / (vx * vx + vy * vy), 0.0f, 1.0f);
      float ddx = fx - (bx + vx * t), ddy = fy - (by + vy * t);
      float cov = constrain(SW + 0.5f - sqrtf(ddx * ddx + ddy * ddy), 0.0f, 1.0f);
      float in = min(min(edge(tx, ty, ax, ay, fx, fy), edge(ax, ay, ex, ey, fx, fy)), edge(ex, ey, tx, ty, fx, fy));
      cov = max(cov, constrain(in + 0.5f, 0.0f, 1.0f));
      if (cov > 0) blend(x, y, c, (uint32_t)(cov * alpha));
    }
}

// text with a soft dark shadow so it stays readable over bright skies and effects
int drawTextS(const AAFont &f, const char *s, int x, int baseline, uint16_t c, Align a = LEFT) {
  drawText(f, s, x + 1, baseline + 2, 0, a, 110);
  return drawText(f, s, x, baseline, c, a);
}

// ---- drawing: shapes with soft edges ---------------------------------------------------------
void softDisc(float cx, float cy, float r, uint16_t c, uint8_t a) {  // alpha falls off to the edge
  // walk in memory order (landscape y is contiguous in the buffer) with integer maths: this is hot
  if (r < 1 || !a) return;
  int ri = (int)r, icx = (int)cx, icy = (int)cy;
  int x0 = max(0, icx - ri), x1 = min(W - 1, icx + ri), y0 = max(0, icy - ri), y1 = min(H - 1, icy + ri);
  if (x0 > x1 || y0 > y1) return;
  int r2 = ri * ri;
  uint32_t k = ((uint32_t)a << 16) / r2;  // alpha drop per unit of distance squared, 16.16
  for (int x = x0; x <= x1; x++) {
    int dx = x - icx, dx2 = dx * dx;
    if (dx2 >= r2) continue;
    int span = (int)sqrtf((float)(r2 - dx2));
    int ya = max(y0, icy - span), yb = min(y1, icy + span);
    if (ya > yb) continue;
    markSpan(x, ya, yb);
    uint16_t *p = px(fb, x, ya);
    for (int y = ya; y <= yb; y++, p++) {
      int dy = y - icy;
      int d2 = dx2 + dy * dy;
      int al = a - (int)((d2 * k) >> 16);
      if (al > 0) blendAt(p, c, al);
    }
  }
}

void disc(float cx, float cy, float r, uint16_t c, uint8_t a) {  // anti-aliased solid disc
  int x0 = cx - r - 1, x1 = cx + r + 1, y0 = cy - r - 1, y1 = cy + r + 1;
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      float d = sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy));
      float cov = constrain(r + 0.5f - d, 0.0f, 1.0f);
      if (cov > 0) blend(x, y, c, (uint32_t)(a * cov));
    }
}

// streak from (x, y) back along (dx, dy), fading towards the tail
void streak(float x, float y, float dx, float dy, uint16_t c, uint8_t a, int width) {
  int n = max(fabsf(dx), fabsf(dy));
  if (n < 1) n = 1;
  for (int i = 0; i <= n; i++) {
    float t = (float)i / n;
    uint32_t al = a * (1 - t);
    int sx = x - dx * t, sy = y - dy * t;
    blend(sx, sy, c, al);
    if (width > 1) blend(sx + 1, sy, c, al / 2);
  }
}

// ---- sky backgrounds ------------------------------------------------------------------

// dusk: the last stretch before sunset, a deep blue-violet top over a warm horizon (muted under cloud)
Sky duskSky(Kind k) {
  switch (k) {
    case K_CLEAR: return Sky{{26, 30, 76}, {176, 92, 66}};
    case K_PARTLY: return Sky{{32, 32, 72}, {160, 88, 72}};
    case K_CLOUDY: return Sky{{36, 34, 50}, {112, 80, 76}};
    case K_FOG: return Sky{{56, 52, 62}, {132, 108, 100}};
    case K_DRIZZLE:
    case K_RAIN: return Sky{{22, 22, 38}, {78, 60, 66}};
    case K_STORM: return Sky{{18, 12, 30}, {70, 44, 56}};
    case K_SNOW: return Sky{{52, 52, 78}, {146, 118, 116}};
    default: return Sky{{0, 0, 0}, {0, 0, 0}};
  }
}

Sky skyFor(Kind k, bool day, bool dusk) {
  if (dusk) return duskSky(k);
  switch (k) {
    case K_CLEAR: return day ? Sky{{14, 58, 128}, {58, 128, 196}} : Sky{{2, 4, 16}, {14, 24, 54}};
    case K_PARTLY: return day ? Sky{{22, 56, 110}, {76, 116, 160}} : Sky{{6, 8, 18}, {26, 32, 46}};
    case K_CLOUDY: return day ? Sky{{40, 46, 58}, {86, 94, 108}} : Sky{{10, 11, 16}, {32, 35, 42}};
    case K_FOG: return day ? Sky{{58, 62, 68}, {104, 108, 114}} : Sky{{16, 17, 20}, {44, 46, 50}};
    case K_DRIZZLE:
    case K_RAIN: return day ? Sky{{20, 30, 46}, {54, 68, 88}} : Sky{{5, 7, 12}, {22, 28, 38}};
    case K_STORM: return day ? Sky{{14, 12, 28}, {44, 40, 64}} : Sky{{4, 3, 10}, {22, 20, 34}};
    case K_SNOW: return day ? Sky{{46, 58, 78}, {108, 120, 138}} : Sky{{10, 13, 20}, {38, 44, 56}};
    default: return Sky{{0, 0, 0}, {0, 0, 0}};
  }
}

static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

// layout
// everything lines up on two edges: LEFT_X (time, icons, text, labels) and RIGHT_X (Wi-Fi, temperatures).
// The bottom is one darker band from BAND_TOP down, split into two halves by a thin vertical line.
static const int BAND_TOP = 244, HALF = W / 2;
static const int LEFT_X = PAD, RIGHT_X = W - PAD;
static const int ICON_X = LEFT_X + 58, ICON_Y = 112;  // middle of the big icon (for the sun glow)

// background: dithered vertical gradient, a glow behind the sun or moon, and the two panels
// A sky is built a piece at a time (the gradient, the glow, each cloud of an overcast deck, the band),
// one piece a frame, so the animation never stops for it; then it's cross-faded in.
struct SkyBuild {
  Kind k;
  bool day, dusk, loading;
  int stage = 0, row = 0;
  float x = 0;
} sb;

void startSky(Kind k, bool day, bool dusk, bool loading) {
  sb = SkyBuild();
  sb.k = k, sb.day = day, sb.dusk = dusk, sb.loading = loading;
}

// the next piece, drawn into `into`; true once it's finished
bool buildSkyStep(uint16_t *into) {
  Kind k = sb.k;
  bool day = sb.day, dusk = sb.dusk, loading = sb.loading;
  uint16_t *save = fb;
  fb = into;
  bool done = false;
  if (sb.stage == 0) {
  Sky s = skyFor(k, day, dusk);
  // each row has only four colours (the dither repeats every 4 pixels): work those out, then fill
  // in memory order (a landscape column at a time)
  static uint16_t rowc[H][4];
  for (int y = 0; y < H; y++) {
    float t = (float)y / (H - 1);
    float c[3];
    for (int i = 0; i < 3; i++) c[i] = s.t[i] + (s.b[i] - s.t[i]) * t;
    for (int k = 0; k < 4; k++) {
      float d = (BAYER[y & 3][k] - 7.5f) / 16.0f;  // spread rounding error so there's no banding
      int r = constrain((int)(c[0] + d * 8), 0, 255), g = constrain((int)(c[1] + d * 4), 0, 255),
          b = constrain((int)(c[2] + d * 8), 0, 255);
      rowc[y][k] = rgb(r, g, b);
    }
  }
  for (int x = 0; x < W; x++) {
    uint16_t *col = px(into, x, 0);
    for (int y = 0; y < H; y++) col[y] = rowc[y][x & 3];
  }
  sb.stage = 1;
  } else if (sb.stage == 1) {
  // warm sun glow / cool moon glow behind the icon (not behind the partly cloudy sun: it greys the sky there)
  if (!loading && (k == K_CLEAR || (k == K_PARTLY && !day))) {
    // by day a near-white glow that just brightens the blue (yellow mixed into blue turns it grey),
    // dithered so it fades out with no rings
    uint16_t glow = dusk ? rgb(255, 140, 70) : day ? rgb(250, 248, 236) : rgb(150, 170, 230);
    const float R = 130, peak = dusk ? 80 : day ? 60 : 34;
    for (int y = max(0, ICON_Y - (int)R); y < min(H, ICON_Y + (int)R); y++)
      for (int x = max(0, ICON_X - (int)R); x < min(W, ICON_X + (int)R); x++) {
        float d = sqrtf((float)(x - ICON_X) * (x - ICON_X) + (float)(y - ICON_Y) * (y - ICON_Y)) / R;
        if (d >= 1) continue;
        float a = peak * (1 - d) * (1 - d) + (BAYER[y & 3][x & 3] - 7.5f) * 0.55f;
        if (a >= 1) blend(x, y, glow, (uint32_t)a);
      }
  }
  sb.stage = k == K_CLOUDY ? 2 : 3;
  sb.row = 0;
  sb.x = frand(-100, -20);
  } else if (sb.stage == 2) {  // the overcast deck: one cloud
    if (!drawDeckCloud(sb.row, sb.x, day, dusk)) {
      sb.row++;
      sb.x = frand(-100, -20);
      if (sb.row == 5) sb.stage = 3;
    }
  } else {
  // the bottom band for the overnight low and the next day's high, with a soft top edge and a divider
  if (!loading) {
    uint16_t bc = k == K_NONE ? C_WHITE : 0;
    int ba = k == K_NONE ? 22 : 90;
    // the background starts at BAND_TOP, halfway between the forecast line above (last row 220) and the
    // labels below (first row 267), with a 2-row soft edge
    for (int y = BAND_TOP; y < H; y++) {
      int a = ba * min(y - BAND_TOP + 1, 2) / 2;
      for (int x = 0; x < W; x++) blend(x, y, bc, a);
    }
    for (int y = BAND_TOP + 18; y < H - 18; y++) blend(HALF, y, C_WHITE, 45);
  }
  done = true;
  }
  fb = save;
  return done;
}

void buildSky(Kind k, bool day, bool dusk, bool loading) {  // all at once (at start-up)
  startSky(k, day, dusk, loading);
  while (!buildSkyStep(sky)) {
  }
}

// ---- effects --------------------------------------------------------------------------
static const int MAX_P = 220, MAX_DROPS = 16, MAX_SPLASH = 24;
Particle parts[MAX_P];
Droplet drops[MAX_DROPS];
Splash splashes[MAX_SPLASH];
int nParts = 0, nDrops = 0;
Kind fxKind = K_NONE;
int fxLevel = -1;
bool fxDay = true;
bool fxDusk = false;  // tints clouds and fog warm
float flash = 0;
uint32_t nextFlash = 0, nextShoot = 0;
float shootX = -1, shootY = 0;

// cloud and fog drift: 1 = the old speed (about 15 km/h of wind); negative drifts right to left.
// The screen is taken to face north, so a westerly (from 270 degrees) carries clouds to the right.
float windMul = 1;
void setWind(const Weather &w) {
  if (isnan(w.wind)) {
    windMul = 1;
    return;
  }
  float m = constrain(w.wind / windPerKmh() / 15.0f, 0.25f, 4.0f);
  windMul = (!isnan(w.windDir) && sinf(w.windDir * DEG_TO_RAD) > 0) ? -m : m;  // from the east: leftwards
}

float frand(float a, float b) { return a + (b - a) * (esp_random() / 4294967295.0f); }

// ---- clouds: each one is rendered once, when it appears, into its own sprite -------------
// A cumulus: a flat base, three or four puffs along it and one or two bigger ones on top. Each texel
// holds coverage (high byte) and shade (low byte, 0 = lit top .. 255 = shaded underside); colour is
// picked from a light-to-shadow ramp when it is drawn, so the same sprite works by day, dusk and night.
// Sprites are stored column by column, like the frame buffers, and span 3.6r x 2.2r around the centre.
static const int MAX_CLOUDS = 8, CLOUD_RMAX = 120;  // sprites take up to 3.6r x 2.2r (top[]/bot[] hold 440)
static const int CSW = (int)(3.6f * CLOUD_RMAX) + 2, CSH = (int)(2.2f * CLOUD_RMAX) + 2;  // within top[]/bot[]
CloudSprite clouds[MAX_CLOUDS];

void makeCloud(CloudSprite &c, float r, int S = 2) {  // S: worked out every S pixels, then scaled up
  if (!c.px) c.px = (uint16_t *)heap_caps_malloc((size_t)CSW * CSH * 2, MALLOC_CAP_SPIRAM);
  if (!c.px) return;
  c.w = min(CSW, (int)(3.6f * r));
  c.h = min(CSH, (int)(2.2f * r));
  c.cx = c.w / 2;
  c.cy = (int)(1.5f * r);  // the base sits 0.6r below the centre
  float lx[6], ly[6], lr[6];
  int n = 0, nb = 3 + (esp_random() & 1);
  for (int i = 0; i < nb; i++, n++) {  // along the base
    lx[n] = (-1 + 2.0f * i / (nb - 1)) * r * frand(0.75f, 0.88f);  // close together, so they overlap well
    lr[n] = r * frand(0.6f, 0.78f);
    ly[n] = 0.6f * r - lr[n] * 0.75f;
  }
  int nt = 1 + (esp_random() & 1);
  for (int i = 0; i < nt; i++, n++) {  // on top
    lx[n] = nt == 1 ? frand(-0.25f, 0.25f) * r : (i ? frand(0.1f, 0.5f) : frand(-0.5f, -0.1f)) * r;
    lr[n] = r * (i ? frand(0.6f, 0.8f) : frand(0.8f, 1.0f));
    ly[n] = -frand(0.2f, 0.4f) * r;
  }
  // no divisions in the loops (this chip divides floats in software): reciprocals worked out here
  float top = -1.45f * r, bottom = 0.62f * r;
  float inv2[6], inv1[6];
  for (int j = 0; j < n; j++) inv1[j] = 1 / lr[j], inv2[j] = inv1[j] * inv1[j];
  const float invBase = 1 / (0.3f * r), invVert = 1 / (bottom - top);
  // worked out on a coarser grid (every S pixels: clouds are soft, so nothing is lost), then scaled up
  // smoothly
  static uint16_t *half = nullptr;
  const int hw = c.w / S + 2, hh2 = c.h / S + 2;
  if (!half) half = (uint16_t *)heap_caps_malloc((size_t)(CSW / 2 + 2) * (CSH / 2 + 2) * 2, MALLOC_CAP_SPIRAM);
  if (!half) return;
  for (int hx = 0; hx < hw; hx++) {
    float fx = hx * S - c.cx;
    uint16_t *o = half + (size_t)hx * hh2;
    int ya = hh2 * S, yb = -1;
    for (int j = 0; j < n; j++) {
      float dx = fx - lx[j], h2 = lr[j] * lr[j] - dx * dx;
      if (h2 <= 0) continue;
      float hh = sqrtf(h2);
      ya = min(ya, (int)(ly[j] - hh + c.cy) - S);
      yb = max(yb, (int)(ly[j] + hh + c.cy) + S);
    }
    memset(o, 0, hh2 * 2);
    for (int hy = max(0, ya / S); hy <= min(hh2 - 1, yb / S); hy++) {
      float fy = hy * S - c.cy;
      float best = 0, sum = 0, ny = 0;  // puffs add up, so they merge with no notch where they meet
      for (int j = 0; j < n; j++) {
        float dx = fx - lx[j], dy = fy - ly[j];
        float d = 1 - (dx * dx + dy * dy) * inv2[j];
        if (d > 0) {
          sum += d * d;
          if (d > best) {
            best = d;
            ny = dy * inv1[j];  // -1 at the top of this puff .. 1 at its bottom
          }
        }
      }
      if (sum <= 0) continue;
      float base = constrain((0.62f * r - fy) * invBase, 0.0f, 1.0f);  // flat underside, feathered
      float cov = constrain(sum * 2, 0.0f, 1.0f) * base;               // body fades out over the outer part
      cov = cov * cov * (3 - 2 * cov);
      float vert = constrain((fy - top) * invVert, 0.0f, 1.0f);
      float shade = constrain(0.55f * vert * vert + 0.45f * (0.5f + 0.5f * ny), 0.0f, 1.0f);
      o[hy] = (uint16_t)((uint8_t)(cov * 255) << 8 | (uint8_t)(shade * 255));
    }
  }
  // scale up: for each column, blend the two grid columns either side (in fast memory), then step down
  // it blending between grid rows. S is 2 or 4, so the divisions are shifts
  const int sh1 = S == 4 ? 2 : 1;
  static int32_t colCv[CSH / 2 + 4], colSh[CSH / 2 + 4];
  for (int x = 0; x < c.w; x++) {
    uint16_t *o = c.px + (size_t)x * c.h;
    const uint16_t *h0 = half + (size_t)(x >> sh1) * hh2, *h1 = h0 + hh2;
    const int wx = x & (S - 1);
    for (int k = 0; k < hh2; k++) {  // across: in units of 1/S
      uint32_t p0 = h0[k], p1 = h1[k];
      colCv[k] = (int32_t)((p0 >> 8) * (S - wx) + (p1 >> 8) * wx);
      colSh[k] = (int32_t)((p0 & 255) * (S - wx) + (p1 & 255) * wx);
    }
    int t = c.h, b = -1;
    for (int y = 0; y < c.h; y++) {
      int k = y >> sh1, wy = y & (S - 1);
      uint32_t cv = (uint32_t)(colCv[k] * (S - wy) + colCv[k + 1] * wy) >> (2 * sh1);  // down
      uint32_t sh = (uint32_t)(colSh[k] * (S - wy) + colSh[k + 1] * wy) >> (2 * sh1);
      o[y] = (uint16_t)(cv << 8 | sh);
      if (o[y] >= 0x0300) {  // visible
        t = min(t, y);
        b = y;
      }
    }
    c.top[x] = t > b ? 1 : t;  // empty column: top > bottom
    c.bot[x] = t > b ? 0 : b;
  }
}

// light-to-shadow colours for clouds; `deeper` (0..255) pushes them towards shadow, for the overcast deck
void cloudRampFor(Kind k, bool day, bool dusk, uint8_t deeper, uint16_t *ramp) {
  uint16_t lit, shadow;
  if (dusk) lit = rgb(255, 212, 190), shadow = rgb(112, 92, 116);
  else if (!day) lit = rgb(118, 126, 146), shadow = rgb(40, 44, 58);
  else if (k == K_CLOUDY) lit = rgb(226, 230, 238), shadow = rgb(118, 126, 142);
  else lit = rgb(252, 253, 255), shadow = rgb(158, 172, 194);
  lit = mix(lit, shadow, deeper);
  shadow = mix(shadow, 0, deeper / 2);
  for (int j = 0; j < 32; j++) ramp[j] = mix(lit, shadow, j * 255 / 31);
}

// overcast: a nearly unbroken deck of slightly darker clouds painted into the sky once, so it costs
// nothing per frame; a few lighter clouds drift across it
CloudSprite deckCloud;
// one cloud of the deck, in row `row` at `x` (then moved along); false once the row is full
bool drawDeckCloud(int row, float &x, bool day, bool dusk) {
  if (x >= W + 120) return false;
  uint16_t ramp[32];
  cloudRampFor(K_CLOUDY, day, dusk, 70, ramp);
  const int rowY[] = {20, 115, 210, 300, 390};  // down to the bottom: the band's darkening goes over them
  makeCloud(deckCloud, frand(95, CLOUD_RMAX), 4);  // a soft background: a coarse grid will do
  drawCloud(deckCloud, x, rowY[row] + frand(-15, 15), (uint8_t)frand(195, 235), ramp);
  x += frand(150, 200);
  return true;
}

// draw sprite c centred at (x, y) with overall opacity a, colours from a 32-step lit-to-shadow ramp
void drawCloud(const CloudSprite &c, float x, float y, uint8_t a, const uint16_t *ramp) {
  if (!c.px) return;
  int x0 = (int)x - c.cx, y0 = (int)y - c.cy;
  for (int i = max(0, -x0); i < c.w && x0 + i < W; i++) {
    int ya = max(0, y0 + c.top[i]), yb = min(H - 1, y0 + c.bot[i]);
    if (ya > yb) continue;
    const uint16_t *s = c.px + (size_t)i * c.h + (ya - y0);
    markSpan(x0 + i, ya, yb);
    uint16_t *q = px(fb, x0 + i, ya);
    for (int yy = ya; yy <= yb; yy++, q++, s++) {
      uint32_t al = (*s >> 8) * a >> 8;
      if (al) blendAt(q, ramp[(*s & 0xFF) >> 3], al);
    }
  }
}

void spawn(Particle &p, bool anywhere) {
  uint32_t r = esp_random() % 10;
  p.layer = r < 5 ? 0 : (r < 8 ? 1 : 2);  // 50% far, 30% mid, 20% near
  p.phase = frand(0, 6.28f);
  switch (fxKind) {
    case K_RAIN:
    case K_STORM:
    case K_DRIZZLE: {
      bool dz = fxKind == K_DRIZZLE;
      const float speed[3] = {8.5f, 13, 19}, len[3] = {13, 23, 38};
      const uint8_t al[3] = {60, 110, 170};
      p.vy = speed[p.layer] * frand(0.85f, 1.15f) * (dz ? 0.6f : 1);
      p.vx = 0;  // straight down
      p.size = len[p.layer] * (dz ? 0.45f : 1);
      p.alpha = al[p.layer] * (dz ? 0.8f : 1);
      p.x = frand(0, W);
      p.y = anywhere ? frand(-20, H) : frand(-60, -5);
      break;
    }
    case K_SNOW: {
      const float speed[3] = {0.7f, 1.2f, 2.0f}, rad[3] = {1.2f, 2.2f, 5.5f};
      const uint8_t al[3] = {140, 190, 120};
      p.vy = speed[p.layer] * frand(0.8f, 1.2f);
      p.vx = frand(-0.3f, 0.3f);
      p.size = rad[p.layer] * frand(0.8f, 1.3f);
      p.alpha = al[p.layer];
      p.x = frand(-10, W + 10);
      p.y = anywhere ? frand(-10, H) : frand(-30, -8);
      break;
    }
    case K_FOG:
      p.size = frand(280, 460);  // band width
      p.vx = frand(0.15f, 0.45f) * (p.layer + 1) * 0.6f;
      p.vy = frand(70, 120);  // band height
      p.alpha = frand(30, 50);
      p.x = anywhere ? frand(-p.size, W) : windMul >= 0 ? -p.size - frand(0, 60) : W + frand(0, 60);
      p.y = frand(40, H - 30);
      break;
    case K_CLOUDY:
    case K_PARTLY:  // soft drifting clouds, drawn as a few overlapping soft discs
      p.size = fxKind == K_CLOUDY ? frand(60, 95) : frand(50, 85);
      p.vx = frand(0.08f, 0.22f) * (p.layer + 1);
      p.vy = 0;
      p.alpha = (fxKind == K_CLOUDY ? frand(150, 200) : frand(130, 175)) * (0.7f + 0.15f * p.layer);  // far: fainter
      p.x = anywhere ? frand(-120, W + 60) : windMul >= 0 ? -p.size * 1.8f : W + p.size * 1.8f;
      p.y = frand(60, 210);
      if (&p - parts < MAX_CLOUDS) makeCloud(clouds[&p - parts], p.size);
      break;
    case K_CLEAR:
      if (!fxDay) {  // stars
        p.x = frand(0, W);
        p.y = frand(50, H);
        p.size = p.layer == 2 ? 1.4f : 0.9f;
        p.alpha = frand(90, 230);
        p.vx = p.vy = 0;
      } else {  // slow warm motes in the sunlight
        p.x = frand(0, W);
        p.y = anywhere ? frand(0, H) : H + 5;
        p.vx = frand(-0.15f, 0.15f);
        p.vy = frand(-0.25f, -0.05f);
        p.size = frand(2, 6);
        p.alpha = frand(14, 34);
      }
      break;
    default:
      break;
  }
}

void setEffect(Kind k, int level, bool day) {
  if (k == fxKind && level == fxLevel && day == fxDay) return;
  fxKind = k;
  fxLevel = level;
  fxDay = day;
  int n = 0;
  switch (k) {
    case K_RAIN: case K_STORM: n = 60 + level * 45; break;
    case K_DRIZZLE: n = 70 + level * 20; break;
    case K_SNOW: n = 50 + level * 40; break;
    case K_FOG: n = 9; break;
    case K_CLOUDY: n = 3; break;
    case K_PARTLY: n = 3; break;
    case K_CLEAR: n = day ? 14 : 80; break;
    default: n = 0;
  }
  nParts = min(n, MAX_P);
  for (int i = 0; i < nParts; i++) spawn(parts[i], true);
  nDrops = min((k == K_RAIN || k == K_STORM) ? 8 + level * 3 : (k == K_DRIZZLE ? 6 : 0), MAX_DROPS);
  for (int i = 0; i < nDrops; i++)
    drops[i] = {frand(10, W - 10), frand(10, H - 10), frand(2.5f, 6.5f), 0, millis() + (uint32_t)frand(2000, 15000)};
  for (auto &s : splashes) s.live = false;
  nextFlash = millis() + 3000;
  nextShoot = millis() + 6000;
}

void addSplash(float x, float y) {
  for (auto &s : splashes)
    if (!s.live) {
      s = {x, y, millis(), true};
      return;
    }
}

void drawEffect() {
  uint32_t ms = millis();
  static uint32_t lastMs = ms;
  float k = constrain((ms - lastMs) / 40.0f, 0.1f, 3.0f);  // speeds are per 40 ms
  lastMs = ms;
  const uint16_t rainC = rgb(185, 210, 255), snowC = rgb(245, 248, 255), fogC = fxDusk ? rgb(226, 204, 198) : rgb(210, 214, 220);
  // clouds: lit tops and shaded undersides; overcast is greyer, dusk lights them warm from the side
  uint16_t cloudRamp[32];
  if (fxKind == K_CLOUDY || fxKind == K_PARTLY) cloudRampFor(fxKind, fxDay, fxDusk, 0, cloudRamp);

  for (int i = 0; i < nParts; i++) {
    Particle &p = parts[i];
    switch (fxKind) {
      case K_RAIN:
      case K_STORM:
      case K_DRIZZLE:
        p.x += p.vx * k;
        p.y += p.vy * k;
        streak(p.x, p.y, p.vx / p.vy * p.size, p.size, rainC, p.alpha, p.layer == 2 ? 2 : 1);
        if (p.y > H - 6 - (2 - p.layer) * 18) {  // nearer drops land lower on the screen
          if (p.layer >= 1 && fxKind != K_DRIZZLE) addSplash(p.x, p.y);
          spawn(p, false);
        }
        break;
      case K_SNOW:
        p.x += (p.vx + sinf(ms / 1100.0f + p.phase) * 0.35f * (p.layer + 1)) * k;
        p.y += p.vy * k;
        if (p.layer == 2) softDisc(p.x, p.y, p.size, snowC, p.alpha);  // close flakes: soft bokeh
        else disc(p.x, p.y, p.size, snowC, p.alpha);
        if (p.y > H + 8) spawn(p, false);
        break;
      case K_FOG:  // drawn into the background by layersIntoBase; only moves here
        p.x += p.vx * windMul * k;
        if (windMul >= 0 ? p.x > W : p.x + p.size < 0) spawn(p, false);  // gone off the far side
        break;
      case K_CLOUDY:
      case K_PARTLY:
        p.x += p.vx * windMul * k;
        if (i < MAX_CLOUDS) drawCloud(clouds[i], p.x, p.y, p.alpha, cloudRamp);
        if (windMul >= 0 ? p.x - p.size * 1.8f > W : p.x + p.size * 1.8f < 0) spawn(p, false);  // off the far side
        break;
      case K_CLEAR:
        if (!fxDay) {
          float tw = 0.55f + 0.45f * sinf(ms / 650.0f + p.phase * 3);
          uint8_t a = p.alpha * tw;
          blend(p.x, p.y, C_WHITE, a);
          if (p.layer == 2) {
            blend(p.x + 1, p.y, C_WHITE, a / 3);
            blend(p.x - 1, p.y, C_WHITE, a / 3);
            blend(p.x, p.y + 1, C_WHITE, a / 3);
            blend(p.x, p.y - 1, C_WHITE, a / 3);
          }
        } else {
          p.x += p.vx * k;
          p.y += p.vy * k;
          softDisc(p.x, p.y, p.size, rgb(255, 230, 170), p.alpha * (0.6f + 0.4f * sinf(ms / 900.0f + p.phase)));
          if (p.y < -10 || p.x < -10 || p.x > W + 10) spawn(p, false);
        }
        break;
      default:
        break;
    }
  }

  // splashes: small rings that widen and fade
  for (auto &s : splashes) {
    if (!s.live) continue;
    float age = (ms - s.born) / 300.0f;
    if (age >= 1) {
      s.live = false;
      continue;
    }
    float rx = 2 + age * 9, ry = rx * 0.32f;
    uint8_t a = 150 * (1 - age);
    for (int j = 0; j < 14; j++) {
      float an = PI + j * PI / 13;  // upper half of the ring
      blend(s.x + cosf(an) * rx, s.y + sinf(an) * ry, rainC, a);
    }
  }

  // drops on the glass: lens-like body, bright highlight; now and then one slides down
  for (int i = 0; i < nDrops; i++) {
    Droplet &d = drops[i];
    if (ms > d.slideAt) {
      d.vy = min(d.vy + 0.25f * k, 6.0f);
      d.y += d.vy * k;
      streak(d.x, d.y - d.r, 0, min(d.y, 40.0f), rgb(200, 220, 255), 40, 1);  // wet trail
      if (d.y > H + 10)
        d = {frand(10, W - 10), frand(-20, H * 0.6f), frand(2.5f, 6.5f), 0, ms + (uint32_t)frand(4000, 20000)};
    }
    softDisc(d.x, d.y, d.r + 1, 0, 70);
    disc(d.x, d.y, d.r, rgb(150, 175, 210), 60);
    disc(d.x - d.r * 0.35f, d.y - d.r * 0.35f, max(1.0f, d.r * 0.28f), C_WHITE, 200);  // highlight
    blend(d.x + d.r * 0.4f, d.y + d.r * 0.6f, rgb(220, 235, 255), 120);
  }

  // shooting star on clear nights
  if (fxKind == K_CLEAR && !fxDay) {
    if (shootX < 0 && ms > nextShoot) {
      shootX = frand(W * 0.3f, W);
      shootY = frand(50, 140);
      nextShoot = ms + (uint32_t)frand(9000, 25000);
    }
    if (shootX >= 0) {
      shootX -= 14 * k;
      shootY += 5 * k;
      streak(shootX, shootY, -50, 18, C_WHITE, 220, 1);
      if (shootX < -60 || shootY > H) shootX = -1;
    }
  }

  // lightning: a bright flash that fades, with a flicker
  if (fxKind == K_STORM) {
    if (ms > nextFlash) {
      // how close: a near strike flashes brighter and its thunder is louder. With sound, the thunder
      // starts now and the flash comes at its clap (below); without, it flashes now
      float near = (esp_random() % 1000) / 1000.0f;
      nextFlash = ms + 4000 + esp_random() % 11000;
      if (audio::ok && !audio::quiet) {
        audio::thunderNear = near;
        audio::thunderReq++;
      } else {
        flash = 0.55f + 0.45f * near;
      }
    }
    static int flashSeen = 0;
    if (audio::flashReq != flashSeen && (long)(millis() - audio::flashAt) >= 0) {
      flashSeen = audio::flashReq;
      flash = 0.55f + 0.45f * audio::flashNear;
    }
    if (flash > 0.02f) {
      uint32_t a = 150 * flash;
      uint16_t fc = rgb(210, 215, 255);
      for (size_t i = 0; i < (size_t)W * H; i++) fb[i] = mix(fb[i], fc, a);
      fullDirty[dirty == dirtyMap[0] ? 0 : 1] = true;
      flash *= powf(0.78f, k);
      if (flash < 0.3f && flash > 0.25f && (esp_random() & 1)) flash = 0.7f;  // a flicker
    }
  }
}

// ---- screen ------------------------------------------------------------------------------
// an anti-aliased line `r` px either side of its centre line
void lineAA(float x0, float y0, float x1, float y1, float r, uint16_t c, uint8_t alpha) {
  float vx = x1 - x0, vy = y1 - y0, ll = vx * vx + vy * vy;
  for (int y = (int)min(y0, y1) - 2; y <= (int)max(y0, y1) + 2; y++)
    for (int x = (int)min(x0, x1) - 2; x <= (int)max(x0, x1) + 2; x++) {
      float fx = x + 0.5f, fy = y + 0.5f, t = constrain(((fx - x0) * vx + (fy - y0) * vy) / ll, 0.0f, 1.0f);
      float dx = fx - (x0 + vx * t), dy = fy - (y0 + vy * t);
      float cov = constrain(r + 0.5f - sqrtf(dx * dx + dy * dy), 0.0f, 1.0f);
      if (cov > 0) blend(x, y, c, (uint32_t)(cov * alpha));
    }
}

// a speaker with 1-3 sound waves for the volume, or an X when it's off
void drawSpeaker(int right, int baseline, bool on, int level) {
  int x0 = right - 22, cy = baseline - 9;
  // box and cone
  for (int y = cy - 3; y <= cy + 3; y++)
    for (int x = x0; x < x0 + 4; x++) blend(x, y, C_WHITE, 255);
  for (int x = x0 + 4; x < x0 + 10; x++) {
    float h = 3 + (x - (x0 + 4)) * 1.1f;
    for (int y = (int)(cy - h); y <= (int)(cy + h); y++) {
      float e = min(h + 0.5f - fabsf(y - cy), 1.0f);
      if (e > 0) blend(x, y, C_WHITE, (uint32_t)(e * 255));
    }
  }
  if (!on) {
    float cx = x0 + 17, r = 3.5f;
    lineAA(cx - r, cy - r, cx + r, cy + r, 1.1f, C_WHITE, 255);
    lineAA(cx - r, cy + r, cx + r, cy - r, 1.1f, C_WHITE, 255);
    return;
  }
  // waves: arcs to the right of the cone, lit up to the level, like the Wi-Fi bars
  for (int w = 0; w < 3; w++) {
    float R = 5 + w * 4.2f, ax = x0 + 8;
    for (int y = (int)(cy - R - 1); y <= (int)(cy + R + 1); y++)
      for (int x = (int)ax; x <= (int)(ax + R + 1); x++) {
        float dx = x + 0.5f - ax, dy = y + 0.5f - cy, d = sqrtf(dx * dx + dy * dy);
        if (dx <= 0 || fabsf(dy) > dx * 1.1f) continue;  // a 95 degree wedge
        float cov = constrain(1.3f - fabsf(d - R), 0.0f, 1.0f);
        if (cov > 0) blend(x, y, C_WHITE, (uint32_t)(cov * (w <= level ? 255 : 70)));
      }
  }
}

// four signal bars: 0-4 lit; WIFI_SEEK + n: connecting, n lit; WIFI_X: dim with an X
void drawWifiBars(int right, int baseline, int bars) {
  int lit = bars >= WIFI_SEEK ? bars - WIFI_SEEK : bars == WIFI_X ? 0 : bars;
  for (int i = 0; i < 4; i++) {
    int h = 6 + i * 4, x = right - (4 - i) * 7 + 2;
    for (int y = baseline - h; y < baseline; y++)
      for (int xx = x; xx < x + 4; xx++) blend(xx, y, C_WHITE, i < lit ? 255 : 70);
  }
  if (bars == WIFI_X) {  // a small X over the short bars
    float cx = right - 20, cy = baseline - 5, r = 4.5f;
    for (int pass = 0; pass < 2; pass++) {
      float o = pass ? 0 : 1, w = pass ? 1.1f : 2.2f;
      uint16_t c = pass ? rgb(255, 120, 110) : 0;
      lineAA(cx - r + o, cy - r + o, cx + r + o, cy + r + o, w, c, pass ? 255 : 150);
      lineAA(cx - r + o, cy + r + o, cx + r + o, cy - r + o, w, c, pass ? 255 : 150);
    }
  }
}

int drawTemp(const AAFont &f, float t, int x, int baseline, uint16_t c, Align a) {
  char b[12];
  if (isnan(t)) strcpy(b, "--");
  else snprintf(b, sizeof b, "%d°", (int)lroundf(t));
  return drawTextS(f, b, x, baseline, c, a);
}

// demo mode, until the settings page is opened: a screen of its own saying how to reach the settings page, in big
// type (the weather previews show once a phone is on it)
void drawSettingsScreen() {
  static uint32_t last = 0;
  if (millis() - last < 250) {  // it doesn't move: a few frames a second is plenty
    delay(5);
    return;
  }
  last = millis();
  audio::quiet = true;  // (the demo chime still plays)
  const uint16_t page = rgb(10, 17, 30), dim = rgb(150, 165, 190), acc = rgb(96, 165, 250);
  const int cx = W / 2;
  for (size_t i = 0, n = (size_t)W * H; i < n; i++) fb[i] = page;
  fullDirty[0] = fullDirty[1] = true;  // the weather redrawn whole after this
  // the network, the password and the address all big (smaller only if one is too wide, like a long password)
  auto big = [&](const char *t, int baseline, uint16_t c) {
    if (textWidth(fCode, t) <= W - 24) drawText(fCode, t, cx, baseline, c, CENTER);
    else drawText(fHead, t, cx, baseline - 6, c, CENTER);
  };
  const int y = 10, h = H - 20;
  drawText(fBody, "Join the Wi-Fi network", cx, y + 30, dim, CENTER);
  big(PORTAL_SSID, y + 82, acc);
  // one typed on the page isn't shown: a USB flash replaces it with a new one of the board's own (flashCheck)
  drawText(fBody, !apPass[0] ? "with no password" : apPassMade ? "Password" : "Password hidden: re-flash to reset", cx, y + 126,
           dim, CENTER);
  if (apPass[0]) big(apPassMade ? apPass : "-", y + 178, C_WHITE);
  drawText(fBody, "then open", cx, apPass[0] ? y + 222 : y + 180, dim, CENTER);
  big("192.168.4.1", apPass[0] ? y + 274 : y + 232, acc);
  drawText(fBody, "Tap to close", cx, y + h - 8, rgb(100, 115, 140), CENTER);
  present();
}

void drawForeground(const Weather &w, int code, bool day, const struct tm &lt, int bars) {
  memset(fgA, 0, (size_t)W * H);
  fgMode = true;
  // top bar: weekday + time left, Wi-Fi bars right
  char buf[40];
  if (updater::state == updater::INSTALLING || updater::state == updater::DONE) {
    if (updater::state == updater::DONE) snprintf(buf, sizeof buf, "Updated: restarting");
    else snprintf(buf, sizeof buf, "Updating... %d%%", (int)updater::progress);
    drawTextS(fTop, buf, LEFT_X, 50, C_WHITE);
  } else if (timeValid()) {
    char wd[4];
    strftime(wd, sizeof wd, "%a", &lt);
    int h12 = lt.tm_hour % 12;
    snprintf(buf, sizeof buf, "%s  %d:%02d%s", wd, h12 ? h12 : 12, lt.tm_min, lt.tm_hour >= 12 ? "pm" : "am");
    drawTextS(fTop, buf, LEFT_X, 50, C_WHITE);
  } else {
  }
  drawWifiBars(RIGHT_X, 49, bars);
  if (audio::ok) drawSpeaker(RIGHT_X - 36, 49, cfg.sound, cfg.volume);

  // left: icon with the conditions and the next change under it; right: the temperature
  // until the first forecast arrives only the top bar is shown, over the cycling effects
  bool preview = previewCode != -2;
  if (previewCode == CODE_BLANK) {  // demo mode's "None": just the sky, as before anything has loaded
    fgMode = false;
    return;
  }
  if (!w.ok && !preview) {  // loading: say what it's doing, in the middle
    char l1[40], l2[48];
    const char *a = "", *b = "";
    bool busy = true;
    switch (previewLoad >= 0 ? previewLoad : !cfg.ssid[0] ? NS_JOIN_FAILED : netState) {  // (none saved: say how to set it up)
      case NS_NO_SSID: a = "Wi-Fi network not found"; b = cfg.ssid; busy = false; break;
      case NS_JOIN_FAILED:
        a = cfg.ssid[0] ? "Couldn't join Wi-Fi" : "No Wi-Fi saved";
        b = cfg.ssid[0] ? "Hold the screen 3 s for settings" : "Hold the screen 3 s to set it up";
        busy = false;
        break;
      case NS_TIME: a = "Getting the time"; b = "From internet time servers"; break;
      case NS_FETCH: a = "Getting the forecast"; b = "From Open-Meteo"; break;
      case NS_FETCH_FAILED: a = "Forecast didn't load"; b = "Trying again in a minute"; busy = false; break;
      default: a = "Connecting to Wi-Fi"; b = cfg.ssid; break;
    }
    int dots = busy ? (millis() / 500) % 4 : 0;  // animated while it's working
    snprintf(l1, sizeof l1, "%s%.*s", a, dots, "...");
    strlcpy(l2, b, sizeof l2);
    int x = W / 2 - textWidth(fCond, a) / 2;  // centred on the text without the dots, so it doesn't jump
    drawTextS(fCond, l1, x, 168, C_WHITE);
    drawTextS(fSub, l2, W / 2, 200, rgb(222, 230, 245), CENTER);
    fgMode = false;
    return;
  }
  drawIconAt(ICON_IMGS[code >= 0 ? iconFor(code, day) : ICON_NOT_AVAILABLE], LEFT_X, ICON_Y);
  drawTemp(fTemp, w.ok ? w.now : 18, RIGHT_X + 7, 176, C_WHITE, RIGHT);  // +7: the degree ring lines up with the Wi-Fi bars
  drawTextS(fCond, describe(code), LEFT_X, 194, C_WHITE);
  // the next change, then the wind: "Clear skies from 1am. [wind] 23 km/h ↘", the arrow pointing the way
  // it blows; the unit, then the wind, are left out if the line would be too wide
  const uint16_t subC = rgb(222, 230, 245);
  char head[48];
  snprintf(head, sizeof head, "%s.", w.change);
  int hx = LEFT_X + drawTextS(fSub, head, LEFT_X, 221, subC);
  if (!isnan(w.wind)) {
    const int GAP = 5, AW = 16, cy = 221 - 8;  // arrow box; middle of the lowercase letters
    int sp = (int)lroundf(w.wind);
    bool calm = sp < 1, arrow = !calm && !isnan(w.windDir);
    char full[24], bare[12];
    if (calm) snprintf(full, sizeof full, "calm"), strlcpy(bare, full, sizeof bare);
    else snprintf(full, sizeof full, "%d %s", sp, windLabel()), snprintf(bare, sizeof bare, "%d", sp);
    int lead = GAP + WIND_IMG.w + 4, room = RIGHT_X - hx;
    // the speed and unit come first; if it's too long, the arrow goes, then the unit
    int wf = lead + textWidth(fSub, full), wb = lead + textWidth(fSub, bare), tail = GAP + AW;
    const char *txt = nullptr;
    if (wf + (arrow ? tail : 0) <= room) txt = full;
    else if (wf <= room) txt = full, arrow = false;
    else if (wb <= room) txt = bare, arrow = false;
    if (txt) {
      drawIconTint(WIND_IMG, hx + GAP + 1, cy + 2, 0, 110);  // soft shadow, like the text's
      drawIconTint(WIND_IMG, hx + GAP, cy, subC, 255);
      int ax = hx + lead + drawTextS(fSub, txt, hx + lead, 221, subC) + GAP;
      if (arrow) {
        float to = (w.windDir + 180) * DEG_TO_RAD;  // forecasts give where it blows from
        drawArrow(ax + AW / 2.0f + 1, cy + 2, to, AW, 0, 110);
        drawArrow(ax + AW / 2.0f, cy, to, AW, subC, 255);
      }
    }
  }

  // bottom band: overnight low left of the divider, the next day's high right of it;
  // small icon on the left edge with the temperature just after it
  const uint16_t cool = rgb(160, 205, 255), warm = rgb(255, 200, 130);
  const int GAP = 12;  // between the small icon and its temperature
  for (int i = 0; i < 2; i++) {
    int x0 = i == 0 ? LEFT_X : HALF + PAD;
    drawText(fLabel, i == 0 ? "Tonight's Low" : (w.ok && w.highIsToday ? "Today's High" : "Tomorrow's High"), x0, BAND_TOP + 37,
             i == 0 ? cool : warm);
    int c = i == 0 ? w.lowCode : w.highCode;
    int tx = x0;
    if (w.ok && c >= 0) {
      const IconImg &ic = SMALL_IMGS[iconFor(c, i == 1)];
      drawIconAt(ic, x0, BAND_TOP + 81);
      tx += ic.w + GAP;
    }
    drawTemp(fValue, w.ok ? (i == 0 ? w.low : w.high) : NAN, tx, H - 25, C_WHITE, LEFT);
  }
  fgMode = false;
}

// 0 night, 1 day, 2 dusk (the last DUSK_S before sunset), from the forecast's sunrise and sunset times
static const int DUSK_S = 90 * 60;
int dayPhase(const Weather &w, time_t now) {
  if (!w.nSun) return w.isDay ? 1 : 0;
  for (int i = 0; i < w.nSun; i++)
    if (now >= w.rise[i] && now < w.set[i]) return now >= w.set[i] - DUSK_S ? 2 : 1;
  return 0;
}

// serial "W" previews: sample temperatures, overnight/tomorrow and a next-change line that suit the
// previewed weather, so each preview looks like a real forecast; phase previews also pick a fitting time
void previewSample(Weather &w, struct tm &lt, int code, int phase) {
  struct S { int code; float now, low, high; int lowCode, highCode; const char *change; float wind; };
  static const S SAMPLES[] = {
      {0, 24, 11, 26, 0, 1, "Clear until tomorrow", 8},     {1, 22, 10, 23, 1, 2, "Cloud from 3am", 10},
      {2, 19, 9, 21, 2, 1, "Clearing overnight", 14},           {3, 15, 9, 17, 3, 61, "Rain from 3am", 18},
      {45, 9, 5, 16, 45, 1, "Clearing by noon", 4},         {48, 7, 3, 14, 45, 0, "Clearing at noon", 3},
      {51, 13, 9, 16, 3, 2, "Easing at 3pm", 16},            {53, 13, 9, 15, 61, 3, "Rain from 7pm", 18},
      {55, 12, 8, 14, 61, 3, "Easing at 6pm", 20},           {61, 14, 10, 17, 3, 2, "Easing at 4pm", 20},
      {63, 12, 8, 15, 63, 80, "Easing at 4am", 26},        {65, 11, 8, 13, 63, 61, "Easing at 2am", 34},
      {71, 2, -3, 4, 71, 3, "Snow until 9pm", 14},           {73, 1, -4, 3, 73, 71, "Snow until 3am", 18},
      {75, -1, -6, 1, 75, 73, "Heavy snow until 6am", 28},   {80, 16, 10, 18, 80, 2, "Clearing at 6pm", 22},
      {81, 15, 9, 17, 81, 80, "Showers until 8pm", 26},      {82, 14, 9, 16, 80, 2, "Clearing at 7pm", 32},
      {95, 21, 14, 24, 95, 80, "Storms until midnight", 38}, {96, 20, 13, 22, 95, 81, "Storms until 11pm", 40},
  };
  const S *m = &SAMPLES[0];
  for (const S &x : SAMPLES)
    if (x.code == code) m = &x;
  w.ok = true;
  w.now = m->now - (phase == 0 ? 5 : phase == 2 ? 2 : 0);  // cooler at night and dusk
  w.low = m->low;
  w.high = m->high;
  if (cfg.fahrenheit)
    for (float *t : {&w.now, &w.low, &w.high}) *t = *t * 1.8f + 32;
  w.wind = m->wind * windPerKmh();
  w.windDir = 300 - code * 7 % 120;  // westerly to north-westerly
  w.lowCode = m->lowCode;
  w.highCode = m->highCode;
  w.highIsToday = false;
  strlcpy(w.change, m->change, sizeof w.change);
  if (previewDay >= 0) {  // a time that fits the previewed phase
    static const int HM[3][2] = {{22, 40}, {11, 25}, {19, 48}};
    lt.tm_hour = HM[phase][0];
    lt.tm_min = HM[phase][1];
  }
}

// clear days: shafts of light coming down from the top right and slanting down to the left, crisp-edged,
// overlapping (their light adds up), slowly drifting and brightening, gone by halfway down the screen.
// They're drawn into `base` (sky + shafts, then the icons and text on top), a quarter of the columns
// each frame, so they cost little and stay behind everything else.
static const int RAY_H = H / 2;                       // faded to nothing by here
static const int MAX_FOG = 12;                        // fog bands
static const float RAY_SLOPE = 0.62f;                 // px to the left per px down
static const int RAY_SPAN = (W + (int)(RAY_SLOPE * RAY_H) + 2) * 4;  // a quarter-pixel profile along the top (and past it)
// Slow layers that sit behind the icons and text are drawn into `base` (sky + layers, then the
// foreground on top), a quarter of the columns each frame: the light shafts, and fog.
// rays: shaft strength, 256 = full, 0 = none
void layersIntoBase(uint32_t ms, bool dusk, uint32_t strength, bool fog) {
  // each shaft: where it meets the top edge, width, strength, and how it drifts
  struct Shaft { float x, w, a, sp, ph; };
  // where each meets the top edge: all in the top right, so they all start at the top and end at the same height
  static const Shaft SH[] = {  // wide, faint and overlapping: their light adds up where they cross
      {285, 95, 30, 0.21f, 0.0f}, {315, 80, 26, 0.27f, 1.7f}, {345, 115, 24, 0.17f, 3.1f}, {372, 75, 30, 0.23f, 4.4f},
      {398, 110, 24, 0.19f, 2.2f}, {420, 90, 28, 0.25f, 5.3f}, {438, 70, 26, 0.29f, 0.9f},
  };
  static uint8_t prof[RAY_SPAN], depth[RAY_H];
  static int16_t off[RAY_H];
  static int part = 0;
  static uint16_t col[H];
  float t = ms / 1000.0f;
  const bool rays = strength > 0;
  static uint16_t acc[RAY_SPAN];
  memset(acc, 0, sizeof acc);
  const int NSH = rays ? sizeof SH / sizeof SH[0] : 0;
  for (int i = 0; i < NSH; i++) {
    const Shaft &k = SH[i];
    float c = (k.x + 22 * sinf(t * k.sp * 0.6f + k.ph)) * 4;               // drifts slowly back and forth
    float hw = k.w * (0.95f + 0.35f * sinf(t * k.sp * 0.8f + k.ph * 2)) * 2;  // half width: slowly widens and narrows
    // each fades out and back in over 40 s, their turns spread evenly so five or six are always showing
    float fade = constrain(0.75f + 0.6f * sinf(t * (2 * PI / 40) + i * (2 * PI * 4 / NSH)), 0.0f, 1.0f);
    float a = k.a * fade * fade * (3 - 2 * fade);
    int u0 = max(0, (int)(c - hw - 4)), u1 = min(RAY_SPAN - 1, (int)(c + hw + 4));
    for (int u = u0; u <= u1; u++) {
      float cov = constrain((hw - fabsf(u - c)) / 4 + 0.5f, 0.0f, 1.0f);  // crisp: a one-pixel edge
      acc[u] += (uint16_t)(cov * a);
    }
  }
  for (int u = 0; u < RAY_SPAN; u++) prof[u] = min<uint16_t>(acc[u], 255);
  for (int y = 0; y < RAY_H; y++) {
    float f = 1 - (float)y / RAY_H;
    depth[y] = (uint8_t)(powf(f, 1.3f) * 255);                             // fades smoothly to nothing
    off[y] = (int16_t)lroundf(RAY_SLOPE * y * 4);
  }
  const uint16_t rc = dusk ? rgb(255, 204, 150) : rgb(240, 250, 255);
  const uint32_t gain = (dusk ? 256 : 360) * strength >> 8;  // a little stronger against the bright day sky
  // fog bands: a soft bell top to bottom, long soft ends
  const uint16_t fogC = dusk ? rgb(226, 204, 198) : rgb(210, 214, 220);
  static uint8_t fprof[MAX_FOG][128];
  static int fy0[MAX_FOG], fh[MAX_FOG];
  int nf = fog ? min(nParts, MAX_FOG) : 0;
  for (int b = 0; b < nf; b++) {
    const Particle &p = parts[b];
    int y0 = max(0, (int)(p.y - p.vy / 2)), y1 = min(H, (int)(p.y + p.vy / 2));
    fy0[b] = y0;
    fh[b] = max(0, min(y1 - y0, 128));
    for (int j = 0; j < fh[b]; j++) {
      float v = (y0 + j - p.y) / (p.vy / 2);
      float u = max(0.0f, 1 - v * v);
      fprof[b][j] = p.alpha * u * u;
    }
  }
  const int yEnd = fog ? H : RAY_H;
  for (int x = part * W / 4; x < (part + 1) * W / 4; x++) {  // one contiguous quarter: only its tiles get copied
    uint16_t *b = px(base, x, 0), *fc = px(fgC, x, 0);
    const uint8_t *fa = fgA + (b - base);
    memcpy(col, px(sky, x, 0), yEnd * 2);
    if (rays)
      for (int y = 0; y < RAY_H; y++) {
        uint32_t a = min<uint32_t>((prof[x * 4 + off[y]] * depth[y] * gain) >> 16, 255);  // from the shafts' point on the top edge
        if (a) col[y] = mix(col[y], rc, a);
      }
    for (int f = 0; f < nf; f++) {
      const Particle &p = parts[f];
      if (x < p.x || x >= p.x + p.size || !fh[f]) continue;
      float e = min(x - p.x, p.x + p.size - x) / (p.size * 0.45f);
      uint32_t em = e >= 1 ? 256 : (uint32_t)(e * e * (3 - 2 * e) * 256);
      for (int j = 0, y = fy0[f]; j < fh[f]; j++, y++) {
        int al = (int)((fprof[f][j] * em) >> 8);
        if (!al) continue;
        al += (BAYER[y & 3][x & 3] >> 1) - 4;  // dither: blends step in 8s, which showed as rings
        if (al > 0) col[y] = mix(col[y], fogC, al);
      }
    }
    for (int y = 0; y < yEnd; y++) {
      uint8_t A = fa[y];
      b[y] = !A ? col[y] : A == 255 ? fc[y] : mix(col[y], fc[y], A);
    }
    for (int k = 0; k < 2; k++)
      for (int ty = 0; ty <= (yEnd - 1) / TS; ty++) dirtyMap[k][ty * TILES_X + x / TS] = 1;
  }
  part = (part + 1) & 3;
}

Kind shownKind = K_NONE;
bool shownDay = true, shownDusk = false, shownLoading = false;
bool skyDirty = true;

uint32_t tCopy = 0, tFx = 0, tComp = 0, tWait = 0;  // profiling, microseconds

static float rayS = 0;  // the light shafts' strength, easing to where it's going

void drawScreen() {
  if (demoMode && !portal::pageOpened) {  // until the page is opened: the settings screen, with no demo behind it
    drawSettingsScreen();
    return;
  }
  time_t now = time(nullptr);
  struct tm lt;
  localtime_r(&now, &lt);
  Weather w;
  xSemaphoreTake(weatherLock, portMAX_DELAY);
  w = weather;
  xSemaphoreGive(weatherLock);
  if (previewLoad >= 0) w.ok = false;  // loading screen preview
  // no forecast yet: cycle through the effects (clear, partly cloudy, cloudy, fog, drizzle, rain, snow, storm)
  static const int CYCLE[] = {0, 2, 3, 45, 53, 63, 75, 95};
  const bool blank = previewCode == CODE_BLANK;
  bool loading = (!w.ok && previewCode == -2) || blank;
  int code = blank ? CYCLE[0] : previewCode != -2 ? previewCode : w.ok ? w.code : CYCLE[(millis() / 6000) % 8];
  int phase = previewDay >= 0       ? previewDay
              : w.ok                ? dayPhase(w, now)
              : !timeValid()        ? 1
              : lt.tm_hour >= NIGHT_END && lt.tm_hour < 20 ? 1 : 0;
  bool day = phase != 0, dusk = phase == 2;
  if (previewCode != -2 && !blank) previewSample(w, lt, code, phase);
  Kind kind = kindOf(code);
  setWind(w);
  fxDusk = dusk;
  bool newBase = false;
  const size_t n = (size_t)W * H;
  static bool fading = false;
  static uint32_t fadeStart = 0;
  static bool building = false;
  static bool fadeStartFlag = false;
  if (kind != shownKind || day != shownDay || dusk != shownDusk || loading != shownLoading || skyDirty) {
    if (shownKind == K_NONE) {  // start-up: all at once
      buildSky(kind, day, dusk, loading);
      newBase = true;
    } else {  // build the new one a piece a frame, then cross-fade to it from whatever is showing
      fading = false;
      building = true;
      startSky(kind, day, dusk, loading);
    }
    shownKind = kind;
    shownDay = day;
    shownDusk = dusk;
    shownLoading = loading;
    skyDirty = false;
  }
  if (building && buildSkyStep(skyTo)) {
    building = false;
    fading = true;
    fadeStart = millis();
    fadeStartFlag = true;
  }
  // the fade is a dissolve: each pixel turns to the new sky at its own moment, in the order of an
  // 8x8 dither pattern, so each of its 64 steps changes one pixel in 64 (cheap: blending the whole
  // screen every frame is too slow here). It looks like a smooth fade at this pixel size
  static const uint8_t B8[8][8] = {{0, 32, 8, 40, 2, 34, 10, 42},  {48, 16, 56, 24, 50, 18, 58, 26},
                                   {12, 44, 4, 36, 14, 46, 6, 38},  {60, 28, 52, 20, 62, 30, 54, 22},
                                   {3, 35, 11, 43, 1, 33, 9, 41},   {51, 19, 59, 27, 49, 17, 57, 25},
                                   {15, 47, 7, 39, 13, 45, 5, 37},  {63, 31, 55, 23, 61, 29, 53, 21}};
  static int fadeDone = 0;  // steps done
  int fadeTo = fadeDone;
  if (fading) {
    uint32_t t = millis() - fadeStart;
    float e = min(1.0f, (float)t / SKY_FADE_MS);
    fadeTo = t >= SKY_FADE_MS ? 64 : (int)(e * e * (3 - 2 * e) * 64);  // eased
  }
  setEffect(kind, intensity(code), day);

  // sound to match: rain by how heavy, wind when it's windy; silent on the loading screen and at night
  {
    int in = intensity(code);
    float rainLv = kind == K_DRIZZLE ? 0.12f + 0.08f * in : kind == K_RAIN ? 0.35f + 0.17f * in : kind == K_STORM ? 0.9f : 0;
    float kmh = isnan(w.wind) ? 0 : w.wind / windPerKmh();
    audio::wantRain = rainLv;
    audio::wantWind = constrain((kmh - 15) / 40, 0.0f, 1.0f);
    bool updating = updater::state == updater::INSTALLING || updater::state == updater::DONE;
    audio::quiet = !cfg.sound || loading || updating || asleep || (!cfg.soundWhenDim && dimNow > 0);  // (dark when left alone: always quiet)
    if (audio::sampling()) {  // the settings page is playing one sound on its own
      audio::wantRain = audio::sampleRain >= 0 ? 0.2f + 0.25f * audio::sampleRain : 0;  // where that loop is loudest
      audio::wantWind = audio::sampleWind ? 1 : 0;
    } else {
      audio::samplePlaying = -1;
    }
    static int chimedHour = -1;
    if (cfg.chime && timeValid() && lt.tm_min == 0 && lt.tm_hour != chimedHour && !audio::quiet) audio::chimeReq++;
    if (timeValid() && lt.tm_min == 0) chimedHour = lt.tm_hour;
  }

  // foreground: rebuilt only when something on it changes
  // Wi-Fi: signal bars; while connecting they fill in turn; an X if the network is missing or refused
  int ns = previewLoad >= 0 ? previewLoad : netState;
  bool offline = previewLoad >= 0 ? ns <= NS_JOIN_FAILED : !wifiUp;
  if (!cfg.ssid[0] && previewLoad < 0) ns = NS_JOIN_FAILED;  // no network saved: the X, not "connecting"
  int bars = !offline ? (wifiRssi > -55 ? 4 : wifiRssi > -65 ? 3 : wifiRssi > -75 ? 2 : 1)
             : ns == NS_NO_SSID || ns == NS_JOIN_FAILED ? WIFI_X
                                                        : WIFI_SEEK + (millis() / 350) % 5;
  uint32_t key = (uint32_t)(timeValid() ? lt.tm_hour * 60 + lt.tm_min : 9999) * 31 + bars * 7 + (uint32_t)w.at +
                 (uint32_t)code * 131 + day * 3 + wifiUp + (previewCode != -2) * 7919 +
                 (cfg.sound * 3 + cfg.volume + 1) * 15485863 + demoMode * 7 + (updater::state * 101 + updater::progress) * 7919 +
                 (w.ok ? 0 : (previewLoad >= 0 ? previewLoad : netState) * 104729 + (millis() / 500) % 4 * 1299709);  // loading text and its dots
  static uint32_t fgKey = 0xFFFFFFFF;
  if (key != fgKey) {
    fgKey = key;
    drawForeground(w, code, day, lt, bars);
    newBase = true;
  }
  if (newBase) {  // base = sky with the foreground on top
    for (size_t i = 0; i < n; i++) {
      uint8_t a = fgA[i];
      base[i] = !a ? sky[i] : a == 255 ? fgC[i] : mix(sky[i], fgC[i], a);
    }
    fullDirty[0] = fullDirty[1] = true;
  }
  if (fading) {
    if (fadeStartFlag) fadeDone = 0, fadeStartFlag = false;
    // the steps due by now: in each, one pixel of every 8x8 block takes the new sky (and, below what
    // the shafts and fog pass redraws itself, base gets it with the text and icons on top)
    int yb = kind == K_FOG ? H : rayS > 0.5f ? RAY_H : 0;
    for (; fadeDone < fadeTo; fadeDone++) {
      int bx = 0, by = 0;
      for (int k = 0; k < 64; k++)
        if (B8[k >> 3][k & 7] == fadeDone) by = k >> 3, bx = k & 7;
      for (int x = bx; x < W; x += 8) {
        size_t o = px(sky, x, 0) - sky;
        for (int y = by; y < H; y += 8) {
          uint16_t c = skyTo[o + y];
          sky[o + y] = c;
          if (y >= yb) {
            uint8_t a = fgA[o + y];
            base[o + y] = !a ? c : a == 255 ? fgC[o + y] : mix(c, fgC[o + y], a);
          }
        }
      }
      fullDirty[0] = fullDirty[1] = true;
    }
    if (fadeDone >= 64) fading = false;
  }

  // clear: full strength; partly cloudy: faint, behind the drifting clouds
  bool rays = (kind == K_CLEAR || kind == K_PARTLY) && day && !loading;
  // the shafts' strength eases to its new value over the sky's fade, so they fade in and out with it
  float rayTarget = rays ? (kind == K_CLEAR ? 256 : 100) : 0;
  static uint32_t lastMs = millis();
  uint32_t nowMs = millis();
  float step = 256.0f * (nowMs - lastMs) / SKY_FADE_MS;
  lastMs = nowMs;
  rayS = rayS < rayTarget ? min(rayTarget, rayS + step) : max(rayTarget, rayS - step);
  if (rayS > 0.5f || kind == K_FOG) {
    // normally a quarter of the columns a frame; when base has been rebuilt whole redo every quarter,
    // or the others would lose their shafts for a few frames (stripes)
    for (int q = 0; q < (newBase ? 4 : 1); q++) layersIntoBase(nowMs, dusk, (int)rayS, kind == K_FOG);
  }
  // start from base, restoring only what effects drew on last time this buffer was used
  uint32_t t0 = micros();
  int bi = fb == fbA ? 0 : 1;
  dirty = dirtyMap[bi];
  if (fullDirty[bi]) {
    memcpy(fb, base, n * 2);
    fullDirty[bi] = false;
  } else {
    for (int ty = 0; ty < TILES_Y; ty++)
      for (int tx = 0; tx < TILES_X; tx++) {
        if (!dirty[ty * TILES_X + tx]) continue;
        int y0 = ty * TS, rows = min(TS, H - y0);
        for (int x = tx * TS; x < min(W, tx * TS + TS); x++) memcpy(px(fb, x, y0), px(base, x, y0), rows * 2);
      }
  }
  memset(dirty, 0, TILES_X * TILES_Y);
  uint32_t t1 = micros();
  // every effect (clouds, fog, stars, rain, snow, splashes) goes behind the icons and text
  underMode = true;
  uint32_t t2 = micros();
  uint32_t t3 = micros();
  drawEffect();
  underMode = false;
  uint32_t t4 = micros();
  tCopy += t1 - t0;
  tFx += (t2 - t1) + (t4 - t3);
  tComp += t3 - t2;
  present();
  tWait += micros() - t4;
}

// ---- overnight mode + long-press wake ----------------------------------------------------
uint8_t touchAddr = 0;
int forceNight = -1;  // -1 auto, 0 off, 1 on (serial "M")
uint32_t wakeUntil = 0;

// how dim it should be in a night from start to end: ramps up over the first cfg.fadeMinutes and back
// down over the last, so the day either side is at full brightness
float nightLevel(time_t now, time_t start, time_t end) {
  if (now < start || now >= end) return 0;
  const float fade = cfg.fadeMinutes * 60.0f;
  if (fade <= 0) return 1;
  return min(1.0f, min((now - start) / fade, (end - now) / fade));
}

// local time today at hour h, plus `days` days (mktime keeps it right across daylight saving changes)
time_t atHour(const struct tm &today, int h, int days) {
  struct tm t = today;
  t.tm_hour = h;
  t.tm_min = t.tm_sec = 0;
  t.tm_mday += days;
  t.tm_isdst = -1;
  return mktime(&t);
}

// 0 = day brightness .. 1 = fully dimmed for the night
float dimLevel() {
  if (forceNight >= 0) return forceNight;
  if (cfg.dimMode == 0 || !timeValid()) return 0;
  time_t now = time(nullptr);
  if (cfg.dimMode == 2) {  // sunset to sunrise, from the forecast's times
    time_t rise[4], set[4];
    int n;
    xSemaphoreTake(weatherLock, portMAX_DELAY);
    n = weather.nSun;
    memcpy(rise, weather.rise, sizeof rise);
    memcpy(set, weather.set, sizeof set);
    xSemaphoreGive(weatherLock);
    if (n >= 2) {
      float d = 0;
      for (int i = 0; i + 1 < n; i++) d = max(d, nightLevel(now, set[i], rise[i + 1]));
      return d;
    }  // no forecast yet: use the hours
  }
  struct tm lt;
  localtime_r(&now, &lt);
  if (cfg.dimEnd > cfg.dimStart) return nightLevel(now, atHour(lt, cfg.dimStart, 0), atHour(lt, cfg.dimEnd, 0));
  // the night crosses midnight: the one that started yesterday, or the one starting today
  return max(nightLevel(now, atHour(lt, cfg.dimStart, -1), atHour(lt, cfg.dimEnd, 0)),
             nightLevel(now, atHour(lt, cfg.dimStart, 0), atHour(lt, cfg.dimEnd, 1)));
}

// The FT3168 now and then doesn't answer for a read or two (about 50 ms): a finger held on it then would
// count as lifted, ending a hold. So a read it doesn't answer keeps the last answer, for up to 300 ms.
// (The CST820 doesn't answer while asleep, which it only does when untouched.)
uint32_t simTouchUntil = 0;  // serial H<ms>: a finger on the screen until then (for testing taps and holds)

bool touched() {  // FT3168 and CST820 both report the number of touch points in register 0x02
  if (simTouchUntil && (long)(millis() - simTouchUntil) < 0) return true;
  simTouchUntil = 0;
  static bool last = false;
  static uint32_t answeredAt = 0;
  if (!touchAddr) return false;
  Wire.beginTransmission(touchAddr);
  Wire.write(0x02);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(touchAddr, (uint8_t)1) != 1)
    return last && millis() - answeredAt < 300;
  answeredAt = millis();
  uint8_t n = Wire.read() & 0x0F;
  last = n > 0 && n <= 2;  // it tracks up to 2 fingers: anything more is a bad read
  return last;
}

// sound on or off, and one of three volumes: a hold and a tap on the screen (or the settings page)
void setSound(bool on, int level) {
  bool was = cfg.sound;
  cfg.sound = on;
  cfg.volume = constrain(level, 0, 2);
  if (audio::ok) audio::setVolume(VOLUME_LEVELS[cfg.volume]);
  // a tone at the new volume: a blip, a rising pair at the loudest, a falling pair for off
  if (!cfg.sound) {
    if (was) audio::muteReq++;
  } else if (cfg.volume == 2) {
    audio::maxReq++;
  } else {
    audio::blipReq++;
  }
  saveSoon(4000);  // kept once the tapping stops: writing to flash stalls the screen briefly
  USBSerial.printf("sound: %s, volume %d\n", cfg.sound ? "on" : "off", cfg.volume + 1);
}

// after the settings page changes something: the clock's time zone, the volume, and (for a new place or
// units) a new forecast
void applySettings(bool forecastChanged) {
  setenv("TZ", cfg.tz, 1);
  tzset();
  if (audio::ok) audio::setVolume(VOLUME_LEVELS[cfg.volume]);
  if (forecastChanged) refetchWeather = true;
  USBSerial.printf("settings: %s (%s, %s), %s\n", cfg.place, cfg.lat, cfg.lon, cfg.tzName);
}

void pollTouch() {
  static uint32_t lastPoll = 0;
  if (millis() - lastPoll < 30) return;
  lastPoll = millis();
  static bool waking = false;
  bool down = touched();
  if (down) {
    if (!demoHold.down()) {
      // dimmed for the night: a touch only wakes it (so the sound isn't changed in the dark)
      // gone dark when left alone: the same
      bool wasAsleep = asleep || (sleepMin && !demoMode && millis() - lastTouchAt >= sleepMin * 30000UL);  // (or dimming)
      waking = wasAsleep || (dimNow > 0 && (long)(millis() - wakeUntil) > 0);
      asleep = false;
      if (waking && !wasAsleep) wakeUntil = millis() + WAKE_MS;
      if (waking) USBSerial.println("touch: awake");
    }
    lastTouchAt = millis();
  }
  ui32::Hold::Event ev = demoHold.update(down, !waking && !demoMode);
  static bool wasHolding = false;
  if (demoHold.holding() != wasHolding && (wasHolding = !wasHolding)) USBSerial.println("touch: holding (fading)");
  switch (ev) {
    case ui32::Hold::HELD:  // held 3 s: demo mode and its settings page
      demoMode = true;
      if (cfg.sound) audio::demoReq++;  // a rising chime (not with sound off): it says the hold worked
      USBSerial.println("demo mode");
      break;
    case ui32::Hold::LET_GO:
      if (waking) break;
      if (demoMode) {  // demo mode: a tap ends it (a restart, back to the forecast)
        USBSerial.println("touch: leaving demo mode");
        if (saveAt) saveAt = millis() | 1, saveIfDue();
        delay(100);
        ESP.restart();
      } else if (demoHold.heldMs() >= HOLD_MS) setSound(!cfg.sound, cfg.volume);  // a hold, let go before 3 s: sound off / on
      else setSound(true, cfg.sound ? (cfg.volume + 1) % 3 : cfg.volume);  // tap: next volume
      break;
    default:
      break;
  }
}

void updateMode() {
  static uint32_t at = 0;
  static bool first = true;
  static float d = 0;
  if (first || millis() - at >= 1000) {  // once a second is plenty for a 30 minute fade
    first = false;
    at = millis();
    d = dimLevel();
  }
  float level = (long)(millis() - wakeUntil) < 0 || demoMode ? 0 : d;  // a touch wakes it fully
  bool mono = cfg.mono && level >= 0.999f;
  static int shown = -1;
  int state = level <= 0 ? 0 : level >= 0.999f ? 2 : 1;
  if (state != shown) {
    shown = state;
    USBSerial.printf("mode: %s\n", state == 0 ? "day" : state == 1 ? "fading" : "night (dim)");
  }
  monoFrame = mono;
  dimNow = level;
  // fade along a curve that looks even to the eye: equal ratios, not equal steps
  float lo = max(1, (int)cfg.nightBright), hi = max(1, (int)cfg.dayBright);
  int b = constrain((int)lroundf(hi * powf(lo / hi, level)), 0, 255);
  // the demo mode hold: the screen dims to a fifth over the 3 s, so you know it's counting; demo mode is
  // then at full brightness
  if (demoMode) b = 255;
  else b = demoHold.fade(b);
  // left alone for sleepMin: dims to a fifth halfway through, then goes dark (not in demo mode)
  uint32_t idle = millis() - lastTouchAt, sleepMs = sleepMin * 60000UL;
  bool wasAsleep = asleep;
  asleep = sleepMs && !demoMode && idle >= sleepMs;
  if (asleep) b = 0;
  else if (sleepMs && !demoMode && idle >= sleepMs / 2) b = max(1, b / 5);
  if (asleep != wasAsleep) USBSerial.println(asleep ? "screen: dark (left alone)" : "screen: on");
  wantBrightness = b;
}

// ---- serial -----------------------------------------------------------------
void sendScreenshot() {
  xSemaphoreTake(bufferFree, portMAX_DELAY);  // fbOut now holds the last frame sent
  USBSerial.printf("SHOT %d %d\n", W, H);
  static uint16_t row[W];
  for (int y = 0; y < H; y++) {  // send in landscape order
    for (int x = 0; x < W; x++) row[x] = *px(fbOut, x, y);
    const uint8_t *p = (const uint8_t *)row;
    size_t left = sizeof row;
    while (left) {
      size_t n = USBSerial.write(p, left);
      if (!n) delay(1);
      p += n;
      left -= n;
    }
  }
  USBSerial.flush();
  xSemaphoreGive(bufferFree);
}

String line;
void pollSerial() {
  while (USBSerial.available()) {
    char c = USBSerial.read();
    if (c == '\n' || c == '\r') {
      if (line.length() > 1 && line[0] == 'T') {
        time_t e = (time_t)atoll(line.c_str() + 1);
        if (e > 1735689600) {
          setSystemTime(e);
          writeRtc(e);
          USBSerial.printf("OK %lld\n", (long long)rtcEpoch());
        } else {
          USBSerial.println("ERR bad time");
        }
      } else if (line.length() > 1 && line[0] == 'H') {  // H<ms>: touch the screen for that long (a tap, or a hold)
        simTouchUntil = (millis() + max(50L, line.substring(1).toInt())) | 1;
        USBSerial.printf("touch: simulated for %ld ms\n", line.substring(1).toInt());
      } else if (line == "?") {
        USBSerial.printf("NOW %lld RTC %lld WIFI %s %ddBm NTP %lld WEATHER %s code %d %s now %.1f low %.1f high %.1f wind %.0f from %.0f drift %.2f\n",
                         (long long)time(nullptr), (long long)rtcEpoch(), wifiUp ? "up" : "down", wifiRssi,
                         (long long)lastNtp, weather.ok ? "ok" : "none", weather.code, weather.isDay ? "day" : "night",
                         weather.now, weather.low, weather.high, weather.wind, weather.windDir, windMul);
      } else if (line.length() && line[0] == 'W') {
        previewCode = line.length() > 1 ? line.substring(1).toInt() : -2;
        USBSerial.printf("preview code %d\n", previewCode);
      } else if (line == "N" || line == "D" || line == "E" || line == "A") {
        previewDay = line == "A" ? -1 : line == "E" ? 2 : line == "D";
      } else if (line.length() > 1 && line[0] == 'J') {  // J<network><tab><password>: keep, and restart to join
        int tab = line.indexOf('\t');
        String ssid = tab < 0 ? line.substring(1) : line.substring(1, tab), pass = tab < 0 ? "" : line.substring(tab + 1);
        strlcpy(cfg.ssid, ssid.c_str(), sizeof cfg.ssid);
        strlcpy(cfg.pass, pass.c_str(), sizeof cfg.pass);
        store.putBytes("cfg", &cfg, sizeof cfg);
        USBSerial.printf("wifi saved: %s (restarting)\n", cfg.ssid);  // never the password
        USBSerial.flush();
        delay(200);
        ESP.restart();
      } else if (line == "P") {  // a new password for demo mode's network (the screen shows it)
        newApPass();
        if (portal::on) portal::restartApAt = millis() | 1;
        USBSerial.println("settings network: new password");
      } else if (line == "Z") {  // demo mode (and the settings page) without a touch at power-up
        demoMode = true;
        USBSerial.println("demo mode");
      } else if (line.length() > 1 && line[0] == 'U') {  // U<url>: install firmware from there (testing)
        updater::testUrl = line.substring(1);
        updater::wantInstall = true;
        USBSerial.println("update: installing from the given address");
      } else if (line.length() && line[0] == 'P') {  // P<n>: play sound n of the settings page's list; P: stop
        if (line.length() > 1) audio::playSample(line.substring(1).toInt());
        else audio::stopSample();
        USBSerial.printf("sound %s\n", line.c_str() + 1);
      } else if (line == "V") {  // check GitHub for a newer version, as the settings page does
        updater::wantCheck = true;
        USBSerial.println("update: checking");
      } else if (line == "X") {  // forget everything: a new board
        store.remove("cfg");
        store.remove("appass");
        USBSerial.println("settings cleared (restarting)");
        USBSerial.flush();
        delay(200);
        ESP.restart();
      } else if (line == "C") {
        audio::demoReq++;
        USBSerial.println("demo chime");
      } else if (line == "B") {
        audio::chimeReq++;
        USBSerial.println("chime");
      } else if (line.length() && line[0] == 'K') {  // K: a close strike; K<n>: thunder clip n
        audio::thunderNear = 1;
        if (line.length() > 1) audio::thunderPick = line.substring(1).toInt();
        audio::thunderReq++;
        USBSerial.printf("thunder %s\n", line.c_str() + 1);
      } else if (line.length() > 1 && line[0] == 'V') {
        if (audio::ok) audio::setVolume(line.substring(1).toInt());
        USBSerial.printf("volume %d\n", (int)line.substring(1).toInt());
      } else if (line.length() && line[0] == 'L') {
        previewLoad = line.length() > 1 ? line.substring(1).toInt() : -1;
        USBSerial.printf("loading preview %d\n", previewLoad);
      } else if (line == "M") {
        forceNight = forceNight == 1 ? 0 : 1;
        wakeUntil = 0;
        USBSerial.printf("overnight mode preview %s\n", forceNight ? "on" : "off");
      } else if (line == "S") {
        sendScreenshot();
      }
      line = "";
    } else if (line.length() < 110) {
      line += c;
    }
  }
}

bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

// at start-up: firmware flashed over USB (a new build, not an update over Wi-Fi, which starts "on trial" in
// updater.h) replaces a setup network password typed on the page with a new one of the board's own, which the
// screen shows. So a forgotten password needs only a re-flash, not a reset of every setting
void flashCheck() {
  char h[17] = "";
  esp_app_get_elf_sha256(h, sizeof h);
  if (store.getString("fwhash", "") == h) return;
  Preferences p;
  p.begin("w32fw", true);
  bool overWifi = p.getBool("trial", false);
  p.end();
  store.putString("fwhash", h);
  if (!overWifi && apPass[0] && !apPassMade) {
    newApPass();
    USBSerial.println("setup network: flashed over USB, so a new password of its own");
  }
}

void setup() {
  USBSerial.begin(115200);
  USBSerial.setTxTimeoutMs(0);  // never wait on USB output: with the port closed each print would stall the drawing
  updater::bootCheck();  // before anything that could crash
  loadSettings();
  flashCheck();
  // (no Wi-Fi saved yet: the screen says to hold it for the settings)
  setenv("TZ", cfg.tz, 1);
  tzset();

  bool rtcOk = rtc.begin(Wire, IIC_SDA, IIC_SCL);  // also starts Wire on the board's I2C pins
  time_t r = rtcOk ? rtcEpoch() : 0;
  if (r) setSystemTime(r);  // run from the RTC until NTP answers

  bool v2 = i2cPresent(TOUCH_CST820) && !i2cPresent(TOUCH_FT3168);
  touchAddr = v2 ? TOUCH_CST820 : TOUCH_FT3168;
  if (v2)
    display = new Arduino_CO5300(bus, GFX_NOT_DEFINED, 0, LCD_WIDTH, LCD_HEIGHT, 16, 0, 0, 0);
  else
    display = new Arduino_SH8601(bus, GFX_NOT_DEFINED, 0, LCD_WIDTH, LCD_HEIGHT);
  if (!display->begin(QSPI_HZ)) USBSerial.println("display init failed");
  display->fillScreen(0);
  display->setBrightness(cfg.dayBright);
  panelColOffset = v2 ? 16 : 0;
  if (!panelBegin()) USBSerial.println("panel sender init failed");

  size_t bytes = (size_t)W * H * 2;
  fb = (uint16_t *)heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM);
  fbOut = (uint16_t *)heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM);
  sky = (uint16_t *)heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM);
  fgC = (uint16_t *)heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM);
  fgA = (uint8_t *)heap_caps_aligned_alloc(16, bytes / 2, MALLOC_CAP_SPIRAM);
  base = (uint16_t *)heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM);
  skyTo = (uint16_t *)heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM);
  fbA = fb;
  if (!fb || !fbOut || !sky || !fgC || !fgA || !base || !skyTo) USBSerial.println("out of PSRAM for frame buffers");
  USBSerial.printf("weather32 v" FW_VERSION ": board %s, RTC %s\n", v2 ? "V2 (CO5300)" : "original (SH8601)", rtcOk ? "ok" : "MISSING");

  USBSerial.printf("audio: %s\n", audio::begin(VOLUME_LEVELS[cfg.volume]) ? "ok" : "codec not found");

  bufferFree = xSemaphoreCreateBinary();
  frameReady = xSemaphoreCreateBinary();
  xSemaphoreGive(bufferFree);
  xTaskCreatePinnedToCore(flushTask, "flush", 4096, nullptr, 3, nullptr, 0);

  sntp_set_time_sync_notification_cb(onNtpSync);
  configTzTime(cfg.tz, "pool.ntp.org", "time.google.com");  // re-syncs hourly

  weatherLock = xSemaphoreCreateMutex();
  // core 1, sharing time with the drawing loop: core 0 is kept busy sending frames
  xTaskCreatePinnedToCore(netTask, "net", 12288, nullptr, 1, nullptr, 1);
  updater::begin();
  USBSerial.printf("boot: ready at %lu ms\n", (unsigned long)millis());  // touches before this aren't seen
}

void loop() {
  pollSerial();
  if (ntpSynced) {  // keep the RTC in step with internet time
    ntpSynced = false;
    lastNtp = time(nullptr);
    writeRtc(lastNtp);
    USBSerial.printf("ntp: synced %lld\n", (long long)lastNtp);
  }
  pollTouch();
  saveIfDue();
  if (portal::restartAt && (long)(millis() - portal::restartAt) >= 0) {  // Wi-Fi set and joined: start afresh on it
    if (saveAt) saveAt = millis() | 1, saveIfDue();
    USBSerial.println("restarting (Wi-Fi set)");
    delay(100);
    ESP.restart();
  }
  updater::confirmWhenRunning();
  updateMode();
  if (demoMode) {  // next condition every few seconds
    static uint32_t stepAt = 0;
    static int step = -1;
    int pick = demoPick;
    // on Wi-Fi with a forecast: the real weather, as normal (the settings page is still there). The demo cycles only
    // without one, or shows the one picked on the settings page
    bool real = wifiUp && weather.ok;
    if (pick >= 0) {  // one chosen on the settings page
      step = pick;
      stepAt = millis();
    } else if (real) {
      step = -1;
    } else if (step < 0 || millis() - stepAt >= DEMO_STEP_MS) {
      step = (step + 1) % N_DEMO;
      stepAt = millis();
    }
    previewCode = step >= 0 ? DEMO[step][0] : -2;
    previewDay = step >= 0 ? DEMO[step][1] : -1;
  }

  uint32_t t0 = micros();
  drawScreen();  // every frame: the effects are always moving
  static uint32_t drawUs = 0, frames = 0;
  drawUs += micros() - t0;
  frames++;

  static uint32_t fpsAt = millis(), sentAt = 0, flushAt = 0;
  if (millis() - fpsAt >= 10000) {
    uint32_t n = framesSent - sentAt;
    float f = max(frames, (uint32_t)1) * 1000.0f;
    USBSerial.printf("fps: %.1f  (frame %.1f ms: restore %.1f, effects %.1f, (unused) %.1f, waiting %.1f; send %.1f ms)\n",
                     n * 1000.0f / (millis() - fpsAt), drawUs / f, tCopy / f, tFx / f, tComp / f, tWait / f,
                     (flushUsTotal - flushAt) / 1000.0f / max(n, (uint32_t)1));
    tCopy = tFx = tComp = tWait = 0;
    sentAt = framesSent;
    flushAt = flushUsTotal;
    drawUs = frames = 0;
    fpsAt = millis();
  }
}

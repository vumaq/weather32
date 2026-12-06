// Types used by weather32.ino. They live in a header so the Arduino build's
// auto-generated function prototypes can see them.
#pragma once
#include <time.h>
#include <math.h>
#include <stdint.h>

struct Weather {
  bool ok = false;
  float now = NAN;   // current temperature
  int code = -1;     // WMO weather code, current
  bool isDay = true;
  float low = NAN;   // overnight low, NIGHT_START..NIGHT_END
  float high = NAN;  // high for the day that night ends on
  bool highIsToday = false;
  int lowCode = -1;   // weather overnight
  int highCode = -1;  // weather for that day
  float wind = NAN;     // wind speed now, km/h
  float windDir = NAN;  // direction it blows from, degrees
  time_t rise[4] = {0}, set[4] = {0};  // sunrise and sunset for each forecast day
  int nSun = 0;
  char change[40] = "";  // next notable change, e.g. "Clearing at 5pm"
  time_t at = 0;
};

enum Kind { K_NONE, K_CLEAR, K_PARTLY, K_CLOUDY, K_FOG, K_DRIZZLE, K_RAIN, K_SNOW, K_STORM };

// one moving thing in an effect: rain streak, snowflake, star, fog band, cloud, mote
struct Particle {
  float x, y, vx, vy;
  float size;      // streak length / radius / band width
  float phase;     // twinkle / sway phase
  uint8_t layer;   // 0 far .. 2 near
  uint8_t alpha;
};

// a cloud rendered once into memory: coverage << 8 | shade, column by column; (cx, cy) is its centre
struct CloudSprite { uint16_t *px; int w, h, cx, cy; uint16_t top[440], bot[440]; };  // rows covered per column

// raindrop on the "glass"
struct Droplet {
  float x, y, r, vy;
  uint32_t slideAt;  // when it starts sliding (ms)
};

// little ring where a raindrop lands
struct Splash {
  float x, y;
  uint32_t born;
  bool live;
};

#include <ui32_font.h>  // (uiFramework32: text alignment)
using ui32::Align;
using ui32::LEFT;
using ui32::CENTER;
using ui32::RIGHT;

struct Sky { uint8_t t[3], b[3]; };  // gradient top / bottom colour
enum Group { G_FAIR, G_CLOUD, G_FOG, G_WET, G_SNOW };  // broad weather groups

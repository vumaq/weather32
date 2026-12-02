// weather32 settings. Change these to suit; Wi-Fi goes in secrets.h.
#pragma once

// ---- location -----------------------------------------------------------------------------
// where the forecast is for (decimal degrees, south and west negative)
#define LATITUDE "-43.5321"   // Christchurch, NZ
#define LONGITUDE "172.6362"
// local time for the clock and the day/night hours, as a POSIX TZ string
// (e.g. "AEST-10AEDT,M10.1.0,M4.1.0/3" Sydney, "PST8PDT,M3.2.0,M11.1.0" Los Angeles, "GMT0BST,M3.5.0/1,M10.5.0" London)
#define TIME_ZONE "NZST-12NZDT,M9.5.0,M4.1.0/3"

// ---- units --------------------------------------------------------------------------------
#define TEMP_UNIT "celsius"  // or "fahrenheit"
#define WIND_UNIT "kmh"      // or "mph", "ms" (m/s), "kn" (knots)

// ---- brightness ---------------------------------------------------------------------------
// Full DAY_BRIGHTNESS by day. At night it fades down to NIGHT_BRIGHTNESS over DIM_FADE_MINUTES (and goes
// black and white once fully dim, if NIGHT_MONO), then fades back up so it's fully bright again when the
// night ends. Brightness is 0-255.
#define DAY_BRIGHTNESS 255
#define NIGHT_BRIGHTNESS 18
#define DIM_MODE 1           // 0: never dims, always DAY_BRIGHTNESS; 1: between the hours below; 2: sunset to sunrise
#define DIM_START_HOUR 23    // 11pm: starts fading down
#define DIM_END_HOUR 5       // 5am: fully bright again
#define DIM_FADE_MINUTES 30  // how long dimming and brightening take
#define NIGHT_MONO 1         // 1: black and white when fully dim; 0: keep colour

// ---- sound --------------------------------------------------------------------------------
// Rain, wind and thunder that match the weather, made on the board (no sound files).
#define SOUND 1                 // 0: silent
#define VOLUME_LEVELS {35, 52, 70}  // the three volumes a tap cycles through (0-100); hold to turn sound off
#define DEFAULT_VOLUME 2        // 1-3: until it's first changed on the screen
#define SOUND_WHEN_DIM 0        // 0: silent while the screen is dimmed for the night; 1: keep playing
#define HOURLY_CHIME 0          // 1: two soft bell notes on the hour (not while dimmed, unless SOUND_WHEN_DIM)

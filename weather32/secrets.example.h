// Copy to secrets.h and fill in. secrets.h is ignored by git.
// The ESP32-S3 only connects to 2.4 GHz Wi-Fi.
#pragma once
static const char *WIFI_SSID = "your-network";
static const char *WIFI_PASS = "your-password";

// Forecast location (optional: leave these out for Christchurch, NZ)
#define LATITUDE "-43.5321"
#define LONGITUDE "172.6362"

// Units (optional: leave these out for Celsius and km/h)
#define TEMP_UNIT "celsius"  // or "fahrenheit"
#define WIND_UNIT "kmh"      // or "mph", "ms", "kn"

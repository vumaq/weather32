# weather32

Local weather at a glance on the **Waveshare ESP32-S3-Touch-AMOLED-1.8**.
https://www.printables.com/model/1355637-waveshare-esp32-s3-18inch-amoled-touch-display-3d

<table>
<tr><td align="center"><img src="docs/screenshots/day-clear.png" width="220" alt="Clear · day"><br><sub>Clear · day</sub></td><td align="center"><img src="docs/screenshots/day-partly-cloudy.png" width="220" alt="Partly cloudy · day"><br><sub>Partly cloudy · day</sub></td><td align="center"><img src="docs/screenshots/day-overcast.png" width="220" alt="Overcast · day"><br><sub>Overcast · day</sub></td><td align="center"><img src="docs/screenshots/day-fog.png" width="220" alt="Fog · day"><br><sub>Fog · day</sub></td></tr>
<tr><td align="center"><img src="docs/screenshots/day-drizzle.png" width="220" alt="Drizzle · day"><br><sub>Drizzle · day</sub></td><td align="center"><img src="docs/screenshots/day-rain.png" width="220" alt="Rain · day"><br><sub>Rain · day</sub></td><td align="center"><img src="docs/screenshots/day-snow.png" width="220" alt="Snow · day"><br><sub>Snow · day</sub></td><td align="center"><img src="docs/screenshots/day-thunderstorm.png" width="220" alt="Thunderstorm · day"><br><sub>Thunderstorm · day</sub></td></tr>
<tr><td align="center"><img src="docs/screenshots/dusk-clear.png" width="220" alt="Clear · dusk"><br><sub>Clear · dusk</sub></td><td align="center"><img src="docs/screenshots/dusk-partly-cloudy.png" width="220" alt="Partly cloudy · dusk"><br><sub>Partly cloudy · dusk</sub></td><td align="center"><img src="docs/screenshots/dusk-overcast.png" width="220" alt="Overcast · dusk"><br><sub>Overcast · dusk</sub></td><td align="center"><img src="docs/screenshots/dusk-rain.png" width="220" alt="Rain · dusk"><br><sub>Rain · dusk</sub></td></tr>
<tr><td align="center"><img src="docs/screenshots/night-clear.png" width="220" alt="Clear · night"><br><sub>Clear · night</sub></td><td align="center"><img src="docs/screenshots/night-partly-cloudy.png" width="220" alt="Partly cloudy · night"><br><sub>Partly cloudy · night</sub></td><td align="center"><img src="docs/screenshots/night-overcast.png" width="220" alt="Overcast · night"><br><sub>Overcast · night</sub></td><td align="center"><img src="docs/screenshots/night-fog.png" width="220" alt="Fog · night"><br><sub>Fog · night</sub></td></tr>
<tr><td align="center"><img src="docs/screenshots/night-heavy-rain.png" width="220" alt="Heavy rain · night"><br><sub>Heavy rain · night</sub></td><td align="center"><img src="docs/screenshots/night-heavy-snow.png" width="220" alt="Heavy snow · night"><br><sub>Heavy snow · night</sub></td><td align="center"><img src="docs/screenshots/night-thunderstorm.png" width="220" alt="Thunderstorm · night"><br><sub>Thunderstorm · night</sub></td><td align="center"><img src="docs/screenshots/dusk-snow.png" width="220" alt="Snow · dusk"><br><sub>Snow · dusk</sub></td></tr>
</table>

- **Now:** current temperature, conditions, the next notable change and the wind ("Clear skies from 1am." then a wind icon, "23 km/h" and an arrow pointing the way the wind blows)
- **Tonight's Low:** the lowest temperature between 10pm and 7am, with an icon for the night's weather
- **Tomorrow's High:** the high for the day after that night ("Today's High" between midnight and 7am), with its icon
- **Full-screen effects** over a sky that matches the weather: layered rain with splashes and drops,
  drizzle, snow with soft close-up flakes, lightning, drifting fog and shaded cumulus clouds, soft overlapping shafts of sunlight on clear days, twinkling stars and
  shooting stars. Clouds and fog drift with the wind (speed and east/west direction, taking the screen as facing north)
- **Dusk:** a warm evening sky for the 90 minutes before sunset, matched to the weather; night sky after sunset
- **While loading:** until the first forecast arrives it says what it's doing (joining Wi-Fi, getting the time, getting the
  forecast, or what went wrong), over a cycle of the weather effects; the Wi-Fi bars fill in turn while connecting, or show
  a red ✕ if the network isn't found or won't take the password
- **Sound** through the board's speaker: recorded rain, blended from light to heavy to match the forecast, and recorded
  thunder in storms (a different strike each time, with the screen flashing on its clap); a gusting wind when it's windy,
  and an optional hourly chime. Silent overnight while the screen is dimmed, unless set to keep playing
- **Top bar:** weekday and time on the left, the volume and Wi-Fi bars on the right; landscape layout
- [Meteocons](https://github.com/basmilius/weather-icons) icons and the [Inter](https://rsms.me/inter/) typeface, anti-aliased
- **Brightness:** full by day; at night it fades down over 30 minutes to a dim black and white, and fades back up so it's
  fully bright again by morning. By default the night is 11pm–5am; it can follow sunset and sunrise instead, or never dim
  (all set on the settings page). Touch the screen while it's dimmed to wake it fully for 2 minutes.
- **Touch:** tap to step through three volumes; hold for a second to turn the sound off or on. The speaker in the top bar
  shows which (an ✕ when off). Kept over a restart
- **Demo mode and settings:** touch the screen within 4 seconds of plugging it in (or start a new board, which has no
  Wi-Fi saved) and it steps through the weather and times of day, 8 seconds each, and opens its settings page: join the
  board's own Wi-Fi network `weather32` (no password) and the page opens, or go to http://192.168.4.1. The top bar says
  so in turn with DEMO MODE. Plug it in again without touching it to leave
- Smooth animation: double-buffered, drawing on one core while the other streams frames to the panel over DMA
  (about 50 fps with rain); only the parts the effects touched are redrawn each frame

Weather comes from [Open-Meteo](https://open-meteo.com/) (no API key), refreshed every 15 minutes.
Time comes from NTP and is kept in the board's PCF85063 RTC, so it's right after a restart even without Wi-Fi.
Works on the original board (SH8601 panel, FT3168 touch) and the V2 board (CO5300, CST820); it detects which one at start-up.

## Settings

Everything is set from the settings page in demo mode and kept on the board (in flash), so nothing needs compiling in:

- **Wi-Fi:** find nearby networks and enter the password (2.4 GHz networks only). The password is kept but never shown
  or sent back out; to change it, or to join the same network again, enter it again
- **Location:** search for a town (once the board is on Wi-Fi) and pick one; its latitude, longitude and time zone
  (with daylight saving) fill in. Or type the latitude and longitude
- **Units:** Celsius or Fahrenheit; km/h, mph, m/s or knots
- **Screen:** brightness by day; dimming at night between set hours, from sunset to sunrise, or never; how dim, how
  long it fades, and whether it goes black and white
- **Sound:** on or off, volume, keep playing at night, and the hourly chime

A new board starts at Christchurch, NZ, Celsius and km/h, dimming from 11pm to 5am, with no Wi-Fi.

## Build and flash

1. Install [arduino-cli](https://arduino.github.io/arduino-cli/) and the ESP32 core:
   ```sh
   arduino-cli config add board_manager.additional_urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
   arduino-cli core update-index && arduino-cli core install esp32:esp32
   arduino-cli lib install ArduinoJson "GFX Library for Arduino"
   ```
   (GFX Library 1.7.0 or newer; the older copy bundled with Waveshare's examples doesn't build with ESP32 core 3.x/4.x.)
2. SensorLib is included in `lib/` (see `lib/README.md`).
3. Compile and flash:
   ```sh
   arduino-cli compile --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB" \
     --libraries lib --build-path build weather32
   ```
   `weather32/zones.h` (time zones) is generated by `tools/make_zones.py`, and `weather32/icons.h` and
   `weather32/fonts.h` by `tools/make_assets.py` (needs Pillow, `rsvg-convert`
   and the Inter fonts); they're committed, so you only need it to change icons or text sizes.
   ```sh
   arduino-cli upload --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB" \
     -p /dev/ttyACM0 --input-dir build weather32
   ```
   On Linux your user needs to be in the `dialout` group to use the port.
4. It starts in demo mode: join the `weather32` Wi-Fi network from a phone and set it up (see Settings).

## USB serial commands (115200)

| Command | What it does |
|---|---|
| `?` | Status: time, RTC, Wi-Fi, weather |
| `T<unix seconds>` | Set the time (or run `./set-time.py`) |
| `W<code>` | Preview a weather code with sample temperatures and forecast: `W63` rain, `W53` drizzle, `W75` snow, `W95` storm, `W45` fog, `W2` partly cloudy, `W0` clear |
| `W` | Back to the real weather |
| `N` / `D` / `E` / `A` | Preview night / day / evening (dusk) / automatic |
| `L<n>` / `L` | Preview the loading screen message n (0 Wi-Fi, 1 network not found, 2 couldn't join, 3 time, 4 forecast, 5 forecast failed) / back to normal |
| `M` | Toggle the overnight dim black-and-white mode |
| `B` / `K` | Play the chime / a thunder rumble |
| `V<0-100>` | Set the volume until the next restart |
| `Z` | Demo mode and the settings page, without the touch at power-up |
| `J<network><tab><password>` | Save the Wi-Fi and restart |
| `X` | Forget all settings and restart, as a new board |
| `S` | Send a screenshot (`tools/screenshot.py out.png`) |

The frame rate and where the time goes are printed every 10 seconds (`fps: ...`).

If the board stops answering commands after the port is opened, reset it (e.g. `esptool --port /dev/ttyACM0 chip-id`)
and keep a reader on the port while you send them.

## Credits

Weather icons: [Meteocons](https://github.com/basmilius/weather-icons) v2.0.0 by Bas Milius, MIT License
(`assets/LICENSE-meteocons.txt`). Typeface: [Inter](https://rsms.me/inter/) by Rasmus Andersson, SIL Open Font
License 1.1 (`assets/LICENSE-inter.txt`). Pin definitions from Waveshare's examples.

Sounds (public domain, CC0; cut and compressed by `tools/make_sounds.py`): "rain long thunder" by WuxiaScrub and
"rain loopable" by Ylmir, both on [OpenGameArt](https://opengameart.org/content/rain-loopable), and "Rain and Thunder"
by [CluckFox](https://cluckfox.itch.io/rain-and-thunder).

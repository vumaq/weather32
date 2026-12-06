# weather32

Local weather at a glance on the **Waveshare ESP32-S3-Touch-AMOLED-1.8**, in a 3D-printed case
([on Printables](https://www.printables.com/model/1355637-waveshare-esp32-s3-18inch-amoled-touch-display-3d)).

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
  thunder in storms (close strikes with a crack, distant ones deeper; the rain steps back while it rolls, and the screen
  flashes on its clap); a soft gusting whoosh when it's windy,
  and an optional hourly chime. Silent overnight while the screen is dimmed, unless set to keep playing
- **Top bar:** weekday and time on the left, the volume and Wi-Fi bars on the right; landscape layout
- [Meteocons](https://github.com/basmilius/weather-icons) icons and the [Inter](https://rsms.me/inter/) typeface, anti-aliased
- **Brightness:** full by day; at night it fades down over 30 minutes to a dim black and white, and fades back up so it's
  fully bright again by morning. By default the night is 11pm–5am; it can follow sunset and sunrise instead, or never dim
  (all set on the settings page). Touch the screen while it's dimmed to wake it fully for 2 minutes.
- **Touch:** tap to step through three volumes (a blip for each, a rising pair at the loudest); hold for a second
  (and let go before 3) to turn the sound off or on (a falling pair when it goes off). The speaker in the top bar
  shows which (an ✕ when off). Kept over a restart
- **Demo mode and settings:** hold a finger on the screen for 3 seconds, any time, and it steps through the weather
  and times of day, 8 seconds each (or holds one, picked on the settings page), and opens its settings page. Until the
  settings page is opened, a screen of its own in big type shows how (no demo behind it): join the board's own Wi-Fi network `weather32` with the password shown
  (each board makes up its own), then open http://192.168.4.1. A tap leaves demo mode
- Smooth animation: double-buffered, drawing on one core while the other streams frames to the panel over DMA
  (about 50 fps with rain); only the parts the effects touched are redrawn each frame

Weather comes from [Open-Meteo](https://open-meteo.com/) (no API key), refreshed every 15 minutes.
Time comes from NTP and is kept in the board's PCF85063 RTC, so it's right after a restart even without Wi-Fi.
Works on the original board (SH8601 panel, FT3168 touch) and the V2 board (CO5300, CST820); it detects which one at start-up.

## What you need

- **The board:** a Waveshare ESP32-S3-Touch-AMOLED-1.8, the original (SH8601 panel, FT3168 touch) or the V2 (CO5300,
  CST820). It has everything weather32 uses on it: the 1.8" AMOLED touch screen, the speaker, and the real-time clock.
- **A case:** the
  [Waveshare ESP32-S3 1.8" AMOLED touch display case](https://www.printables.com/model/1355637-waveshare-esp32-s3-18inch-amoled-touch-display-3d)
  on Printables is made for this board. Print it and fit the board as described on the model
  page, which has the files, print settings and assembly notes.
- **A USB-C cable and power supply** to run it (any phone charger), and a **2.4 GHz Wi-Fi network** (it can't use
  5 GHz).
- To set it up: a phone or laptop to open its settings page. To flash it the first time: a computer with a USB-C
  cable (see Build and flash). After that it updates itself from its settings page.

## Settings

Everything is set from a web page the board serves in demo mode, and kept on the board (in flash), so nothing needs
compiling in and settings survive a restart and new firmware.

### Opening the settings page

1. Put the board in demo mode: hold a finger on the screen for 3 seconds, any time. The screen dims as you hold,
   then goes to full brightness and it chimes (unless the sound is off). A board with no Wi-Fi saved (a new one, or
   after the `X` serial command) says to do this. (If the screen is dimmed for the night or dark, the first touch
   only wakes it: then hold.)
2. On a phone or laptop, join the Wi-Fi network **`weather32`** with the password the screen shows. Each board makes
   up its own (8 lowercase letters and digits, none that look alike); that screen gives way to the demo once the settings page is opened, and stays that way until you tap.
3. The settings page usually opens by itself. If it doesn't, open **http://192.168.4.1** in a browser (type the
   `http://`). If the phone says the network has no internet, choose to stay connected; it only serves this page.
4. When you're done, tap the screen. It restarts out of demo mode, and the `weather32` network and the page go away;
   nothing listens for settings outside demo mode.

While it's in demo mode the board also stays on your home Wi-Fi (if one is saved), which the town search needs, and
the page can be reached on the board's home network address too.

### What's on it

**Show**
- What the screen shows once the page is open: **Your weather now** (the real forecast, as normal; with no Wi-Fi
  or forecast, each condition in turn, 8 seconds each), or one of the 15 conditions held on screen, such as
  Thunderstorm, night or Fog, day, to look at it (and listen to it) for as long as you like. It changes straight
  away, with no Save needed, and isn't kept: demo mode always starts with Your weather now.

**Wi-Fi**
- The saved network's name, and whether a password is saved.
- **Find networks** lists the networks the board can see, strongest first, marked strong, good or weak, and locked if
  they need a password. Tap one to fill in its name, or type the name.
- **Password**, then **Save and connect**. This is saved straight away (separately from the Save button) and the
  board tries to join: the page shows Connecting, then Connected, or "Couldn't join" if the name or password is wrong
  or the network isn't in range (it gives up after 20 seconds). Once it's connected, the board restarts a few
  seconds later, out of demo mode, and shows your weather.
- The password is kept on the board but never shown or sent back out, not even to this page. To change it, or to join
  the same network again, type it again. Only 2.4 GHz networks work (the ESP32-S3 has no 5 GHz radio).
- **Require a password to join weather32**: a switch for the board's own settings network. Without a password, anyone
  nearby can join it while the board is in demo mode, and what's typed on this page, your Wi-Fi password included,
  goes over the air unencrypted. Turn it on, type a password (8 to 63 letters, digits or symbols, no spaces) and
  **Save password**: the network restarts, and from then on joining `weather32` asks for it. Turning the switch off
  makes it open again. It's on from the start: each board makes up its own password, and demo mode's screen shows
  that one. A password typed here isn't shown (the screen says "Password hidden: re-flash to reset"), so
  keep a note of it: if it's forgotten, flashing the board over USB replaces it with a new one of its own, which
  the screen shows. The other settings stay, and an update over Wi-Fi doesn't do this.

**Location**
- The current place and its time zone.
- **Find a town:** type a name and Search (this needs the board to be on Wi-Fi; the lookup is Open-Meteo's free
  geocoding). Pick from the matches, which show the region, country and time zone. Its latitude, longitude and time
  zone fill in, including daylight saving; then press Save.
- **Latitude and longitude** (under the fold) can be typed in decimal degrees instead, south and west negative
  (latitude -90 to 90, longitude -180 to 180). Typed coordinates keep the current time zone.
- A new place or new units fetch a new forecast straight away.

**Units**
- Temperature: °C or °F.
- Wind: km/h, mph, m/s or knots.

**Screen**
- **Brightness by day:** 4-100%.
- **Dim at night:** Never; Between these hours (with **From** and **Until**, on the hour); or Sunset to sunrise (from
  the forecast's times). The hours show only for Between these hours.
- When it dims: **Brightness at night** (how dim it gets), **Fade over** (0-120 minutes: it fades down over this time
  from the start of the night, and back up so it's fully bright when the night ends), and **Black and white when dim**.
- Touching the screen while it's dimmed wakes it fully for 2 minutes. Demo mode never dims.
- **Goes dark after:** 1, 5, 10 or 30 minutes untouched, or Never (the default). It dims halfway through, then goes
  dark and silent. A tap wakes it, and that tap does nothing else (it doesn't change the volume).

**Sound**
- **Sound on**, and **Volume**: Low, Medium or High. These are the same settings the screen changes (a tap steps the
  volume, a one-second hold turns sound off or on), so either can change them.
- **Keep playing at night:** otherwise it's silent while the screen is dimmed.
- **Chime on the hour:** two soft bell notes.

**Firmware**
- This board's version. The page checks GitHub for a newer release when it opens (this needs the board to be on
  Wi-Fi); **Check for updates** asks again.
- When there's a newer one, **Install** downloads it (about 2.7 MB) and shows its progress, as does the board's top
  bar ("Updating... 45%"). Sound is off while it installs. Keep the board plugged in. When it's done the board restarts into the new version, out of
  demo mode. Your settings are kept.
- The download is checked twice: the HTTPS connection must really be GitHub's, and the file must be a complete,
  valid firmware before the board switches to it. If anything goes wrong it stays on the version it has.
- If a new version keeps restarting (3 times without running for 30 seconds), the board goes back to the version
  before, which it keeps in its other firmware slot.

Location, Units, Screen and Sound settings are saved as you change them, with no Save button: sliders when you let
go, typed boxes when you leave them or press Enter. They take effect straight away. A note pops up in the corner to say
so ("Screen saved"), or why not (for example a latitude out of range, which then goes back to the saved one). Saving
Wi-Fi and the settings network's password pop one up too.

### Defaults

A new board starts with no Wi-Fi, at Christchurch, NZ (Pacific/Auckland), in °C and km/h, full brightness by day,
dimming from 11pm to 5am to 7% over 30 minutes in black and white, with sound on at medium, silent at night and no
chime, and an open settings network. The `X` serial command puts it back to these.

## Build and flash

1. Install [arduino-cli](https://arduino.github.io/arduino-cli/) and the ESP32 core:
   ```sh
   arduino-cli config add board_manager.additional_urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
   arduino-cli core update-index && arduino-cli core install esp32:esp32@4.0.0
   arduino-cli lib install ArduinoJson@7.4.3 "GFX Library for Arduino@1.7.0"
   ```
   (The versions it's built and tested with: a later ESP32 core may behave differently. The older GFX Library
   bundled with Waveshare's examples doesn't build with ESP32 core 3.x/4.x.)
2. SensorLib is included in `lib/` (see `lib/README.md`), and [uiFramework32](https://github.com/vumaq/uiFramework32)
   (the settings page's look and shared scripts, and the firmware updater, shared with valve32 and valveDisplay32)
   is a submodule: clone with `--recurse-submodules`, or run `git submodule update --init`.
3. Compile and flash:
   ```sh
   arduino-cli compile --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB" \
     --libraries lib --library uiFramework32 --build-path build weather32
   ```
   The time zones come with uiFramework32 (its `tools/make_zones.py`), and `weather32/icons.h` and
   `weather32/fonts.h` by `tools/make_assets.py` (needs Pillow, `rsvg-convert`
   and the Inter fonts); they're committed, so you only need it to change icons or text sizes.
   The settings page is `web/page.html`, styled with Tailwind (`web/page.css`). `tools/make_page.py` builds
   it into `weather32/page.h` (also committed) with Tailwind's standalone CLI, so no Node is needed: run it
   after changing the page. To take a change made in uiFramework32: `git submodule update --remote uiFramework32`,
   run `tools/make_page.py`, check the page, and commit.
   ```sh
   arduino-cli upload --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB" \
     -p /dev/ttyACM0 --input-dir build weather32
   ```
   On Linux your user needs to be in the `dialout` group to use the port.
4. It starts in demo mode: join the `weather32` Wi-Fi network from a phone and set it up (see Settings).

Releases: set the version in `weather32/version.h`, commit, run `tools/release.sh $'- what changed'` (it builds the
firmware here and publishes it on this repo's releases, where boards look for updates).

## USB serial commands (115200)

| Command | What it does |
|---|---|
| `?` | Status: time, RTC, Wi-Fi, weather |
| `S` | Send a screenshot (`uiFramework32/tools/screenshot.py out.png`) |
| `T<x>,<y>[,ms]` | A finger on the screen for 150 ms (or that long: `T200,180,3500` is the 3 s hold) |
| `A` | Demo mode and the settings page, as the 3 s hold does |
| `P` | A new password for demo mode's network (the screen shows it) |
| `J<network><tab><password>` | Save the Wi-Fi and restart |
| `X` | Forget all settings and restart, as a new board |
| `V` / `U<url>` | Check GitHub for a newer version, as the settings page does / install from that address (http or https) |
| `Q` | Restart |
| `Y<unix seconds>` | Set the time (or run `./set-time.py`) |
| `W<code>` | Preview a weather code with sample temperatures and forecast: `W63` rain, `W53` drizzle, `W75` snow, `W95` storm, `W45` fog, `W2` partly cloudy, `W0` clear |
| `N` / `D` / `E` | Preview night / day / evening (dusk) |
| `W` | Back to the real weather and time of day |
| `L<n>` / `L` | Preview the loading screen message n (0 Wi-Fi, 1 network not found, 2 couldn't join, 3 time, 4 forecast, 5 forecast failed) / back to normal |
| `M` | Toggle the overnight dim black-and-white mode |
| `B` / `K` / `C` | Play the hourly chime / a close thunder strike / the demo mode chime |
| `K<n>` | Play thunder clip n (0-4) |
| `O<n>` / `O` | Play sound n of the settings page's list (0-14: rain light to heavy, wind, thunder 1-5, chimes, the volume tones) / stop |
| `G<0-100>` | Set the volume until the next restart |

The letters from `?` to `Q` do the same on every 32 board (uiFramework32's README).

The frame rate and where the time goes are printed every 10 seconds (`fps: ...`).

If the board stops answering commands after the port is opened, reset it (e.g. `esptool --port /dev/ttyACM0 chip-id`)
and keep a reader on the port while you send them.

## Credits

Weather icons: [Meteocons](https://github.com/basmilius/weather-icons) v2.0.0 by Bas Milius, MIT License
(`assets/LICENSE-meteocons.txt`). Typeface: [Inter](https://rsms.me/inter/) by Rasmus Andersson, SIL Open Font
License 1.1 (`assets/LICENSE-inter.txt`). Pin definitions from Waveshare's examples.

Sounds (public domain, CC0; cut and compressed by `tools/make_sounds.py`): "rain long thunder" by WuxiaScrub and
"rain loopable" by Ylmir, both on [OpenGameArt](https://opengameart.org/content/rain-loopable), and
"Thunderstorm after hot summer day" by stephan on
[Wikimedia Commons](https://commons.wikimedia.org/wiki/File:Thunderstorm_after_hot_summer_day_17_minutes_02_of_04.ogg).

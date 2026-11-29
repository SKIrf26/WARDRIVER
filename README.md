<div align="center">

![SKIrf Wardriver](docs/images/banner.png)

**Dual-band wardriver for the NM-CYD-C5 ("cheap yellow display", ESP32-C5)**

![Status](https://img.shields.io/badge/status-Beta%202-orange)
![Board](https://img.shields.io/badge/board-NM--CYD--C5-blue)
![Licence](https://img.shields.io/badge/licence-GPL%20v3-green)

![Home, wardrive, run report and GPS screens](docs/images/overview.png)

<sub>Screen pictures are renderings of the interface produced by a simulator, not photographs of the board.</sub>

</div>

## What it is

SKIrf Wardriver turns the NM-CYD-C5 board (ESP32-C5, 2.8 inch touchscreen) into a pocket wardriver. Add a GPS module and a microSD card, pick your ride, and it **listens** for Wi-Fi networks on **both 2.4 GHz and 5 GHz** and for **Bluetooth LE** devices. It logs each one with its position in the **WiGLE CSV format**, and can upload your runs to **WiGLE** and **WDGWars** straight from the board.

**New in Beta 2: cluster mode.** A board can be a **Core** that logs, with its own GPS, what a group of scanners finds, or a **Node** that scans and sends its finds to a Core. It speaks the ESP-NOW mesh protocol that [Piglet](https://github.com/drdray1/piglet) nodes use, so it can run your Piglet nodes or join a Piglet Core.

It is passive: it only receives the beacons and adverts that devices broadcast openly. It does not connect to, attack, or crack anyone's network.

> **No board? There's a phone app too.** [SKIrf Wardriver for Android](#android-app) does the same job with your phone's own Wi-Fi, Bluetooth and GPS, writes the same WiGLE CSV logs, and uploads to WiGLE and WDGWars.

## Features

- **Dual-band Wi-Fi + Bluetooth LE** in one sweep: 2.4 GHz, 5 GHz (including UNII-3, channels 149-165) and BLE, with a live count for each
- **Pick your ride**: Car, Motorcycle or Walk/Bike profiles tune sweep speed, channel dwell and Bluetooth duty for how fast you are moving (Car sweeps every 2.5 s)
- **Unique counting**: every network or device is counted once per run, and logged again only when you get at least 10 dB closer, which gives WiGLE a better location
- **WiGLE CSV 1.6** logs with frequency, accuracy (from HDOP) and Bluetooth LE rows; a row is only written once the GPS has a fix and a date, so there are no 0,0 points
- **Live dashboard**: big unique counter, "+N" new in the last sweep, 2.4 / 5 / BLE tiles, GPS strip, and your ride driving across the bottom
- **Run report** after each run: totals, time, distance, catch rate, personal best and lifetime total
- **Home radar**: the arm sweeps and every new catch lands as a blip (closer to the middle = stronger)
- **GPS screen** with satellites, fix, altitude, speed, position, heading and a compass; GPS pins can be changed on screen
- **Logs on the board**: select runs, upload to WiGLE or WDGWars over your home Wi-Fi, or delete them
- **Web portal** at every start (and from Settings), in the app's look: browse runs, download one or a .zip, upload to WiGLE / WDGWars, delete, and save your Wi-Fi and API keys from a phone. The hotspot stays open while the page is in use.
- **WDGWars stats** on the board
- **Pro mode**: an operator console with RSSI windows, channel plans, GPS gates, scan interval and a live session readout
- Themes (eight accent colours plus WDGW pink + cyan), four screen orientations, brightness presets, drag-to-scroll lists everywhere
- Logs to the microSD card, or to the board's own flash when no card is fitted; Settings > Storage tests the card and picks where logs go (Auto / Card / Flash)
- **Cluster (Core / Node / Solo)**: a Core logs what its Nodes find with its own GPS; Nodes share out the 2.4 and 5 GHz channels and need no GPS. Piglet-compatible ESP-NOW on Wi-Fi channel 6. Set it in Settings > Cluster role or the portal's Cluster card, give each node its own job (Wi-Fi, BLE or both), and watch who joined on the Cluster status screen

<table>
<tr>
<td><img src="docs/images/home.png" width="190" alt="Home"></td>
<td><img src="docs/images/wardrive.png" width="190" alt="Wardrive"></td>
<td><img src="docs/images/report.png" width="190" alt="Run report"></td>
<td><img src="docs/images/logs.png" width="190" alt="Logs"></td>
<td><img src="docs/images/storage.png" width="190" alt="Storage"></td>
</tr>
<tr align="center"><td>Home</td><td>Wardrive</td><td>Run report</td><td>Logs</td><td>Storage</td></tr>
</table>

### Web portal

<table>
<tr>
<td><img src="docs/images/portal_logs.png" width="230" alt="Portal: Logs"></td>
<td><img src="docs/images/portal_upload.png" width="230" alt="Portal: Upload"></td>
<td><img src="docs/images/portal_setup.png" width="230" alt="Portal: Setup"></td>
<td><img src="docs/images/portal_cluster.png" width="230" alt="Portal: Cluster card"></td>
</tr>
<tr align="center"><td>Logs</td><td>Upload</td><td>Setup</td><td>Cluster</td></tr>
</table>

## Android app

**SKIrf Wardriver for Android** is a phone-only version: no board needed. It uses the phone's Wi-Fi, Bluetooth LE, classic Bluetooth, cell radio and GPS, logs in the same WiGLE CSV format as the board, and uploads to WiGLE and WDGWars. Source and full notes: [`android/`](android/).

- **Drive**: start/stop, run timer, distance, live counts per radio, "new to you", finds per minute, Wi-Fi band and security split, radio status and a live list of finds
- **Map**: dark street map (OpenStreetMap) with your route and every find; opens saved logs too
- **GPS**: fix, coordinates, speed, altitude, heading, satellite sky plot and signal bars
- **Logs**: WiGLE and WDGWars stats, upload new logs, map, share, save to Downloads, delete
- **Settings**: every option (scan rates, BLE power, minimum signal, GPS accuracy gate, log mode, file splitting, auto-upload, Wi-Fi-only uploads, units, themes including WDGW and Pro)
- Keeps scanning with the screen off, with a Stop button in the notification

**Install:** download `SKIrf_Wardriver_1.0_Beta_1.apk` from the [Releases page](https://github.com/SKIrf26/WARDRIVER/releases) or the [web flasher](https://skirf-labs.tech/wardriver_flasher/index.html#android), open it on the phone and allow the install (Play Protect may ask: **More details > Install anyway**). Android 8.0 or newer.

**Tip:** Android allows an app about 4 Wi-Fi scans every 2 minutes. Turn off **Developer options > Wi-Fi scan throttling** to catch far more networks; the app walks you through it (Settings > Phone).

## M5Stack Tab5 port (experimental)

[`src/SKIrf_WARDRIVER_TAB5/`](src/SKIrf_WARDRIVER_TAB5/) runs the same wardriver on the M5Stack Tab5's 5" screen, with a GPS on PORT.A. The Tab5's own radio is 2.4 GHz only, so it borrows an ESP32-C5 for 5 GHz: flash [`src/SKIrf_C5_RADIO/`](src/SKIrf_C5_RADIO/) onto any C5 board (a CYD works) and wire it with three wires. The two radios then sweep 2.4 and 5 GHz at the same time. Cluster mode works too, with the C5 carrying the ESP-NOW traffic. Wiring, build steps and status: [docs/TAB5.md](docs/TAB5.md).

## What you need

- An **NM-CYD-C5** board and a USB-C **data** cable
- A **GPS module** wired to the board's GPS connector (for example an ATGM336H, GPS + BeiDou; 9600 baud, NMEA; RX on IO4 and TX on IO5 by default, changeable on screen). On many boards IO4 receives nothing: wire the module's TX to **IO8** and RX to **IO9** and pick the **8 / 9** preset in Settings > GPS pins. Flashing resets the pins. Scanning starts once the GPS has a fix (4 satellites, 5 on foot); until then the screen says WAITING FOR A GPS FIX.
- A **microSD card**, FAT32, 32 GB or smaller (optional: without one, logs go to the board's flash, about 1.5 MB)
- Optional: a small **passive buzzer** on IO26 for sounds

## Install

Not sure where to start? Read [READ_ME_FIRST.txt](READ_ME_FIRST.txt) and the [help folder](help/).

### Web Flasher

- Flash it with `esptool` or with the project's [web flasher](https://skirf-labs.tech/wardriver_flasher/index.html), which also has the Android app download

### Flash the firmware file

1. Download `SKIrf_WARDRIVER_C5_CYD_Beta_2.bin` and `SHA256SUMS.txt` from the [Releases page](https://github.com/SKIrf26/WARDRIVER/releases).
2. Install Python 3, then `pip install esptool`.
3. Plug in the board (left USB-C port) and run:

   ```
   esptool --chip esp32c5 --port YOUR_PORT --baud 460800 write-flash 0x0 SKIrf_WARDRIVER_C5_CYD_Beta_2.bin
   ```
4. The board restarts. The first start asks you to calibrate the touch screen: tap the marker in each of the four corners. The boot screen shows **BETA 2** under the logo.

Writing the image resets saved settings (touch calibration, theme, records). Logs and saved Wi-Fi / API keys on the microSD card stay.

**Updating from Beta 1 and keeping your settings:** write `SKIrf_WARDRIVER_C5_CYD_Beta_2_APP-ONLY_0x10000.bin` at `0x10000` instead:

```
esptool --chip esp32c5 --port YOUR_PORT --baud 460800 write-flash 0x10000 SKIrf_WARDRIVER_C5_CYD_Beta_2_APP-ONLY_0x10000.bin
``` Step-by-step help, including checking the download, is in [help/2_FLASHING.txt](help/2_FLASHING.txt).

### Build it yourself

The complete source is in [`src/`](src/). [docs/BUILDING.md](docs/BUILDING.md) lists the libraries, the Arduino IDE settings and the command-line build.

## Documentation

The illustrated user guide covers set-up, every screen, the settings, uploading, the cluster, troubleshooting and care:

- [User guide (PDF)](docs/SKIrf_WARDRIVER_C5_CYD_Beta_2_User_Guide.pdf)
- Booklet versions for printing two-sided: [flip on long edge](docs/SKIrf_WARDRIVER_C5_CYD_Beta_2_User_Guide_BOOKLET_flip-long-edge.pdf) / [flip on short edge](docs/SKIrf_WARDRIVER_C5_CYD_Beta_2_User_Guide_BOOKLET_flip-short-edge.pdf)
- Plain-text help: [help/](help/) (getting started, flashing, troubleshooting, FAQ)
- Android app: [android/README.md](android/README.md)
- For developers: [docs/BUILDING.md](docs/BUILDING.md) and [docs/CODE_MAP.md](docs/CODE_MAP.md)
- M5Stack Tab5 port: [docs/TAB5.md](docs/TAB5.md)

## Beta status: what to expect

This is **Beta 2**. Expect rough edges, and expect some behaviour to change.

- A run scans and logs only while the GPS has a fix. Give the module a clear view of the sky; the first fix can take a few minutes.
- The web portal's hotspot (`SKIrf_WARDRIVER`) is **open** (no password) while it is up (60 seconds, longer while the page is open). Do not leave it running in a crowded place. See [SECURITY.md](SECURITY.md).
- The Wi-Fi country is set to US in the source (`SKIRF_WIFI_COUNTRY`), which allows 5 GHz channels 149-165. Change it and build your own if you are elsewhere.
- Sound needs a small **passive** buzzer fitted to the board.
- A cluster run uses Wi-Fi channel 6 and closes the web portal's hotspot while it runs. Start the Core first; it needs a GPS fix to log, Nodes do not.

Found a problem? Open an issue with the **Bug report** form and include what the Serial Monitor (115200 baud) printed.

## Responsible use

Wardriving records the wireless networks and devices that broadcast openly around you. Receiving those broadcasts is lawful in many places, but laws differ. You are responsible for following the laws where you are. Never connect to networks you are not allowed to use. Do not use the logs to identify, follow or harass people. **Do not operate the screen while driving**: start a run before you set off, or have a passenger use it.

## Licence

SKIrf Wardriver is free software released under the **GNU General Public License v3.0**; see [LICENSE](LICENSE). It comes with **no warranty**. Copyright (C) 2026 SKIrf Labs.

It is built with third-party components under their own licences (LGPL, Apache 2.0, BSD, MIT, SIL OFL): see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

WiGLE, WDGWars, Piglet, Midwest Gadgets, RockBase, NMTech, Espressif, Arduino and other names belong to their owners. This project is not affiliated with, or endorsed by, any of them.

## Project files

| Path | Contents |
|---|---|
| `src/` | The firmware source (Arduino sketch) |
| `android/` | The Android app source (plain Java, no libraries) and its build script |
| `help/` | Plain-text help: getting started, flashing, troubleshooting, FAQ |
| `firmware/` | How the release `.bin` is flashed and checked |
| `docs/` | User guide PDFs, build notes, code map, release steps, images |
| `tools/` | Script that turns a build into the release `.bin` files and checksums; `tools/art/` makes the sprites, icons and fonts; `tools/web/` the portal; `tools/guide/` the user guide PDFs |
| `licenses/` | Licence texts of the third-party components |
| `CHANGELOG.md`, `RELEASE_NOTES.md` | What is in each release |

# SKIrf Wardriver for the NM-CYD-C5 - Beta 2

**SKIrf Wardriver** turns the NM-CYD-C5 board (ESP32-C5, 2.8 inch touch screen) into a pocket dual-band wardriver. With a GPS module fitted it logs the Wi-Fi networks (2.4 GHz and 5 GHz) and Bluetooth LE devices around you in the WiGLE CSV format, and uploads your runs to WiGLE and WDGWars from the board.

## New in Beta 2: cluster mode (Core / Node / Solo)
- **Core**: does not scan. Collects what its Nodes find and logs it all in one WiGLE CSV with its own GPS.
- **Node**: scans its share of the 2.4 and 5 GHz channels (and Bluetooth if asked) and sends each find to the Core. No GPS needed, no log of its own.
- **Solo**: the normal wardriver, and the default, so nothing changes until you pick a role.
- Works with **Piglet**: it speaks the same ESP-NOW mesh on Wi-Fi channel 6, so a CYD Core runs your Piglet nodes and a CYD Node joins a Piglet Core. Channels are shared out between Nodes the way Piglet does it.
- Set it in **Settings > Cluster role** or the new **Cluster** card in the web portal (Setup tab), where each known node can get its own job (Wi-Fi, BLE or both) and nodes can be added by MAC. **Cluster status** shows who joined and what each sent; the run screen shows CORE: N NODES / SEARCHING FOR CORE / NODE: LINKED.
- New **APP-ONLY** file to update from Beta 1 and keep your settings.

Everything from the updated Beta 1 is included: 2.4 + 5 GHz Wi-Fi and Bluetooth LE in every sweep, Car / Motorcycle / Walk-Bike profiles, unique counting, WiGLE CSV 1.6 logs written only with a GPS fix, Run report, Home radar, GPS screen, uploads to WiGLE and WDGWars, the web portal (Logs, Upload, Setup), Settings > Storage, Pro mode, themes and four orientations.

## Also here: SKIrf Wardriver for Android (1.0 Beta 1)
A phone-only wardriver: no board needed. It uses the phone's Wi-Fi, Bluetooth LE, classic Bluetooth, cell towers and GPS, writes the same WiGLE CSV logs as the board, and uploads to WiGLE and WDGWars. Drive, Map, GPS, Logs and Settings screens in the board's look, a live map with your route, satellite sky plot, auto-upload, and scanning with the screen off. Android 8.0 or newer.

Install `SKIrf_Wardriver_1.0_Beta_1.apk` from the files below: open it on the phone and allow the install (Play Protect may ask: More details > Install anyway). For far more Wi-Fi networks, turn off Developer options > Wi-Fi scan throttling (the app shows how).

## Install
New board, or a clean start: write the full image at `0x0` (or use the web flasher):

```
esptool --chip esp32c5 --port YOUR_PORT --baud 460800 write-flash 0x0 SKIrf_WARDRIVER_C5_CYD_Beta_2.bin
```

This resets the settings saved in the board (you will calibrate the touch screen again and set your GPS pins); files on the microSD card stay.

Updating from Beta 1 and keeping your settings: write the APP-ONLY file at `0x10000`:

```
esptool --chip esp32c5 --port YOUR_PORT --baud 460800 write-flash 0x10000 SKIrf_WARDRIVER_C5_CYD_Beta_2_APP-ONLY_0x10000.bin
```

Use the board's left USB-C port.

## Files
| File | Purpose |
|---|---|
| `SKIrf_WARDRIVER_C5_CYD_Beta_2.bin` | Complete image, write at `0x0` |
| `SKIrf_WARDRIVER_C5_CYD_Beta_2_APP-ONLY_0x10000.bin` | Application only, write at `0x10000` to update and keep settings |
| `SKIrf_Wardriver_1.0_Beta_1.apk` | Android app (phone-only wardriver), Android 8.0+ |
| `SHA256SUMS.txt` | Checksums |
| `SKIrf_WARDRIVER_C5_CYD_Beta_2_User_Guide.pdf` (+ two booklet versions) | User guide, with a new Cluster section |

## Please know
This is a **beta**. A run scans only while the GPS has a fix (on a Node: once it is linked to a Core). A cluster run uses Wi-Fi channel 6 and closes the web portal's hotspot; start the Core first.

After a full flash, set your GPS pins again (Settings > GPS pins) if your module is not on the default RX 4 / TX 5. The web portal hotspot (`SKIrf_WARDRIVER`) has no password and is up for 60 seconds at a time. The Wi-Fi country is US by default (change `SKIRF_WIFI_COUNTRY` and build your own elsewhere). Sound needs a small passive buzzer on IO26.

Use it responsibly and within your local laws, and never operate the screen while driving. See the README.

Please report problems with the **Bug report** form on the Issues tab, with the Serial Monitor output if you can.

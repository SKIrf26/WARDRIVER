# SKIrf Wardriver on the M5Stack Tab5

`src/SKIrf_WARDRIVER_TAB5/` is a port of the NM-CYD-C5 firmware to the M5Stack Tab5, kept level with the CYD build (currently **Beta 2, 0.2.0-beta.2**). Every screen, the WiGLE 1.6 CSV writer, the uploads, the web portal, Pro mode and **cluster mode (Core / Node / Solo)** come across.

## Current build: dual band with a C5 on M5-Bus G47/G48, GPS on G38/G37

| C5 dev board | Tab5 M5-Bus |
|---|---|
| GPIO 4 | pin 23, **G47** (Tab5 TX) |
| GPIO 5 | pin 22, **G48** (Tab5 RX) |
| G | pin 1 (GND) |

The Tab5 tries both wire orders, so swapped wires still link. Power the C5 from USB, or from M5-Bus pin 28 (5V) to its 5V pin. Flash it with `SKIrf_C5_RADIO` built with `SKIRF_C5R_CYD_SCREEN 0`. To build for a Tab5 with no C5, set `SKIRF_TAB5_5GHZ 0`.

### Without a C5 (`SKIRF_TAB5_5GHZ 0`)

The firmware in `firmware/` and the default source setting (`SKIRF_TAB5_5GHZ 0`) are for a **Tab5 on its own**: the C6 sweeps 2.4 GHz and BLE, and every 5 GHz item is gone from the UI. Cluster mode needs the C5 (see below), so it is unavailable in this build. Set `SKIRF_TAB5_5GHZ 1` and wire a C5 to bring both back.

**GPS:** the firmware looks on **G38 (RX) / G37 (TX)** first, then on PORT.A (G53/G54), with RX and TX either way round, at 9600, 38400 and 115200 baud. The pins that work are saved. Settings > GPS pins has presets for G38/G37, G37/G38, PORT.A and M5-Bus 16/17. G37/G38 are the P4's UART0 pins, so the firmware must be built with **USB CDC On Boot: Enabled**: Serial then runs over the USB-C port and leaves those pins to the GPS.

**Chip version:** Tab5s have an ESP32-P4 of chip v1 (most) or v3. Use the `chip-v1` files, or `chip-v3` if the board reports v3. In Arduino, set Tools > Chip Variant to "Before v3.00" or "v3.00 or newer".

**Partitions:** 2 × 6 MB app slots (`partitions.csv`, the same layout as SkyPoint Air). The full image can be written at 0x0 or installed from the SD card with Launcher.

## Why the Tab5 needs a second radio for 5 GHz

The Tab5's main chip (ESP32-P4) has no radio. Its Wi-Fi and Bluetooth come from an on-board ESP32-C6, and the C6 is **2.4 GHz only**. On its own the Tab5 is a 2.4 GHz + BLE wardriver.

For 5 GHz, the Tab5 drives an ESP32-C5 over a three-wire serial link. Any C5 board works, including the NM-CYD-C5 you already have. Flash it with `src/SKIrf_C5_RADIO/` and its GPS connector becomes the link.

With both radios the Tab5 sweeps both bands **at the same time**: the C6 does 2.4 GHz while the C5 does 5 GHz. A lone C5 has to do one band after the other. BLE runs on the C6 after each Wi-Fi sweep, as on the CYD.

```
 GPS module ──Grove── PORT.A (G53/G54)
                         │
                    ┌────┴─────────────────────────┐
                    │  Tab5  ESP32-P4              │
                    │   ├─ SDIO ─ ESP32-C6  2.4 GHz + BLE
                    │   └─ UART ─ ESP32-C5  5 GHz  (Ext.Port G49/G50)
                    └──────────────────────────────┘
```

## Where the GPS goes

Use **PORT.A**, the Grove (HY2.0-4P) socket on the Tab5. Pins are black = GND, red = 5 V, yellow = G53, white = G54.

- An **M5Stack GPS Unit** (U032 with the AT6558, or v1.1 with the AT6668) plugs straight in with a Grove cable.
- For an **ATGM336H / NEO-6M / NEO-M8N** breakout, wire GPS TX to yellow (G53), GPS RX to white (G54), VCC to red and GND to black. Check that your breakout accepts 5 V. Most have a regulator; bare 3.3 V modules need a 3.3 V supply instead.

The firmware turns on the Tab5's switched 5 V rail at boot (`M5.Power.setExtOutput(true)`), because PORT.A has no power without it. As on the CYD, it tries 9600, 38400 and 115200 baud, and swaps RX and TX by itself if the module is wired the other way round. Settings > GPS pins has presets for PORT.A, PORT.A swapped, and M5-Bus G16/G17.

Keep the GPS antenna on top of the Tab5 and away from the C5 board, and give it a clear view of the sky.

## Wiring the 5 GHz radio (ESP32-C5)

| Tab5 (side Ext.Port header) | ESP32-C5 board | On the NM-CYD-C5 |
|---|---|---|
| G49 (Tab5 TX) | LINK_RX | GPS connector pin **4** |
| G50 (Tab5 RX) | LINK_TX | GPS connector pin **5** |
| GND | GND | GPS connector GND |

Power the C5 board from its own USB-C port. The Tab5's USB-A host port can supply it with a USB-A to USB-C cable. The link runs at 921600 baud. Keep the wires short (under 30 cm) and twist the TX, RX and GND wires together.

Check the Ext.Port silkscreen on your Tab5 before you wire it. If you use other pins, change `SKIRF_C5_TX` / `SKIRF_C5_RX` in the Tab5 sketch and `LINK_RX` / `LINK_TX` in the C5 sketch.

The right-hand panel on the Tab5 shows **5 GHz C5: LINK** once the C5 answers. It shows **NO C5** if nothing has answered since boot, and **LOST** if the C5 stopped answering. Runs still work with no C5, on 2.4 GHz and BLE only. If the C6's Wi-Fi fails three sweeps in a row, the C5 takes over both bands.

## Cluster mode (Core / Node) on the Tab5

Cluster mode works the same as on the CYD: Settings > Cluster role, or the Cluster card in the portal's Setup tab. It is compatible with CYD units and Piglet nodes and Cores, using ESP-NOW on channel 6.

**Cluster mode needs the C5 on the link.** Espressif's ESP32-P4 libraries do not include ESP-NOW, and the Tab5's C6 firmware only passes Wi-Fi and Bluetooth through to the P4. So the Tab5 sends cluster frames to the C5, and the C5 handles the ESP-NOW (`SKIrf_EspNowBridge.h`, with `skirf_mesh.h` unchanged from the CYD build). The C5 needs **C5 RADIO firmware 1.1 or newer**. With no C5 attached, a Core or Node run shows CLUSTER RADIO FAILED.

- **Tab5 as Core** (the best fit: big screen, GPS on PORT.A): the Tab5 does no scanning of its own. It logs what the nodes send, stamped with its own GPS fix. The C5 stays on channel 6 the whole time.
- **Tab5 as Node:** the C6 sweeps 2.4 GHz and the C5 sweeps 5 GHz. Between sweeps the C5 goes back to channel 6, and the Tab5 forwards its share of the channels to the Core.
- **The MAC other units see is the C5's MAC**, not the Tab5's. To add the Tab5 to a Core's node list, use the MAC shown on the Tab5's Cluster screen (Settings > Cluster role > Cluster status). The side panel shows the cluster role and how many nodes have joined, or whether the Tab5 has linked to a Core.

## Power (Settings > Power)

Each action asks for confirmation first. If a run is recording, it is stopped and its log saved, and the portal hotspot is closed.

| Row | What it does |
|---|---|
| Reboot | Plain reset. Under Launcher, the bootloader then starts whatever Launcher has selected |
| Restart app | Resets straight back into the wardriver, even when it was started from Launcher |
| Return to Launcher | Goes back to bmorcelli's Launcher. Shows "Not installed" when the wardriver was flashed on its own |
| Power off | The Tab5's power-off pulse; press the power button to turn it on. On USB power the Tab5 can stay on, and the screen says so |

## Working with HUNTR/SEEKR's C6 and C5 firmware

The wardriver runs on either C6 firmware, so you can switch apps without reflashing radios:

- **Stock C6 firmware (ESP-Hosted, `esp32c6-v2.12.13.bin`):** Wi-Fi and Bluetooth both go through ESP-Hosted, as before.
- **HUNTR/SEEKR's C6 radio firmware (`C6_RADIO.bin`):** that build turns ESP-Hosted's Bluetooth pass-through off, so the P4 cannot run Bluetooth itself. The wardriver finds the firmware at boot: it answers a `HL_CMD_PING` with `hl_stat_t`, and the Serial Monitor prints `C6: HUNTR/SEEKR radio firmware N found`. The wardriver then asks HUNTR's radio engine for Bluetooth only (`HL_MSG_CFG` with `HL_EN_BLE`) and logs the advertisements it sends back (`HL_REC_BLE`). Wi-Fi stays on the normal ESP-Hosted path, because the engine leaves Wi-Fi alone unless asked. Settings > C6 radio reads `HUNTR fwN` and does not offer the stock update, which would remove HUNTR/SEEKR's RING button. Code: `SKIrf_HuntC6.h`; message layout in `hunt_link.h`, shared with HUNTR/SEEKR.
- **The C5:** both apps use the same `SKIrf_C5_RADIO` firmware and the same G47/G48 wiring, so the C5 is never reflashed.

## Updating the C6 radio firmware

The Tab5's P4 controls its C6 radio through ESP-Hosted, and the two sides should run the same ESP-Hosted version. This build's side is **2.12.13** (esp32 Arduino core 3.3.12). M5Stack ships the C6 with an older version. A mismatch is a known cause of flaky Wi-Fi, such as the portal hotspot dropping phones.

- At boot the Serial Monitor prints `C6 radio firmware X.Y.Z, host 2.12.13: …`.
- **Settings > C6 radio** shows the C6's version, or **Update** when it is older. Tap it to update. If the SD card holds `esp32c6-v2.12.13.bin` or `esp32c6.bin` in its root folder, it updates from the card with no internet needed. Otherwise the Tab5 joins your home Wi-Fi, downloads the matching C6 image from Espressif (`espressif.github.io/arduino-esp32/hosted/esp32c6-v2.12.13.bin`), flashes the C6, and restarts. It takes about a minute. Keep the Tab5 powered the whole time.
- **No internet? Use the SD card.** Copy `esp32c6-v2.12.13.bin` (from the release, or from the URL above) to the root of the SD card, then tap Settings > C6 radio. An image on the card is used first. The Tab5 checks that it is an ESP32-C6 image before flashing it. It also accepts `/esp32c6.bin`, or any `/esp32c6*.bin`.
- Re-run it whenever the firmware is rebuilt with a newer esp32 core.

## Building

### Tab5 firmware (`src/SKIrf_WARDRIVER_TAB5`)

- Board package: **esp32 by Espressif Systems 3.3.x** (built with 3.3.12)
- Board: **M5Tab5**, PSRAM **Enabled**, USB CDC On Boot **Enabled**, Chip Variant to match the board; the sketch's own `partitions.csv` is used (2 × 6 MB app)
- Libraries: **M5Unified** and **M5GFX** (by M5Stack), **TinyGPSPlus**, **ArduinoJson**
- Do not keep **LovyanGFX** installed for this build. M5GFX contains its own copy of the same `lgfx` code, and the two can clash. Use a separate sketchbook for the CYD build, or use `--libraries` with arduino-cli.

```
arduino-cli compile --fqbn espressif:esp32:m5stack_tab5:ChipVariant=prev3,PSRAM=enabled,CDCOnBoot=cdc src/SKIrf_WARDRIVER_TAB5
arduino-cli upload  --fqbn espressif:esp32:m5stack_tab5:ChipVariant=prev3,PSRAM=enabled,CDCOnBoot=cdc --port YOUR_PORT src/SKIrf_WARDRIVER_TAB5
```

The image is about 1.9 MB.

### C5 radio firmware (`src/SKIrf_C5_RADIO`)

- Board: **ESP32C5 Dev Module** (esp32 3.3.x), PSRAM Enabled
- Reflash it when the Tab5 firmware moves up. Firmware 1.1 adds the ESP-NOW bridge that cluster mode needs.
- With `SKIRF_C5R_CYD_SCREEN 1` (the default), the CYD's screen shows the link status, and the build needs **LovyanGFX**. For a bare C5 board, set it to `0` and no extra library is needed.

```
arduino-cli compile --fqbn espressif:esp32:esp32c5:PSRAM=enabled src/SKIrf_C5_RADIO
```

## What changed from the CYD build

| Area | CYD (ESP32-C5) | Tab5 |
|---|---|---|
| Display | ST7789 320x240 over SPI (LovyanGFX) | The same layouts drawn at the panel's own resolution (3x coordinates) by `SKIrf_Tab5_Display.h`, into a full-screen PSRAM canvas with changed-area tracking. A 60 fps task has the P4's PPA (hardware rotate, DMA) copy only the changed area into the DSI frame buffer; a start-up self-test picks the rotation and byte order, and the code falls back to direct drawing if the PPA is unavailable. Text uses Saira fonts rendered for the Tab5 at 2.5x; icons are native Material masks; shapes are anti-aliased. Fonts and icons come from `tools/art/tab5_native.py`. The remaining 320 px hold a status panel |
| Touch | XPT2046 resistive + calibration | GT911 capacitive. There is no calibration, so the Settings row and the hold-to-calibrate gesture are gone |
| Orientation | 4 rotations | Still 4. Landscape (default) gives 960x720 plus a side panel; portrait gives 720x960 plus a bottom strip. Changing it restarts the Tab5 |
| Wi-Fi | C5, both bands, one after the other | C6 sweeps 2.4 GHz + C5 sweeps 5 GHz in parallel (`SKIrf_C5Link.h`) |
| BLE | C5 | C6 (through ESP-Hosted) |
| GPS | GPS header, pins 4/5 | PORT.A, G53/G54 |
| microSD | shared SPI with the display | Tab5 slot in SPI mode (SCK 43, MOSI 44, MISO 39, CS 42) |
| Buzzer | GPIO 26 | Tab5 speaker (`M5.Speaker.tone`) |
| Cluster (ESP-NOW) | C5 radio | ESP-NOW on the C5 sidecar, bridged over the link |
| Web portal hotspot | 8.5 dBm; closes 60 s after the page stops polling | 15 dBm; stays up while a phone is still joined (up to 10 min idle). Phones joining and leaving are logged to Serial with the reason a phone was dropped |
| WiGLE header | `model=NM-CYD-C5` | `model=M5Stack-Tab5, board=ESP32-P4+C6+C5` |

## Status

Both sketches compile cleanly against esp32 3.3.12, M5Unified/M5GFX (November 2026), TinyGPSPlus 1.1 and ArduinoJson 7 (the Tab5 build is Beta 2, the C5 RADIO build is 1.1). They have not yet been run on hardware. Things to check on the first run:

1. The Serial Monitor shows `=== READY ===`, and the UI fills the left 960x720 of the screen.
2. A tap lands where you touch. If touch is mirrored, report the Tab5 revision (GT911 or ST7123 touch).
3. The GPS panel goes from NO DATA to SEARCH within a few seconds of boot.
4. The 5 GHz row reads LINK with the C5 wired and powered.
5. On a run, the Serial Monitor prints `Sweep N: 2.4=… 5=… BLE=…` with non-zero 5 GHz counts.
6. Cluster: with the Tab5 set to Core and a CYD set to Node, the Serial Monitor prints `Cluster: ESP-NOW on the C5, MAC …`. The Tab5's side panel then reads `CORE  1 node`, and the CYD's rows appear in the Tab5's log.

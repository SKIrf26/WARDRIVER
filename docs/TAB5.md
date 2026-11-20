# SKIrf Wardriver on the M5Stack Tab5

`src/SKIrf_WARDRIVER_TAB5/` is a port of the NM-CYD-C5 firmware to the M5Stack Tab5. Every screen, the WiGLE 1.6 CSV writer, the uploads, the web portal and Pro mode come across unchanged.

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

## Building

### Tab5 firmware (`src/SKIrf_WARDRIVER_TAB5`)

- Board package: **esp32 by Espressif Systems 3.3.x** (built with 3.3.12)
- Board: **M5Tab5**, PSRAM **Enabled**, Partition Scheme **Default (2 x 6.5 MB app, 3.6 MB SPIFFS)**
- Libraries: **M5Unified** and **M5GFX** (by M5Stack), **TinyGPSPlus**, **ArduinoJson**
- Do not keep **LovyanGFX** installed for this build. M5GFX contains its own copy of the same `lgfx` code, and the two can clash. Use a separate sketchbook for the CYD build, or use `--libraries` with arduino-cli.

```
arduino-cli compile --fqbn espressif:esp32:m5stack_tab5:PSRAM=enabled,PartitionScheme=default src/SKIrf_WARDRIVER_TAB5
arduino-cli upload  --fqbn espressif:esp32:m5stack_tab5:PSRAM=enabled,PartitionScheme=default --port YOUR_PORT src/SKIrf_WARDRIVER_TAB5
```

The image is about 1.9 MB.

### C5 radio firmware (`src/SKIrf_C5_RADIO`)

- Board: **ESP32C5 Dev Module** (esp32 3.3.x), PSRAM Enabled
- With `SKIRF_C5R_CYD_SCREEN 1` (the default), the CYD's screen shows the link status, and the build needs **LovyanGFX**. For a bare C5 board, set it to `0` and no extra library is needed.

```
arduino-cli compile --fqbn espressif:esp32:esp32c5:PSRAM=enabled src/SKIrf_C5_RADIO
```

## What changed from the CYD build

| Area | CYD (ESP32-C5) | Tab5 |
|---|---|---|
| Display | ST7789 320x240 over SPI (LovyanGFX) | The same UI is drawn into a 320x240 canvas in PSRAM and copied to the 1280x720 panel at 3x, changed rows only (`SKIrf_Tab5_Display.h`). The remaining 320 px hold a native-resolution status panel: radios, GPS, run, battery |
| Touch | XPT2046 resistive + calibration | GT911 capacitive. There is no calibration, so the Settings row and the hold-to-calibrate gesture are gone |
| Orientation | 4 rotations | Still 4. Landscape (default) gives 960x720 plus a side panel; portrait gives 720x960 plus a bottom strip. Changing it restarts the Tab5 |
| Wi-Fi | C5, both bands, one after the other | C6 sweeps 2.4 GHz + C5 sweeps 5 GHz in parallel (`SKIrf_C5Link.h`) |
| BLE | C5 | C6 (through ESP-Hosted) |
| GPS | GPS header, pins 4/5 | PORT.A, G53/G54 |
| microSD | shared SPI with the display | Tab5 slot in SPI mode (SCK 43, MOSI 44, MISO 39, CS 42) |
| Buzzer | GPIO 26 | Tab5 speaker (`M5.Speaker.tone`) |
| WiGLE header | `model=NM-CYD-C5` | `model=M5Stack-Tab5, board=ESP32-P4+C6+C5` |

## Status

Both sketches compile cleanly against esp32 3.3.12, M5Unified/M5GFX (November 2026), TinyGPSPlus 1.1 and ArduinoJson 7. They have not yet been run on hardware. Things to check on the first run:

1. The Serial Monitor shows `=== READY ===`, and the UI fills the left 960x720 of the screen.
2. A tap lands where you touch. If touch is mirrored, report the Tab5 revision (GT911 or ST7123 touch).
3. The GPS panel goes from NO DATA to SEARCH within a few seconds of boot.
4. The 5 GHz row reads LINK with the C5 wired and powered.
5. On a run, the Serial Monitor prints `Sweep N: 2.4=… 5=… BLE=…` with non-zero 5 GHz counts.

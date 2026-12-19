/*
 * ============================================================
 *  SKIrf WARDRIVER  -  M5Stack Tab5  -  Beta 2 (port of the NM-CYD-C5 build)
 * ============================================================
 *  Copyright (C) 2026 SKIrf Labs.
 *  This program is free software: you can redistribute it and/or modify it
 *  under the terms of the GNU General Public License as published by the
 *  Free Software Foundation, either version 3 of the License, or (at your
 *  option) any later version. It comes with NO WARRANTY. See ../../LICENSE.
 *  SPDX-License-Identifier: GPL-3.0-or-later
 *
 *  Board:     M5Stack Tab5 (ESP32-P4 + ESP32-C6 Wi-Fi 6 / BLE, 5" 1280x720 MIPI-DSI, GT911)
 *             5 GHz comes from an ESP32-C5 on a UART (src/SKIrf_C5_RADIO, docs/TAB5.md)
 *  Arduino:   Tools > Board "M5Tab5" (esp32 by Espressif 3.3.x), PSRAM Enabled,
 *             Partition "Default (2 x 6.5 MB app, 3.6 MB SPIFFS)"
 *             (full settings and the command-line build: docs/TAB5.md)
 *
 *  This folder must contain:
 *    SKIrf_WARDRIVER_TAB5.ino     (this file)
 *    SKIrf_Tab5_Display.h         (M5GFX 3x canvas, GT911 touch, side panel)
 *    SKIrf_C5Link.h               (UART link to the ESP32-C5 5 GHz radio)
 *    SKIrf_Sprites.h              (vehicle pixel sprites)
 *    SKIrf_Icons.h                (Material Design icon masks)
 *    SKIrf_Fonts.h                (Saira Semi Condensed smooth fonts, SIL OFL 1.1)
 *
 *  Libraries: M5Unified, M5GFX (not SkiGfx), TinyGPSPlus, ArduinoJson
 *
 *  GPS     PORT.A Grove (G53 / G54) or G37 / G38, found by itself either way round;
 *          PORT.A 5 V switched on by M5.Power.setExtOutput
 *  Serial  over the USB-C port: build with "USB CDC On Boot: Enabled"
 *  C5 link M5-Bus G47 (pin 23) / G48 (pin 22) to the C5's GPIO 4 / 5, either way round
 *  SD      SPI on the microSD slot: SCK 43  MOSI 44  MISO 39  CS 42
 * ============================================================
 */

#include <Arduino.h>
#include <math.h>
#include <WiFi.h>
#include <WebServer.h>
// ESP32 Arduino 3.x TLS client (Espressif package required)
#include <NetworkClientSecure.h>
#include <mbedtls/base64.h>
#include <mbedtls/platform.h>
#define SKIRF_SECURE_CLIENT NetworkClientSecure
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <esp_wifi.h>

// Tab5: M5Unified / M5GFX. The UI draws into a 320x240 canvas shown at 3x.
#include "SKIrf_Tab5_Display.h"
#include "SKIrf_C5Link.h"
#include "SKIrf_EspNowBridge.h"  // Tab5: ESP-NOW for the cluster runs on the C5 (the P4 has none)
#include "SKIrf_HuntC6.h"        // Tab5: Bluetooth from HUNTR/SEEKR's C6 radio firmware, when that is on the C6
SkiHuntC6 huntC6;
#include "skirf_mesh.h"       // Core / Node / Solo cluster over ESP-NOW (Piglet-compatible)
#include <SPI.h>
#include <SD.h>
#include <LittleFS.h>
#include <FS.h>
#include <ArduinoJson.h>
#include <TinyGPSPlus.h>
#include <HardwareSerial.h>
#include <Preferences.h>

#include "SKIrf_Sprites.h"
#include "SKIrf_Icons.h"
#include "SKIrf_Fonts.h"
#include "SKIrf_HudFonts.h"  // Tab5 HUD theme: Orbitron for titles, buttons, big numbers
#include "SKIrf_Web.h"     // web portal page, fonts and logo (tools/web/make_web_assets.py)   // Saira Semi Condensed smooth fonts (SIL OFL 1.1)

// ---------------- USER CONFIG ----------------
#define SKIRF_VERSION      "Beta 2"          // shown on the boot screen
#define SKIRF_BUILD        "T5 build 13  2026-12-19"   // bump for every Tab5 release: boot screen + serial + portal
#define SKIRF_APP_RELEASE  "0.2.0-beta.2"    // written into every WiGLE CSV header
// This CYD's ST7789 shows R and B swapped on the glass. Every colour in the
// sketch goes through C565(r,g,b) below, so if a different panel ever shows
// red as blue, flip this ONE switch to 0 and all themes come out right.
#define SKIRF_PANEL_BGR    0   // Tab5 panel is RGB
// Wi-Fi regulatory country for scanning. "US" unlocks 5 GHz UNII-3
// (ch 149-165) which is where most US home routers live. Change if needed.
#define SKIRF_WIFI_COUNTRY "US"
// ---------------------------------------------

#define SD_CS      42
#define SD_SCK     43
#define SD_MOSI    44
#define SD_MISO    39
// 5 GHz: an ESP32-C5 on a UART (src/SKIrf_C5_RADIO) adds 5 GHz and the cluster's ESP-NOW.
// 0 = Tab5 on its own: 2.4 GHz + BLE, no 5 GHz anywhere in the UI, no cluster radio.
#ifndef SKIRF_TAB5_5GHZ
#define SKIRF_TAB5_5GHZ 1
#endif
#define WD_BANDS (SKIRF_TAB5_5GHZ ? 3 : 2)
#if SKIRF_TAB5_5GHZ
#define SKIRF_TAB5_BOARD "ESP32-P4+C6+C5"
#else
#define SKIRF_TAB5_BOARD "ESP32-P4+C6"
#endif
// 5 GHz radio link (ESP32-C5 running src/SKIrf_C5_RADIO). Side Ext.Port header.
#define SKIRF_C5_TX 47    // M5-Bus pin 23: Tab5 TX -> C5 RX (GPIO 4)
#define SKIRF_C5_RX 48    // M5-Bus pin 22: Tab5 RX <- C5 TX (GPIO 5); the link swaps them if needed
#define CAL_FILE   "/wardriver_cal.json"

// ---------- Pins and types ----------
// Types first so Arduino's auto-prototyper can emit waitForTap() etc.
struct CalPoint { int rawX, rawY; };
enum Screen { HOME_SCREEN, WARDRIVING_SCREEN, WD_MODE_SCREEN, GPS_SCREEN, SETTINGS_SCREEN, BRIGHTNESS_SCREEN, ORIENTATION_SCREEN, UI_COLOR_SCREEN, FILES_SCREEN, WIFI_SCREEN, WIFI_SCAN_SCREEN, WIFI_PASS_SCREEN, DISCLAIMER_SCREEN, GPS_PINS_SCREEN, GAME_STATS_SCREEN, PRO_SCREEN, PRO_SESSION_SCREEN, SUMMARY_SCREEN, STORAGE_SCREEN, UNIT_SCREEN, CLUSTER_SCREEN };
enum WdTransport { WD_XPORT_CAR = 0, WD_XPORT_MOTO = 1, WD_XPORT_WALK = 2 };
struct Rect { int x, y, w, h; };
struct StorageGeom { Rect card, flash, mode[3], test, move; int modeLabelX, modeLabelY, hintCx, hintY; };
// Animation lanes (see ANIMATION LANES)
enum LaneScene : uint8_t { SC_NONE = 0, SC_ROAD };
enum LaneRole : uint8_t { ROLE_HOME_A = 0, ROLE_HOME_B, ROLE_WD, ROLE_SPLASH_A, ROLE_SPLASH_B, ROLE_MISC };
struct LaneActor {
  const SkiSprite* spr; float x, speed, dist; bool right, active;
  uint8_t frame; int kind; uint16_t body; unsigned long nextSpawn;
};
struct Lane {
  bool on; int x, y, w, h; uint8_t scene, role; bool treadmill, goRight;
  float scroll; uint32_t tick; LaneActor a;
};
// Wardriving dashboard layout
struct Blip { uint8_t ang, rad, kind; unsigned long t; };
struct HomeGeo { Rect scope, lane, primary, sec[3], prof[3]; bool land; int nprof; };   // prof: Cockpit profile buttons
struct SetRow { const char* label; int8_t action; int8_t icon; };
struct DragState { bool down, drag; int x0, y0, s0; unsigned long last; };
typedef std::function<void(SkiGfx&, int idx, int x, int y, int w, int h)> RowFn;
struct StatLine { const char* lab; char val[28]; uint16_t col; };
struct GpsGeom { Rect card[6]; Rect compass; Rect sig; };
struct WdLayout { Rect status, hero, band[3], prog, gps, lane, side, btnMain, btnHome; bool land;
                  bool wide; Rect top, tile[4], wf, hits; int tiles; };   // wide: full-width "Spectrum" live run

// ---------- Fonts and colours ----------
// ---- Type scale (one family, anti-aliased). *_CAPS-style: UI fonts render all caps.
//   F_XS 11px captions/status  F_S 13px secondary  F_M 16px buttons/rows
//   F_L 22px titles/counts      F_XL 44px hero numbers
//   F_DS 14px / F_DK 20px mixed-case data (SSIDs, passwords, file names, keys)
lgfx::PointerWrapper fwXS, fwS, fwM, fwL, fwXL, fwDS, fwDK;
lgfx::VLWfont fntXS, fntS, fntM, fntL, fntXL, fntDS, fntDK;
const lgfx::IFont* F_XS = &fntXS;
const lgfx::IFont* F_S  = &fntS;
const lgfx::IFont* F_M  = &fntM;
const lgfx::IFont* F_L  = &fntL;
const lgfx::IFont* F_XL = &fntXL;
const lgfx::IFont* F_DS = &fntDS;
const lgfx::IFont* F_DK = &fntDK;
bool fontsReady = false;
const lgfx::IFont* fontHud[3][3] = {};   // [face][M, L, XL]
const lgfx::IFont* fontSaira[3] = {};
const lgfx::IFont* fontOrb[2] = {};
void initFonts() {
  if (fontsReady) return;
  fwXS = lgfx::PointerWrapper(VLW_XS, sizeof(VLW_XS)); fntXS.loadFont(&fwXS);
  fwS  = lgfx::PointerWrapper(VLW_S,  sizeof(VLW_S));  fntS.loadFont(&fwS);
  fwM  = lgfx::PointerWrapper(VLW_M,  sizeof(VLW_M));  fntM.loadFont(&fwM);
  fwL  = lgfx::PointerWrapper(VLW_L,  sizeof(VLW_L));  fntL.loadFont(&fwL);
  fwXL = lgfx::PointerWrapper(VLW_XL, sizeof(VLW_XL)); fntXL.loadFont(&fwXL);
  fwDS = lgfx::PointerWrapper(VLW_DS, sizeof(VLW_DS)); fntDS.loadFont(&fwDS);
  fwDK = lgfx::PointerWrapper(VLW_DK, sizeof(VLW_DK)); fntDK.loadFont(&fwDK);
  // Tab5: native-resolution twins of every font (SKIrf_Tab5Native.h)
  static lgfx::PointerWrapper nw[9];
  static lgfx::VLWfont nf[9];
  struct { const uint8_t* d; size_t n; const lgfx::IFont* logical; } tw[9] = {
    {VLWN_XS, sizeof(VLWN_XS), F_XS}, {VLWN_S, sizeof(VLWN_S), F_S}, {VLWN_M, sizeof(VLWN_M), F_M},
    {VLWN_L, sizeof(VLWN_L), F_L}, {VLWN_XL, sizeof(VLWN_XL), F_XL}, {VLWN_DS, sizeof(VLWN_DS), F_DS},
    {VLWN_DK, sizeof(VLWN_DK), F_DK}, {VLWN_ORB24, sizeof(VLWN_ORB24), &fonts::Orbitron_Light_24},
    {VLWN_ORB32, sizeof(VLWN_ORB32), &fonts::Orbitron_Light_32},
  };
  for (int i = 0; i < 9; i++) {
    nw[i] = lgfx::PointerWrapper(tw[i].d, tw[i].n);
    nf[i].loadFont(&nw[i]);
    skiFontPair(tw[i].logical, &nf[i]);
  }
  // Studio theme faces for M / L / XL (Orbitron, Teko, B612 Mono); the Saira twins are kept to switch back
  static lgfx::PointerWrapper hw[3][3];
  static lgfx::VLWfont hf[3][3];
  const uint8_t* hd[3][3] = { { HUDN_M, HUDN_L, HUDN_XL }, { TEKN_M, TEKN_L, TEKN_XL }, { B6N_M, B6N_L, B6N_XL } };
  size_t hn[3][3] = { { sizeof(HUDN_M), sizeof(HUDN_L), sizeof(HUDN_XL) }, { sizeof(TEKN_M), sizeof(TEKN_L), sizeof(TEKN_XL) },
                      { sizeof(B6N_M), sizeof(B6N_L), sizeof(B6N_XL) } };
  for (int f = 0; f < 3; f++)
    for (int i = 0; i < 3; i++) {
      hw[f][i] = lgfx::PointerWrapper(hd[f][i], hn[f][i]);
      hf[f][i].loadFont(&hw[f][i]);
      fontHud[f][i] = &hf[f][i];
    }
  for (int i = 0; i < 3; i++) fontSaira[i] = &nf[2 + i];
  fontOrb[0] = &nf[7]; fontOrb[1] = &nf[8];
  fontsReady = true;
}
// HUD on: Orbitron for buttons (M), titles (L) and hero numbers (XL); titles, numbers and the
// wordmark glow. Off: the Saira faces, no glow.
void hudFonts(bool on, int face = 0) {
  if (!fontsReady) return;
  if (face < 0 || face > 2) face = 0;
  skiFontSet(F_M, on ? fontHud[face][0] : fontSaira[0], false);
  skiFontSet(F_L, on ? fontHud[face][1] : fontSaira[1], on);
  skiFontSet(F_XL, on ? fontHud[face][2] : fontSaira[2], on);
  skiFontSet(&fonts::Orbitron_Light_24, fontOrb[0], on);
  skiFontSet(&fonts::Orbitron_Light_32, fontOrb[1], on);
}

// Panel-correct RGB565 from an intended on-glass colour.
constexpr uint16_t C565(uint8_t r, uint8_t g, uint8_t b) {
  return SKIRF_PANEL_BGR
    ? (uint16_t)(((uint16_t)(b & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (r >> 3))
    : (uint16_t)(((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (b >> 3));
}
constexpr uint16_t C565x(uint32_t rgb) { return C565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }

// Semantic colours (what you actually see on the glass)
static const uint16_t C_RED     = C565(255, 56, 56);
static const uint16_t C_GREEN   = C565(46, 224, 110);
static const uint16_t C_YELLOW  = C565(255, 214, 0);
static const uint16_t C_AMBER   = C565(255, 168, 0);
static const uint16_t C_ORANGE  = C565(255, 128, 0);
static const uint16_t C_CYAN    = C565(0, 214, 255);
static const uint16_t C_BLUE    = C565(48, 120, 255);
static const uint16_t C_VIOLET  = C565(170, 120, 255);
static const uint16_t C_WHITE   = 0xFFFF;
// Band colours used everywhere a capture is shown
// Band / state colours are derived from the theme accent at runtime (paletteRefresh)
uint16_t C_W24 = C565(80, 170, 255);   // 2.4 GHz
uint16_t C_W5  = C565(186, 128, 255);  // 5 GHz
uint16_t C_BLE = C565(0, 220, 200);    // Bluetooth LE
uint16_t C_OK  = C565(64, 240, 150);   // good / locked
uint16_t C_WARN = C565(255, 190, 90);  // waiting / weak
uint16_t C_BAD = C565(240, 92, 104);   // stop / error


void drawHomeScreen();
void drawWardrivingScreen();
void drawWdModeScreen();
void applyTransportProfile(int mode);
const char* wdTransportLabel(int m);
const char* wdTransportShort(int m);
const char* wdTransportTag(int m);

#define GPS_BAUD    9600
// Default: a GPS on G38 (GPS TX -> Tab5 RX) / G37. PORT.A (G53/G54) is tried as well, and the
// board swaps RX/TX by itself if the module is wired the other way round (see the GPS hunt).
int gpsRxPin = 38;
int gpsTxPin = 37;
int gpsPinEditRx = 38;
int gpsPinEditTx = 37;
bool gpsEditFocusRx = true;
int gpsPinsScroll = 0;
#define DEBOUNCE_DELAY 160

// Tab5: the whole UI draws into this canvas; SKIrf_Tab5_Display.h scales it onto the panel
SkiTab5Canvas tft;
SkiC5Link c5;                       // ESP32-C5 5 GHz radio over UART
void (*skiPanelDraw)(M5Canvas& g, int w, int h) = nullptr;
TinyGPSPlus gps;
// Satellites in view, from each constellation's GSV sentence (field 3). GGA only reports
// satellites USED in a fix, which is 0 until the first fix, so on its own it looks dead.
TinyGPSCustom gsvGP(gps, "GPGSV", 3), gsvGL(gps, "GLGSV", 3), gsvGB(gps, "GBGSV", 3), gsvBD(gps, "BDGSV", 3), gsvGA(gps, "GAGSV", 3), gsvGN(gps, "GNGSV", 3);
int gsvN[6] = {0, 0, 0, 0, 0, 0};
unsigned long gsvMs[6] = {0, 0, 0, 0, 0, 0};
// Link lock: once good sentences arrive on a pin/baud setting, the board stays there for good
bool gpsLinkLocked = false;
// The module's own text messages ($GPTXT / $GNTXT), e.g. ATGM336H "ANTENNA OPEN" / "ANTENNA OK"
char gpsLine[128]; int gpsLineLen = 0;
unsigned long gpsRelabelCount = 0;
// GPS bytes are moved from the UART into a 16 KB ring by a small task that runs every 5 ms,
// whatever the main loop is doing, so a slow screen, SD card or radio call can no longer
// overflow the UART and lose position sentences (about 22 s of data at 5 Hz fits).
static const uint32_t GPS_RING_SZ = 16384;
static uint8_t* gpsRing = nullptr;
static volatile uint32_t gpsRingHead = 0, gpsRingTail = 0;
volatile uint32_t gpsRingDrops = 0, gpsUartErrs = 0;
#ifndef SKIRF_HOST_PREVIEW
static SemaphoreHandle_t gpsPortMux = nullptr;
#endif
// live link health for the GPS screen (5 s window)
unsigned long gpsWinStart = 0, gpsWinPos = 0, gpsWinFix = 0, gpsWinFail0 = 0, gpsWinLost0 = 0, gpsLoopMaxMs = 0, gpsLoopLastMs = 0;
int gpsNavModeSent = -1;   // CASIC $PCAS11 dynamic model last sent (-1 = not yet on this port)
double gpsRawLat = 0, gpsRawLng = 0; unsigned long gpsMovedMs = 0;   // last time the module reported a different position
int gpsDiagFixPct = -1; unsigned long gpsDiagBad = 0, gpsDiagLost = 0, gpsDiagLag = 0;   // GGA/RMC sentences whose talker (BD, GQ, ...) TinyGPS++ would have dropped
char gpsTxt[40] = "";
char gpsAnt[8] = "";        // "OK", "OPEN", "SHORT" or "" (module does not report it)
unsigned long gpsTxtMs = 0;
int gpsInView = 0;
uint32_t gpsCharsAtOpen = 0, gpsPassAtOpen = 0;   // TinyGPS counters when the port was last (re)opened
unsigned long gpsDiagMs = 0;
HardwareSerial gpsSerial(1);
uint32_t gpsBaudNow = 9600;
uint32_t gpsChars = 0;
unsigned long gpsLastByteMs = 0;
unsigned long gpsLastHuntMs = 0;
int gpsHuntStep = 0;
bool gpsPinsSwapped = false;


bool highContrast = false;
uint16_t accentColor = C565(64, 240, 150);
// WDGWars dual theme: pink chrome + cyan text
bool wdgwTheme = false;
// ---- HUD theme (designed in the Tab5 theme studio; colours are on-glass RGB) ----
struct SkiTheme {
  uint8_t bg[3], panel[3], text[3], muted[3], accent[3], line[3], band24[3], band5[3], ble[3];
  uint8_t radius, lineW, chamfer;   // native px
  uint8_t glow, scanlines, grid;    // 0..255
  uint8_t gridSize, animFps;
  uint8_t texture;   // backdrop: 0 none, 1 grid, 2 carbon fibre
  uint8_t layout;    // pages: 0 HUD (classic home/settings), 1 Spectrum, 2 Cockpit, 3 Race
  uint8_t face;      // titles / buttons / numbers: 0 Orbitron, 1 Teko, 2 B612 Mono
};
static const SkiTheme SKI_THEME_HUD = {
  { 7, 10, 9 }, { 14, 20, 18 }, { 226, 236, 230 }, { 111, 130, 121 },
  { 255, 106, 43 }, { 36, 49, 44 },
  { 89, 240, 192 }, { 255, 106, 43 }, { 154, 168, 255 },
  5, 2, 19,
  128, 0, 128,
  48, 30,
  1, 0, 0,        // grid, HUD pages, Orbitron
};
// Spectrum: instrument-panel look from the studio (cyan / magenta / lime, finer grid, no glow).
// Its faint scanlines are not drawn on the device: on this dark ground they would need a
// full-screen pass for almost no visible change.
static const SkiTheme SKI_THEME_SPECTRUM = {
  { 11, 14, 19 }, { 19, 25, 34 }, { 238, 243, 247 }, { 125, 138, 153 },   // bg, panel, text, muted
  { 47, 224, 255 }, { 34, 44, 56 },                                       // accent, line
  { 47, 224, 255 }, { 255, 63, 164 }, { 182, 255, 59 },                   // 2.4 GHz, 5 GHz, BLE
  14, 3, 18,      // radius, line width, chamfer (px)
  0, 31, 102,     // glow, scanlines, grid (0-255)
  32, 50,         // grid size (px), animation fps
  1, 1, 0,        // grid, Spectrum pages, Orbitron
};
// Cockpit: fighter MFD - green phosphor, square frames, edge buttons, tapes and a B-scope.
static const SkiTheme SKI_THEME_COCKPIT = {
  { 2, 6, 4 }, { 6, 16, 10 }, { 191, 255, 208 }, { 79, 138, 97 },   // bg, panel, text, muted
  { 61, 255, 122 }, { 20, 58, 34 },                                 // accent, line
  { 61, 255, 122 }, { 79, 227, 255 }, { 255, 210, 61 },             // 2.4 GHz, 5 GHz, BLE
  0, 2, 0,        // radius, line width, chamfer (px)
  89, 15, 0,      // glow, scanlines, texture strength (0-255)
  48, 30,         // texture size (px), animation fps
  0, 2, 2,        // no texture, Cockpit pages, B612 Mono
};
// Race: race-car dash - carbon fibre, rounded panels, shift lights, timing tower.
static const SkiTheme SKI_THEME_RACE = {
  { 10, 10, 11 }, { 22, 22, 25 }, { 245, 245, 245 }, { 139, 142, 149 },   // bg, panel, text, muted
  { 255, 42, 31 }, { 43, 44, 49 },                                        // accent, line
  { 43, 217, 107 }, { 255, 204, 0 }, { 58, 160, 255 },                    // 2.4 GHz, 5 GHz, BLE
  10, 3, 0,       // radius, line width, chamfer (px)
  191, 0, 51,     // glow, scanlines, texture strength (0-255)
  60, 30,         // texture size (px), animation fps
  2, 3, 1,        // carbon fibre, Race pages, Teko
};
bool hudTheme = true;     // a studio theme is on (default); Settings > Theme switches back to the colour themes
uint8_t studioIdx = 0;    // which studio theme: 0 HUD, 1 Spectrum, 2 Cockpit, 3 Race
#define STUDIO_N 4
static const SkiTheme* const STUDIO_THEMES[STUDIO_N] = { &SKI_THEME_HUD, &SKI_THEME_SPECTRUM, &SKI_THEME_COCKPIT, &SKI_THEME_RACE };
static const char* const STUDIO_NAMES[STUDIO_N] = { "HUD", "Spectrum", "Cockpit", "Race" };
#define studioTheme() (*STUDIO_THEMES[studioIdx < STUDIO_N ? studioIdx : 0])   // (macro: Arduino prototypes would precede SkiTheme)
const char* studioName() { return STUDIO_NAMES[studioIdx < STUDIO_N ? studioIdx : 0]; }
extern bool proMode;
// Page style of the active theme: 0 classic (HUD, colour themes, Pro), 1 Spectrum, 2 Cockpit, 3 Race
uint8_t pageStyle() { return (hudTheme && !proMode) ? studioTheme().layout : 0; }
bool specLayout() { return pageStyle() != 0; }   // a studio layout: its own full-width home + settings
const char* bootResetNote = nullptr;   // set at boot after a crash, watchdog or brownout
uint16_t wdgwChrome = C565(255, 32, 160); // hot pink
uint16_t wdgwText   = C565(0, 255, 255);  // electric cyan
int brightness = 255;
int preferredRotation = 0;  // default portrait so first-boot cal fits

// Affine touch: screen = A*rawX + B*rawY + D
float calAx = 0, calBx = 0, calDx = 0;
float calAy = 0, calBy = 0, calDy = 0;
bool calAffineOk = false;
uint16_t lgfxCal[8] = {0};
bool lgfxCalOk = false;
int calXMin = 200, calXMax = 3900;
int calYMin = 200, calYMax = 3900;
bool calLoaded = false;
Preferences calPrefs;

// ---- cluster role (Solo / Core / Node), saved apart from the other settings ----
uint8_t unitRole = UNIT_SOLO;
bool meshFailed = false;            // the cluster radio would not start this run
uint32_t meshCoreDropNoGps = 0;     // rows from nodes that arrived while this Core had no GPS fix

void meshLoadPrefs() {
  Preferences mp;
  if (!mp.begin("skirf_mesh", false)) return;
  uint8_t u = mp.getUChar("unit", UNIT_SOLO);
  unitRole = (u <= UNIT_NODE) ? u : UNIT_SOLO;
  uint8_t d = mp.getUChar("def", NR_BOTH);
  meshDefRole = (d <= NR_BLE) ? d : NR_BOTH;
  meshRosterN = 0;
  size_t len = mp.getBytesLength("roster");
  if (len && len % sizeof(MeshRosterEntry) == 0 && len / sizeof(MeshRosterEntry) <= MESH_ROSTER_N) {
    mp.getBytes("roster", meshRoster, len);
    meshRosterN = (uint8_t)(len / sizeof(MeshRosterEntry));
  }
  mp.end();
}

void meshSavePrefs() {
  Preferences mp;
  if (!mp.begin("skirf_mesh", false)) return;
  mp.putUChar("unit", unitRole);
  mp.putUChar("def", meshDefRole);
  if (meshRosterN) mp.putBytes("roster", meshRoster, meshRosterN * sizeof(MeshRosterEntry));
  else mp.remove("roster");
  mp.end();
}
int calRotation = 0;

double gpsLat = 0.0, gpsLng = 0.0, gpsAlt = 0.0;
int gpsSats = 0;
bool gpsValid = false;
double gpsCourse = 0.0, gpsSpeed = 0.0;

bool wardriveActive = false;
String wardriveFile = "";
unsigned long lastWardriveScan = 0;
const unsigned long WARDRIVE_INTERVAL = 8000;

// ---------- Globals: ride profile, state ----------
// Transport profile chosen before a run (Home → WARDRIVE → picker)
int wdTransport = WD_XPORT_CAR;
unsigned long wdSweepMs = 8000;
bool wdDoWifi = true;
bool wdDoBle = true;
int  wdBleDuty = 1;          // 0 LOW  1 BAL  2 HIGH
int  wdChanFilter = 0;       // 0 ALL  1 2.4  2 5  3 1-6-11
int  wdWifiRssiMin = -98;
int  wdWifiRssiMax = -20;
int  wdBleRssiMin  = -100;
int  wdBleRssiMax  = -20;
bool wdGpsGate = true;
int  wdGpsMinSats = 4;

const char* wdTransportLabel(int m) {
  int v = (m < 0) ? wdTransport : m;
  if (v == WD_XPORT_MOTO) return "Motorcycle";
  if (v == WD_XPORT_WALK) return "Walk / bike";
  return "Car";
}
const char* wdTransportShort(int m) {
  int v = (m < 0) ? wdTransport : m;
  if (v == WD_XPORT_MOTO) return "MOTO";
  if (v == WD_XPORT_WALK) return "WALK";
  return "CAR";
}
const char* wdTransportTag(int m) {
  int v = (m < 0) ? wdTransport : m;
  if (v == WD_XPORT_MOTO) return "M";
  if (v == WD_XPORT_WALK) return "W";
  return "C";
}

int wardriveWifiCount = 0;
int wardriveWifi24Count = 0;
int wardriveWifi5Count = 0;
int wardriveBleCount = 0;
int sessionWifiTotal = 0;
int sessionWifi24Total = 0;
int sessionWifi5Total = 0;
int sessionBleTotal = 0;
int scanPhase = 0; // 0 idle 1 wait24 2 wait5 3 ble

// ---------- PRO MODE (operator console) ----------
bool proMode = false;
bool proWifiOn = true;
bool proBleOn = true;
int  proBleDuty = 1;          // 0 LOW  1 BAL  2 HIGH
int  proIntervalMs = 8000;    // sweep cadence
int  proWifiRssiMin = -95;
int  proWifiRssiMax = -25;
int  proBleRssiMin  = -100;
int  proBleRssiMax  = -25;
bool proGpsGate = false;      // log only with a fix
bool proSkipOpen = false;     // skip open ESS
bool proDedupe = true;        // unique BSSID / BLE addr per session
int  proChanMode = 0;         // 0 ALL  1 2.4  2 5  3 1-6-11
int  proAccMode = 0;          // 0 OFF  1 HDOP<=5  2 HDOP<=2  3 SATS>=6
int  proScroll = 0;
struct ProHit {
  char name[18];
  int rssi;
  char kind; // W or B
  uint8_t band; // 1 = 2.4 GHz, 2 = 5 GHz, 3 = BLE (0 unknown)
};
#define PRO_HITS 8
ProHit proHits[PRO_HITS];
uint8_t proHitN = 0;
uint8_t proHitHead = 0;
int  proSweepCount = 0;
unsigned long proLastSweepMs = 0;
int  proRssiSeenMin = 0;
int  proRssiSeenMax = -127;
uint16_t proCyan  = C565(0, 255, 0);     // signal green
uint16_t proAmber = C565(255, 160, 0);   // brass
uint16_t proPink  = C565(80, 136, 56);   // drab
uint16_t proText  = C565(198, 196, 176); // sand
uint16_t proSteel = C565(104, 104, 104); // faded OD
uint16_t proFrame = C565(0, 148, 0);     // olive bezel

BLEScan* pBLEScan = nullptr;

unsigned long lastGPSUpdate = 0;
int homeStatusPhase = 0;
unsigned long lastHomeStatusSwap = 0;
String homeTickerText = "";
int homeTickerX = 0;
unsigned long lastHomeTickerMove = 0;


unsigned long lastTouchTime = 0;
bool wasTouching = false;
bool touchIgnoreUntilUp = false;  // ignore held finger after navigation
int fileArmDelete = 0; // 0 none  1 selected  2 all

// Soft AP for web access (1 minute on boot)
WebServer server(80);
bool apActive = false;
bool portalCountdownActive = false;
unsigned long portalStartMs = 0;
int portalLastSec = -1;
bool returnToDevice = false;
int gameStatsScroll = 0;
unsigned long apStartTime = 0;
const unsigned long AP_DURATION = 60000;  // 1 minute
static const int proRowCount = 15;
int settingsScroll = 0;
int disclaimerScroll = 0;
int colorScroll = 0;
int fileBrowserCount = 0;
int fileBrowserScroll = 0;
int wifiScanCount = 0;
int wifiScanScroll = 0;
String wifiScanSSID[20];
int wifiScanRSSI[20];
String pendingSSID = "";
String pendingPass = "";

#define MAX_LOG_FILES 120
bool fileSelected[MAX_LOG_FILES];
// Log-name lists live in PSRAM: seven 120-entry String arrays used to sit in on-chip RAM for
// good, and the radios ran out of it (Wi-Fi or Bluetooth would not start during a run).
String* psStringArray(size_t n) {
  void* m = heap_caps_calloc(n, sizeof(String), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!m) m = calloc(n, sizeof(String));
  String* a = (String*)m;
  for (size_t i = 0; i < n; i++) new (&a[i]) String();
  return a;
}
String* fileNames = nullptr;    // allocated in setup(): PSRAM is not ready for global initialisers
String* upJobFiles = nullptr;   // logs queued for an upload started from the portal
String* logNameScratch() { static String* s = nullptr; if (!s) s = psStringArray(MAX_LOG_FILES); return s; }
// Free the name strings (their text sits in on-chip RAM) before a run needs the memory.
void freeLogNameLists();

int uploadOneCsvToWdg(const String& path);
void doWdgUploadFromDevice();
bool tryConnectHomeWifi(uint32_t timeoutMs = 12000);
int uploadOneCsvToWigle(const String& path);
void doWigleUploadFromDevice();
void drawFilesScreen();
void drawWifiScreen();
void drawDisclaimerScreen();

void drawWifiScanScreen();
void drawWifiPassScreen();
void doWifiScan();

void loadCsvFileList();



// Home WiFi (station) credentials — saved on SD
String homeSSID = "";
String lastWdgError = "", lastWigleError = "";   // reason the last upload of a file failed
unsigned long homeLanGraceMs = 0;   // when the board joined the home network (keeps it up a while for the portal page)
String wifiFailReason = "";   // why the last Wi-Fi scan or join failed (shown on screen)
String homePass = "";
bool homeWifiConnected = false;
bool userWantsHomeWifi = false;  // only connect when user taps CONNECT/JOIN
bool bootSplashActive = false;


String homeWifiIP = "";
unsigned long lastHomeWifiAttempt = 0;
const unsigned long HOME_WIFI_RETRY = 30000;
#define WIFI_CFG_FILE "/wifi_cfg.json"
bool sdReady = false;
bool logUseLittleFS = false;
String wdgApiKey = "";
String wigleApiName = "";
String wigleApiToken = "";

// Cached WDGWars /api/me stats
String wdgMeUser = "";
String wdgMeGang = "";
String wdgMeStatus = "Not loaded";
long wdgMeWifi = 0, wdgMeBle = 0, wdgMeAircraft = 0, wdgMeMesh = 0, wdgMeTotal = 0;
long wdgMeToday = 0, wdgMe7d = 0;
bool wdgMeOk = false;



Screen currentScreen = HOME_SCREEN;
Screen filesReturnTo = SETTINGS_SCREEN;   // Logs can be opened from Home or Settings


SET_LOOP_TASK_STACK_SIZE(24 * 1024);   // deep draw paths (canvases, glowing text) inside touch handlers
// Crash breadcrumb: the step the main loop is in, kept across a software reset and shown on
// the boot screen after a crash ("Last restart: crash (panic) at wd tile").
#include <esp_attr.h>
__NOINIT_ATTR char skiCrumb[24];
__NOINIT_ATTR uint32_t skiCrumbMagic;
#define CRUMB(s) do { strncpy(skiCrumb, (s), sizeof(skiCrumb) - 1); skiCrumb[sizeof(skiCrumb) - 1] = 0; skiCrumbMagic = 0x5C1C0DE5; } while (0)

// ---- Tap click: every button answers a press with the same short click ----
// Buttons, lists, cards and keys record their area as they are drawn; a new press inside one
// clicks at once. The list is cleared whenever a page clears the whole screen.
struct TapZone { int16_t x, y, w, h; };
TapZone tapZones[48];
int tapZoneN = 0;
unsigned long tapClickMs = 0;
void tapZonesClear() { tapZoneN = 0; }
// Every page starts by clearing the screen: reset the tap areas, and give the live run the
// full width (the side panel comes back on any other page).
extern bool titleHasStatus;
void pageClear() {
  tapZoneN = 0;
  titleHasStatus = false;   // only pages that draw a title bar (drawTitleBar) get the status dots
  tft.setWide(currentScreen == WARDRIVING_SCREEN ||
              (specLayout() && (currentScreen == HOME_SCREEN || currentScreen == SETTINGS_SCREEN)));
}
void tapZone(int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  for (int i = 0; i < tapZoneN; i++)
    if (tapZones[i].x == x && tapZones[i].y == y && tapZones[i].w == w && tapZones[i].h == h) return;
  if (tapZoneN == 48) { memmove(tapZones, tapZones + 1, sizeof(TapZone) * 47); tapZoneN = 47; }
  tapZones[tapZoneN++] = { (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
}
void tapClick(int x, int y) {
  for (int i = 0; i < tapZoneN; i++) {
    const TapZone& z = tapZones[i];
    if (x >= z.x - 4 && x <= z.x + z.w + 4 && y >= z.y - 4 && y <= z.y + z.h + 4) {
      M5.Speaker.tone(2600, 14);   // non-blocking
      tapClickMs = millis();
      return;
    }
  }
}

void beep(int times = 1, int duration = 45) {
  // a single short beep right after the tap click is the same acknowledgement: skip it
  if (times == 1 && duration <= 45 && millis() - tapClickMs < 200) return;
  for (int i = 0; i < times; i++) {
    M5.Speaker.tone(2200, duration);
    delay(duration + 12);
  }
}

void setBrightness(int val) {
  brightness = constrain(val, 12, 255);
  // Do NOT digitalWrite(BL) here — that pins the pin HIGH and kills PWM.
  tft.setBrightness((uint8_t)brightness);
}

#define TC(a) C565(a[0], a[1], a[2])
uint16_t getAccent() {
  if (proMode) return proFrame;
  if (hudTheme) return TC(studioTheme().accent);
  return wdgwTheme ? wdgwChrome : accentColor;
}
uint16_t getTextAccent() {
  if (proMode) return proText;
  if (hudTheme) return TC(studioTheme().accent);
  return wdgwTheme ? wdgwText : accentColor;
}
uint16_t getBtnFill() { return TFT_BLACK; }  // sentinel: "normal" button
bool isPortrait() { return (tft.getRotation() % 2 == 0); }

// ================= SKIrf UI KIT =================
// Design tokens (intended on-glass colours; C565 makes them panel-correct)
// "Night drive" palette: flat surfaces, no outlines; spacing separates things.
uint16_t UI_CARD  = C565(19, 22, 29);    // flat surface
uint16_t UI_CARD2 = C565(30, 35, 45);    // raised / selected surface
uint16_t UI_LINE  = C565(37, 42, 53);    // dividers only
uint16_t UI_MUTE  = C565(128, 137, 152); // secondary text
uint16_t UI_DIM   = C565(74, 81, 94);    // tertiary text
uint16_t UI_TEXT  = C565(234, 238, 243); // primary text
uint16_t C_NEW    = C565(255, 181, 71);  // "fresh catch" badge

// ---- Palette: every neutral and state colour is derived from the accent hue so
// each theme reads as one family (tinted greys, analogous band colours).
void rgbOf565(uint16_t c, uint8_t &r, uint8_t &g, uint8_t &b) {
  uint8_t hi = (c >> 11) << 3, mi = ((c >> 5) & 63) << 2, lo = (c & 31) << 3;
  if (SKIRF_PANEL_BGR) { r = lo; g = mi; b = hi; } else { r = hi; g = mi; b = lo; }
}
void rgbToHsv(uint8_t r8, uint8_t g8, uint8_t b8, float &h, float &s, float &v) {
  float r = r8 / 255.0f, g = g8 / 255.0f, b = b8 / 255.0f;
  float mx = max(r, max(g, b)), mn = min(r, min(g, b)), d = mx - mn;
  v = mx; s = mx > 0 ? d / mx : 0;
  if (d <= 0.0001f) h = 0;
  else if (mx == r) h = 60.0f * fmodf((g - b) / d, 6.0f);
  else if (mx == g) h = 60.0f * ((b - r) / d + 2.0f);
  else h = 60.0f * ((r - g) / d + 4.0f);
  if (h < 0) h += 360.0f;
}
uint16_t hsv565(float h, float s, float v) {
  h = fmodf(h + 720.0f, 360.0f);
  s = constrain(s, 0.0f, 1.0f); v = constrain(v, 0.0f, 1.0f);
  float c = v * s, x = c * (1 - fabsf(fmodf(h / 60.0f, 2.0f) - 1)), m = v - c;
  float r, g, b;
  if (h < 60) { r = c; g = x; b = 0; } else if (h < 120) { r = x; g = c; b = 0; }
  else if (h < 180) { r = 0; g = c; b = x; } else if (h < 240) { r = 0; g = x; b = c; }
  else if (h < 300) { r = x; g = 0; b = c; } else { r = c; g = 0; b = x; }
  return C565((uint8_t)((r + m) * 255), (uint8_t)((g + m) * 255), (uint8_t)((b + m) * 255));
}
uint16_t getAccent();
uint16_t blend565(uint16_t a, uint16_t b, uint8_t t);
// Push the HUD theme into the display layer (backdrop, grid, chamfers, glow, fonts)
void hudApply() {
  static int last = -1;
  bool on = hudTheme && !proMode;
  if (on) {
    const SkiTheme& t = studioTheme();
    skiHud.bg = TC(t.bg);
    skiHud.grid = blend565(TC(t.bg), TC(t.line), t.grid);
    skiHud.gridSize = t.gridSize;
    skiHud.cut = t.chamfer;
    skiHud.radius = t.radius;
    skiHud.lw = t.lineW;
    skiHud.glow = t.glow;
    skiHud.tex = t.texture;
    if (t.texture == 2) skiCarbonBuild(t.gridSize, t.grid);
  }
  skiHud.on = on;
  int key = on ? 1 + studioTheme().face : 0;
  if (key != last) { last = key; hudFonts(on, on ? studioTheme().face : 0); }
}
void paletteRefresh() {
  hudApply();
  if (skiHud.on) {
    const SkiTheme& t = studioTheme();
    UI_CARD  = TC(t.panel);
    UI_CARD2 = blend565(TC(t.panel), TC(t.text), 22);
    UI_LINE  = TC(t.line);
    UI_TEXT  = TC(t.text);
    UI_MUTE  = TC(t.muted);
    UI_DIM   = blend565(TC(t.bg), TC(t.muted), 170);
    C_W24 = TC(t.band24);
    C_W5  = TC(t.band5);
    C_BLE = TC(t.ble);
    C_NEW = blend565(TC(t.accent), TFT_WHITE, 120);
    C_OK  = TC(t.band24);
    C_WARN = C565(255, 196, 64);
    C_BAD  = C565(255, 64, 88);
    return;
  }
  uint8_t r, g, b;
  rgbOf565(getAccent(), r, g, b);
  float h, s, v;
  rgbToHsv(r, g, b, h, s, v);
  bool grey = s < 0.18f;          // Chrome / white accent: use a cool steel family
  if (grey) { h = 212; s = 0.30f; }
  float ts = min(s, 1.0f);
  UI_CARD  = hsv565(h, ts * 0.30f, 0.115f);
  UI_CARD2 = hsv565(h, ts * 0.30f, 0.185f);
  UI_LINE  = hsv565(h, ts * 0.26f, 0.235f);
  UI_TEXT  = hsv565(h, ts * 0.05f, 0.95f);
  UI_MUTE  = hsv565(h, ts * 0.16f, 0.62f);
  UI_DIM   = hsv565(h, ts * 0.18f, 0.40f);
  float bs = grey ? 0.50f : max(0.45f, ts * 0.80f), bv = max(0.88f, v);
  C_W24 = grey ? hsv565(205, bs, bv) : getAccent();
  C_W5  = hsv565(h + 42, bs, bv);
  C_BLE = hsv565(h - 42, bs, bv);
  C_NEW = hsv565(h, grey ? 0.12f : ts * 0.32f, 1.0f);        // pale accent badge
  C_OK  = grey ? hsv565(150, 0.55f, 0.92f) : getAccent();
  C_WARN = hsv565(38, 0.62f, 1.0f);
  C_BAD  = hsv565(354, 0.60f, 0.94f);
}

bool useChromeHud() { return true; }

// Channel-wise blend: t=0 -> a, t=255 -> b. Works for RGB or BGR packing.
uint16_t blend565(uint16_t a, uint16_t b, uint8_t t) {
  uint32_t hiA = a >> 11, miA = (a >> 5) & 63, loA = a & 31;
  uint32_t hiB = b >> 11, miB = (b >> 5) & 63, loB = b & 31;
  uint32_t hi = (hiA * (255 - t) + hiB * t + 127) / 255;
  uint32_t mi = (miA * (255 - t) + miB * t + 127) / 255;
  uint32_t lo = (loA * (255 - t) + loB * t + 127) / 255;
  return (uint16_t)((hi << 11) | (mi << 5) | lo);
}

uint16_t uiCardFill() {
  if (proMode) return C565(10, 20, 10);
  if (wdgwTheme) return C565(30, 12, 34);
  return UI_CARD;
}
uint16_t blendColor(uint16_t col, uint8_t lvl) { return blend565(TFT_BLACK, col, lvl); }
uint16_t uiRaisedFill() { return blend565(uiCardFill(), TFT_WHITE, 18); }
// Readable ink on top of an arbitrary fill colour
uint16_t inkOn(uint16_t bg) {
  uint32_t a = bg >> 11, b = (bg >> 5) & 63, c = bg & 31;
  uint32_t lum = a * 2 + b * 2 + c * 2;   // channel order agnostic, rough
  if (skiHud.on) return lum > 100 ? skiHud.bg : UI_TEXT;   // HUD: dark caps on solid accent
  return lum > 150 ? C565(8, 10, 14) : UI_TEXT;
}
// Border colour for normal (non-hot) cards/buttons
uint16_t uiBorder() {
  return uiCardFill();   // v3: no outlines — kept for callers that still pass a border
}

void uiResetFont() {
  tft.setFont(F_XS);
  tft.setFont(F_XS);
  tft.setTextSize(1);
}

// ---------- Material icons (4-bit alpha masks from SKIrf_Icons.h) ----------
const SkiIcon* iconSet(int size) {
  if (size >= 26) return ICONS_26;
  if (size >= 20) return ICONS_20;
  return ICONS_14;
}
// Draw icon `id` with its top-left at x,y, anti-aliased against `bg`.
void drawIconOn(SkiGfx &g, int id, int size, int x, int y, uint16_t fg, uint16_t bg) {
  if (id < 0 || id >= ICON_COUNT) return;
  g.drawIconMask(id, iconSet(size)[id].n, x, y, fg, bg);   // Tab5: native-resolution mask
}
void drawIcon(int id, int size, int x, int y, uint16_t fg, uint16_t bg) {
  drawIconOn(tft, id, size, x, y, fg, bg);
}

// Map a button label to a fitting icon (so every screen gets icons for free)
int iconForLabel(const char* l) {
  if (!l) return -1;
  struct M { const char* k; int id; };
  static const M m[] = {
    {"HOME", ICON_HOME}, {"BACK", ICON_BACK}, {"START", ICON_PLAY}, {"STOP", ICON_STOP},
    {"SAVE", ICON_CHECK}, {"JOIN", ICON_CHECK}, {"DONE", ICON_CHECK}, {"REFRESH", ICON_REFRESH},
    {"RESCAN", ICON_REFRESH}, {"DELETE", ICON_TRASH}, {"CONFIRM", ICON_ALERT}, {"WIGLE", ICON_UPLOAD},
    {"WDGW", ICON_UPLOAD}, {"CONNECT", ICON_WIFI}, {"FIND NET", ICON_RADAR}, {"OFFLINE", ICON_STOP}, {"SKIP", ICON_PLAY},
    {"ALL", ICON_CHECK}, {"NONE", ICON_CHECK}, {"TAP TO STOP", ICON_ALERT}, {"RESUME", ICON_PLAY},
  };
  for (const M &e : m) if (strcmp(l, e.k) == 0) return e.id;
  return -1;
}

int iconForTitle(const char* t) {
  if (!t) return ICON_RADAR;
  struct M { const char* k; int id; };
  static const M m[] = {
    {"WARDRIVER", ICON_RADAR}, {"WARDRIVING", ICON_RADAR}, {"TRANSPORT", ICON_CAR}, {"GPS", ICON_SATELLITE},
    {"SETTINGS", ICON_COG}, {"BRIGHTNESS", ICON_BRIGHTNESS}, {"UI COLOR", ICON_PALETTE},
    {"ORIENTATION", ICON_ROTATE}, {"FILES", ICON_FOLDER}, {"WIFI", ICON_WIFI}, {"SELECT WIFI", ICON_WIFI},
    {"PASSWORD", ICON_WIFI}, {"DISCLAIMER", ICON_ALERT}, {"GPS PINS", ICON_PIN}, {"STORAGE", ICON_FOLDER}, {"WDGW STATS", ICON_TROPHY},
    {"PRO CONSOLE", ICON_SHIELD}, {"SESSION", ICON_SHIELD}, {"UPLOAD", ICON_UPLOAD}, {"WEB PORTAL", ICON_PORTAL},
    {"SESSION REPORT", ICON_TROPHY}, {"TOUCH CAL", ICON_TAP},
  };
  for (const M &e : m) if (strcmp(t, e.k) == 0) return e.id;
  return ICON_RADAR;
}

void uiDrawLabel(int cx, int cy, int maxW, const char* label,
                 uint16_t tc, uint16_t bg, bool bold = true) {
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(tc, bg);
  tft.setTextSize(1);
  if (bold) {
    tft.setFont(F_M);
    int tw = tft.textWidth(label ? label : "");
    if (tw > maxW - 10) tft.setFont(F_S);
  } else {
    tft.setFont(F_S);
  }
  tft.drawString(label ? label : "", cx, cy);
  uiResetFont();
}

// Rounded card with a soft top highlight and optional accent rail
void uiCardOn(SkiGfx &g, int x, int y, int w, int h, uint16_t border, bool rail, uint16_t fill) {
  if (&g == &tft) tapZone(x, y, w, h);
  (void)rail;
  // Emphasis (accent "border") is shown as a lifted surface, not an outline
  bool lift = (border == getAccent() || border == C_GREEN);
  if (skiHud.on) {   // HUD: chamfered panel with a hairline edge; emphasis = accent edge
    g.hudPanel(x, y, w, h, lift ? blend565(fill, getAccent(), 26) : fill, lift ? getAccent() : UI_LINE);
    return;
  }
  g.fillRoundRect(x, y, w, h, 10, lift ? blend565(fill, TFT_WHITE, 16) : fill);
}
void uiCard(int x, int y, int w, int h, uint16_t border, bool rail = true) {
  uiCardOn(tft, x, y, w, h, border, rail, uiCardFill());
}

// Status pill, optional 14px icon at the left
void uiPill(int x, int y, int w, int h, const char* label,
            uint16_t border, uint16_t tc, bool lit = false, int icon = -1) {
  (void)icon; (void)lit;
  uint16_t fill = uiCardFill();
  if (skiHud.on) {   // HUD tag: small chamfer, square status light
    tft.fillRect(x, y, w, h, TFT_BLACK);
    tft.hudPanel(x, y, w, h, fill, blend565(fill, border, 120), 9);
    tft.fillRect(x + 7, y + h / 2 - 2, 4, 4, border);
  } else {
    tft.fillRoundRect(x, y, w, h, h / 2, fill);
    tft.fillCircle(x + 9, y + h / 2, 3, border);
  }
  tft.setFont(F_XS);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(tc, fill);
  tft.drawString(label ? label : "", x + 17, y + h / 2);
  uiResetFont();
}



// Main button. fill: getBtnFill()=normal, TFT_GREEN/C_GREEN=go, C_RED=danger, C_AMBER=warn
// Turn "CHOOSE NET" into "Choose net" (keeps a few proper names intact)
void niceLabel(const char* in, char* out, size_t n) {
  struct M { const char* k; const char* v; };
  static const M m[] = {
    {"WIGLE", "WiGLE"}, {"WDGW", "WDGW"}, {"TAP TO STOP", "Tap to stop"}, {"FIND NET", "Networks"},
    {"OFFLINE", "Disconnect"}, {"BACK", "Back"}, {"HOME", "Home"}, {"CONFIRM", "Confirm"}, {"NONE", "None"},
    {"GPS", "GPS"}, {"LOGS", "Logs"}, {"DELETE", "Delete"}, {"REFRESH", "Refresh"}, {"RESCAN", "Scan again"},
  };
  for (const M &e : m) if (strcmp(in, e.k) == 0) { snprintf(out, n, "%s", e.v); return; }
  size_t i = 0;
  bool start = true;
  for (; in[i] && i + 1 < n; i++) {
    char c = in[i];
    out[i] = start ? c : (char)tolower(c);
    start = false;
  }
  out[i] = 0;
}

// Small left chevron for back / home buttons
void drawBackChevron(int x, int cy, uint16_t c) {
  for (int i = 0; i < 2; i++) {
    tft.drawLine(x + 5 + i, cy - 5, x + i, cy, c);
    tft.drawLine(x + i, cy, x + 5 + i, cy + 5, c);
  }
}

// Main button. fill: getBtnFill()=quiet, TFT_GREEN/C_GREEN=primary (accent),
// C_RED=danger, C_AMBER=attention. No outlines, no icons — type does the work.
void drawThemedButton(int x, int y, int w, int h, const char* label,
                      uint16_t fill, uint16_t textCol) {
  (void)textCol;
  const char* raw = label ? label : "";
  bool go = (fill == TFT_GREEN || fill == C_GREEN);
  bool danger = (fill == C_RED);
  bool warn = (fill == C_AMBER);
  bool nav = !go && !danger && !warn && (strcmp(raw, "BACK") == 0 || strcmp(raw, "HOME") == 0);
  uint16_t f = uiCardFill();
  if (go) f = getAccent();
  if (danger) f = C_BAD;
  if (warn) f = C_WARN;
  int r = min(h / 2, 14);
  char lab[32];
  niceLabel(raw, lab, sizeof(lab));
  tapZone(x, y, w, h);
  tft.fillRect(x, y, w, h, TFT_BLACK);
  if (skiHud.on) {
    // HUD: chamfered frame. Primary / danger / attention are solid; the rest are an accent
    // frame over the grid with accent caps; Back / Home are a quieter frame with a chevron.
    uint16_t acc = getAccent();
    if (nav) {
      tft.hudPanel(x, y, w, h, 0x0000, blend565(UI_LINE, acc, 150), 12);
      drawBackChevron(x + 10, y + h / 2, acc);
      tft.setFont(F_M);
      if (tft.textWidth(lab) > w - 30) tft.setFont(F_S);
      tft.setTextDatum(ML_DATUM);
      tft.setTextColor(UI_TEXT, TFT_BLACK);
      tft.drawString(lab, x + 23, y + h / 2 + 1);
      uiResetFont();
      return;
    }
    bool solid = go || danger || warn;
    uint16_t edge = danger ? C_BAD : (warn ? C_WARN : acc);
    tft.hudPanel(x, y, w, h, solid ? edge : 0x0000, edge);
    uint16_t tc = solid ? inkOn(edge) : edge;
    uint16_t tb = solid ? edge : TFT_BLACK;
    tft.setTextSize(1);
    tft.setFont(F_M);
    if (tft.textWidth(lab) > w - 12) tft.setFont(F_S);
    if (tft.textWidth(lab) > w - 6) tft.setFont(F_XS);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(tc, tb);
    tft.drawString(lab, x + w / 2, y + h / 2 + 1);
    uiResetFont();
    return;
  }
  if (nav) {
    // ghost button: just a chevron and a word
    tft.setFont(F_M);
    int tw = tft.textWidth(lab);
    int sx = x + 10;
    drawBackChevron(sx, y + h / 2, getAccent());
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(UI_TEXT, TFT_BLACK);
    tft.drawString(lab, sx + 13, y + h / 2 + 1);
    (void)tw;
    uiResetFont();
    return;
  }
  tft.fillRoundRect(x, y, w, h, r, f);
  uint16_t tc = (go || danger || warn) ? inkOn(f) : UI_TEXT;
  if (proMode && !go && !danger && !warn) tc = proText;
  tft.setTextSize(1);
  bool loud = go || danger || warn;
  tft.setFont(loud ? F_M : F_M);
  int tw = tft.textWidth(lab);
  if (tw > w - 10) { tft.setFont(F_S); tw = tft.textWidth(lab); }
  if (tw > w - 6) { tft.setFont(F_XS); }
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(tc, f);
  tft.drawString(lab, x + w / 2, y + h / 2 + 1);
  uiResetFont();
}

// ---------- Title bar ----------
Rect titleStatusRect() { int w = tft.width(); return { w - 70, 12, 58, 22 }; }

void drawBrandChip(int x, int y, int w, int h) {
  tft.fillRoundRect(x, y, w, h, 5, TFT_BLACK);
  tft.drawRoundRect(x, y, w, h, 5, blend565(TFT_BLACK, TFT_WHITE, 150));
  tft.setFont(F_S);
  tft.setTextSize(1);
  int skiW = tft.textWidth("SKI");
  int rfW  = tft.textWidth("rf");
  int tx0 = x + (w - skiW - rfW) / 2;
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(C565(255, 128, 0), TFT_BLACK);
  tft.drawString("SKI", tx0, y + h / 2);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("rf", tx0 + skiW, y + h / 2);
  uiResetFont();
}

// Live GPS / REC chip at the right of the title bar
bool titleHasStatus = false;
int titleStatusSig = -1;
void drawTitleStatus(bool force) {
  if (!titleHasStatus) return;
  bool blink = (millis() / 500) & 1;
  int sig = (gpsValid ? 1000 : 0) + gpsSats * 4 + (wardriveActive ? 2 : 0) + (wardriveActive && blink ? 1 : 0);
  if (!force && sig == titleStatusSig) return;
  titleStatusSig = sig;
  Rect r = titleStatusRect();
  tft.fillRect(r.x, r.y, r.w, r.h, TFT_BLACK);
  uint16_t col = gpsValid ? C_OK : (gpsSats > 0 ? C_NEW : UI_DIM);
  char b[8];
  snprintf(b, sizeof(b), "%d", gpsSats);
  tft.setFont(F_S);
  tft.setTextDatum(MR_DATUM);
  tft.setTextColor(UI_MUTE, TFT_BLACK);
  int right = r.x + r.w;
  tft.drawString(b, right, r.y + r.h / 2);
  int tw = tft.textWidth(b);
  // satellite "orbit" glyph: dot with a ring
  int gx = right - tw - 10;
  tft.fillCircle(gx, r.y + r.h / 2, 3, col);
  tft.drawCircle(gx, r.y + r.h / 2, 6, blend565(TFT_BLACK, col, 110));
  if (wardriveActive) tft.fillCircle(gx - 16, r.y + r.h / 2, 4, blink ? C_BAD : blend565(TFT_BLACK, C_BAD, 70));
  uiResetFont();
}

void lanesStop();
const char* niceTitle(const char* t) {
  struct M { const char* k; const char* v; };
  static const M m[] = {
    {"WARDRIVER", "Wardriver"}, {"WARDRIVING", "Wardrive"}, {"TRANSPORT", "Pick your ride"}, {"GPS", "GPS"},
    {"SETTINGS", "Settings"}, {"BRIGHTNESS", "Brightness"}, {"UI COLOR", "Theme"}, {"ORIENTATION", "Orientation"},
    {"FILES", "Logs"}, {"WIFI", "Wi-Fi"}, {"SELECT WIFI", "Choose network"}, {"PASSWORD", "Password"},
    {"DISCLAIMER", "About & safety"}, {"GPS PINS", "GPS pins"}, {"WDGW STATS", "WDGWars stats"},
    {"PRO CONSOLE", "Pro mode"}, {"STORAGE", "Storage"}, {"SESSION", "Live session"}, {"UPLOAD", "Upload"}, {"WEB PORTAL", "Web portal"},
    {"SESSION REPORT", "Run report"}, {"FILES", "Logs"},
  };
  for (const M &e : m) if (t && strcmp(t, e.k) == 0) return e.v;
  return t ? t : "";
}

void drawTitleBar(const char* title) {
  paletteRefresh();
  lanesStop();   // a new screen owns the display; lanes are re-armed by screens that want them
  int w = tft.width();
  const char* shown = title;
  titleHasStatus = false;
  tft.fillRect(0, 0, w, 48, TFT_BLACK);
  const char* t = niceTitle(title);
  titleHasStatus = true;
  titleStatusSig = -1;
  int rightEdge = titleStatusRect().x - 6;
  tft.setTextDatum(ML_DATUM);
  tft.setFont(F_L);
  if (tft.textWidth(t) > rightEdge - 14) tft.setFont(F_M);
  if (skiHud.on) {
    // HUD: glowing accent title over a ruled line with tick marks
    uint16_t acc = getAccent();
    tft.setTextColor(acc, TFT_BLACK);
    tft.drawString(t, 14, 21);
    int lx = 14, lw = w - 28;
    tft.drawFastHLine(lx, 40, lw, UI_LINE);
    for (int tx = lx; tx < lx + lw; tx += 16) tft.fillRect(tx, 37, 1, 3, UI_LINE);
    tft.fillRect(lx, 39, 34, 2, acc);
    uiResetFont();
    drawTitleStatus(true);
    return;
  }
  tft.setTextColor(proMode ? proText : UI_TEXT, TFT_BLACK);
  tft.drawString(t, 14, 22);
  // the signature: a short accent dash under every title
  tft.fillRoundRect(15, 37, 18, 3, 1, getAccent());
  uiResetFont();
  drawTitleStatus(true);
}

void drawBackButton(const char* label = "BACK") {
  int y = tft.height() - 38;
  drawThemedButton(5, y, 90, 32, label, getBtnFill(), getTextAccent());
}



// Section label: small caps in muted ink
void uiLabel(int x, int y, const char* s, uint16_t bg, uint16_t col = 0) {
  tft.setFont(F_XS);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(col ? col : UI_MUTE, bg);
  tft.drawString(s, x, y);
}

// Right-pointing chevron used on navigation tiles
void drawChevron(int x, int cy, uint16_t c) {
  for (int i = 0; i < 2; i++) {
    tft.drawLine(x + i, cy - 5, x + 5 + i, cy, c);
    tft.drawLine(x + 5 + i, cy, x + i, cy + 5, c);
  }
}

// ---------- GPS pins screen ----------
bool gpsPinConflicts(int pin) {
  if (pin < 0) return false;
  // Tab5 reserved: C6 SDIO link 8-15, internal I2C 31/32, LCD/touch/audio/camera,
  // microSD 39-44, RS-485 20/21/34, USB-JTAG 24/25, boot strap 35/36, and the C5 link.
  // G37/G38 (the P4's UART0 pins) are free for a GPS: Serial runs over USB (CDC on boot).
  const int bad[] = {8, 9, 10, 11, 12, 13, 14, 15, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 34, 35, 36, 39, 40, 41, 42, 43, 44, SKIRF_C5_TX, SKIRF_C5_RX};
  for (int b : bad) if (pin == b) return true;
  return false;
}

// The two places a Tab5 GPS usually sits: PORT.A (G53/G54) and G37/G38, either way round.
bool gpsKnownPair(int a, int b) {
  return (a == 53 && b == 54) || (a == 54 && b == 53) || (a == 37 && b == 38) || (a == 38 && b == 37);
}
// Save the pins the GPS was found on (no restart), so the next boot starts there.
void gpsRememberPins() {
  int rx = gpsPinsSwapped ? gpsTxPin : gpsRxPin, tx = gpsPinsSwapped ? gpsRxPin : gpsTxPin;
  Preferences p;
  if (!p.begin("skirf", false)) return;
  if (p.getInt("gpsRx", -2) != rx || p.getInt("gpsTx", -2) != tx) {
    p.putInt("gpsRx", rx);
    p.putInt("gpsTx", tx);
    Serial.printf("GPS pins saved: RX=%d TX=%d\n", rx, tx);
  }
  p.end();
}

void loadGpsPins() {
  Preferences prefs;
  if (!prefs.begin("skirf", true)) return;
  if (prefs.isKey("gpsRx")) gpsRxPin = prefs.getInt("gpsRx", 38);
  if (prefs.isKey("gpsTx")) gpsTxPin = prefs.getInt("gpsTx", 37);
  prefs.end();
  if (gpsRxPin < -1 || gpsRxPin > 54) gpsRxPin = 38;
  if (gpsTxPin < -1 || gpsTxPin > 54) gpsTxPin = 37;

  if (gpsPinConflicts(gpsRxPin) || gpsPinConflicts(gpsTxPin)) {
    Serial.printf("GPS pins RX=%d TX=%d conflict — resetting to 38/37\n",
                  gpsRxPin, gpsTxPin);
    gpsRxPin = 38;
    gpsTxPin = 37;
    Preferences wp;
    if (wp.begin("skirf", false)) {
      wp.putInt("gpsRx", gpsRxPin);
      wp.putInt("gpsTx", gpsTxPin);
      wp.end();
    }
  }

  gpsPinEditRx = gpsRxPin;
  gpsPinEditTx = gpsTxPin;
  Serial.printf("GPS pins loaded RX=%d TX=%d\n", gpsRxPin, gpsTxPin);
}

void saveGpsPinsAndRestart() {
  gpsRxPin = gpsPinEditRx;
  gpsTxPin = gpsPinEditTx;
  if (gpsPinConflicts(gpsRxPin) || gpsPinConflicts(gpsTxPin)) {
    tft.fillScreen(TFT_BLACK);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(C_BAD, TFT_BLACK);
    tft.setFont(F_S);
    tft.drawString("Pin conflict!", tft.width()/2, tft.height()/2 - 16);
    tft.setFont(F_XS);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString("Avoid 8-15 (Wi-Fi) 31/32 (I2C)", tft.width()/2, tft.height()/2 + 8);
    tft.drawString("39-44 (SD) 47/48 (C5 link)", tft.width()/2, tft.height()/2 + 24);
    delay(2500);
    drawGpsPinsScreen();
    return;
  }
  Preferences prefs;
  if (prefs.begin("skirf", false)) {
    prefs.putInt("gpsRx", gpsRxPin);
    prefs.putInt("gpsTx", gpsTxPin);
    prefs.end();
  }
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_GREEN, TFT_BLACK);
  tft.setFont(F_S);
  tft.drawString("GPS pins saved", tft.width()/2, tft.height()/2 - 12);
  char buf[40];
  snprintf(buf, sizeof(buf), "RX=%d  TX=%d", gpsRxPin, gpsTxPin);
  tft.setFont(F_XS);
  tft.drawString(buf, tft.width()/2, tft.height()/2 + 12);
  tft.drawString("Restarting...", tft.width()/2, tft.height()/2 + 28);
  beep(2, 60);
  delay(1200);
  ESP.restart();
}

void gpsPinsGeom(int &hintY, int &boxY, int &boxH, int &bw,
                 int &stepY, int &stepH, int &presetY, int &pw, int &ph,
                 int &saveY, int &saveH, int &pGap) {
  int w = tft.width();
  int h = tft.height();
  bool land = (w > h);
  saveH = 32;
  saveY = h - 38;
  bw = (w - 24) / 2;
  pw = bw;
  if (land) {
    hintY = 50;
    boxH = 34;
    boxY = hintY + 16;
    stepH = 28;
    stepY = boxY + boxH + 6;
    ph = 26;
    pGap = 4;
    presetY = stepY + stepH + 8;  // first preset button
    return;
  }
  // Portrait: even gaps in the band between title and BACK/SAVE.
  // presetY = first preset button Y so the second row cannot hit the dock.
  const int top = 54;
  const int bot = saveY - 8;
  const int hintH = 16;
  const int labelH = 14;
  boxH = 40;
  stepH = 32;
  ph = 28;
  int widgets = hintH + boxH + stepH + labelH + 2 * ph;
  int slack = (bot - top) - widgets;
  if (slack < 20) slack = 20;
  int g = slack / 5;  // hint→box, box→step, step→label, label→presets, preset row gap
  pGap = g;
  hintY = top;
  boxY = hintY + hintH + g;
  stepY = boxY + boxH + g;
  presetY = stepY + stepH + g + labelH + g;
}

static const int gpsPresetRx[4] = {38, 37, 53, 16};
static const int gpsPresetTx[4] = {37, 38, 54, 17};
static const char* gpsPresetLab[4] = {"G38 / G37", "G37 / G38", "PORT.A", "BUS 16/17"};

void gpsPinsClampEdit() {
  if (gpsPinEditRx < -1) gpsPinEditRx = 54;
  if (gpsPinEditRx > 54) gpsPinEditRx = -1;
  if (gpsPinEditTx < -1) gpsPinEditTx = 54;
  if (gpsPinEditTx > 54) gpsPinEditTx = -1;
}

void drawGpsPinsScreen() {
  int w = tft.width();
  int h = tft.height();
  int hintY, boxY, boxH, bw, stepY, stepH, presetY, pw, ph, saveY, saveH, pGap;
  gpsPinsGeom(hintY, boxY, boxH, bw, stepY, stepH, presetY, pw, ph, saveY, saveH, pGap);

  tft.fillScreen(TFT_BLACK);
  drawTitleBar("GPS PINS");

  bool rxBad = gpsPinConflicts(gpsPinEditRx);
  bool txBad = gpsPinConflicts(gpsPinEditTx);
  tft.setFont(F_XS);
  tft.setTextDatum(TC_DATUM);
  if (rxBad || txBad) {
    tft.setTextColor(C_BAD, TFT_BLACK);
    tft.drawString(rxBad && txBad ? "RX+TX reserved on C5" :
                   (rxBad ? "RX pin reserved on C5" : "TX pin reserved on C5"),
                   w / 2, hintY + 6);
  } else {
    tft.setTextColor(useChromeHud() ? UI_MUTE : TFT_DARKGREY, TFT_BLACK);
    tft.drawString("TX=-1 if module is NMEA-only", w / 2, hintY + 6);
  }

  uint16_t rxFill = useChromeHud() ? uiCardFill() : getBtnFill();
  uint16_t txFill = rxFill;
  uint16_t rxBd = gpsEditFocusRx ? getAccent() : (useChromeHud() ? UI_LINE : getAccent());
  uint16_t txBd = !gpsEditFocusRx ? getAccent() : (useChromeHud() ? UI_LINE : getAccent());
  if (gpsEditFocusRx) rxFill = blend565(rxFill, getAccent(), 40);
  else txFill = blend565(txFill, getAccent(), 40);
  (void)rxBd; (void)txBd;
  tft.fillRoundRect(8, boxY, bw, boxH, 12, rxFill);
  tft.fillRoundRect(16 + bw, boxY, bw, boxH, 12, txFill);

  char b1[16], b2[16];
  snprintf(b1, sizeof(b1), "RX %d", gpsPinEditRx);
  snprintf(b2, sizeof(b2), "TX %d", gpsPinEditTx);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, rxFill);
  tft.setFont(F_M);
  tft.drawString(b1, 8 + bw / 2, boxY + boxH / 2);
  tft.setTextColor(TFT_WHITE, txFill);
  tft.drawString(b2, 16 + bw + bw / 2, boxY + boxH / 2);

  int stepW = (w - 24) / 2;
  drawThemedButton(8, stepY, stepW, stepH, "-", getBtnFill(), TFT_WHITE);
  drawThemedButton(16 + stepW, stepY, stepW, stepH, "+", getBtnFill(), TFT_WHITE);

  tft.setFont(F_XS);
  tft.setTextColor(useChromeHud() ? UI_MUTE : TFT_DARKGREY, TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  int labelY = (w < h) ? ((stepY + stepH + presetY) / 2) : (presetY - 8);
  tft.drawString("Tab5 presets", w / 2, labelY);

  for (int i = 0; i < 4; i++) {
    int col = i % 2, row = i / 2;
    int x = 8 + col * (pw + 8);
    int y = presetY + row * (ph + pGap);
    bool on = (gpsPinEditRx == gpsPresetRx[i] && gpsPinEditTx == gpsPresetTx[i]);
    drawThemedButton(x, y, pw, ph, gpsPresetLab[i], on ? TFT_GREEN : getBtnFill(), TFT_WHITE);
  }

  uiResetFont();
  drawThemedButton(8 + 100, saveY, w - 16 - 100, saveH, "SAVE", TFT_GREEN, TFT_WHITE);
  drawBackButton("BACK");
  tft.setFont(F_XS);
}

// GPS pins touch uses the same geom as drawGpsPinsScreen.



// ---------- Saved settings (NVS) + touch calibration ----------
void drawSlider(int x, int y, int w, int h, int minV, int maxV, int val, uint16_t color) {
  tft.fillRect(x - 12, y - 14, w + 24, h + 28, TFT_BLACK);
  int fillW = map(val, minV, maxV, 0, w);
  fillW = constrain(fillW, 0, w);
  tft.fillRoundRect(x, y, w, h, h / 2, C565(30, 33, 42));
  tft.drawRoundRect(x, y, w, h, h / 2, UI_LINE);
  if (fillW > h / 2) {
    // gradient fill: dim at the left, full accent at the knob
    for (int i = 0; i < fillW; i++) {
      uint16_t c = blend565(blend565(TFT_BLACK, color, 90), color, (uint8_t)(i * 255 / max(1, fillW)));
      int inset = (i < h / 2) ? (h / 2 - (int)sqrtf((float)(h / 2) * (h / 2) - (float)(h / 2 - i) * (h / 2 - i))) : 0;
      tft.drawFastVLine(x + i, y + 2 + inset, h - 4 - 2 * inset, c);
    }
  }
  int kx = x + fillW;
  tft.fillCircle(kx, y + h / 2, h / 2 + 5, TFT_BLACK);
  tft.fillCircle(kx, y + h / 2, h / 2 + 3, color);
  tft.fillCircle(kx, y + h / 2, h / 2 - 2, UI_TEXT);
}

// v1/v2 saved the raw "pure" accents; map them onto the refined v3 palette
extern const uint16_t colorOptions[];
uint16_t migrateAccent(uint16_t v) {
  static const uint16_t old[8] = { C565(0, 255, 0), C565(0, 255, 255), C565(255, 255, 0), C565(255, 160, 0),
                                   C565(255, 0, 0), C565(255, 0, 255), C565(0, 0, 255), C565(255, 255, 255) };
  for (int i = 0; i < 8; i++) if (v == old[i]) return colorOptions[i];
  return v;
}

bool loadCalibration() {
  calPrefs.begin("skirf_cal", true);
  // ST7789 + touch pipeline change — old affine is wrong; force new 3-point cal
  if (calPrefs.getInt("uiVer", 0) < 6) {
    Serial.println("Cal invalidated (uiVer<6) — fresh calibration required");
    calPrefs.end();
    return false;
  }
  if (calPrefs.getBool("ok", false)) {
    lgfxCalOk = calPrefs.getBool("lgfxok", false);
    for (int i = 0; i < 8; i++) {
      char k[8]; snprintf(k, sizeof(k), "lc%d", i);
      lgfxCal[i] = (uint16_t)calPrefs.getUShort(k, 0);
    }
    calAffineOk = calPrefs.getBool("affine", false);
    calAx = calPrefs.getFloat("ax", 0);
    calBx = calPrefs.getFloat("bx", 0);
    calDx = calPrefs.getFloat("dx", 0);
    calAy = calPrefs.getFloat("ay", 0);
    calBy = calPrefs.getFloat("by", 0);
    calDy = calPrefs.getFloat("dy", 0);
    calXMin = calPrefs.getInt("xMin", 200);
    calXMax = calPrefs.getInt("xMax", 3900);
    calYMin = calPrefs.getInt("yMin", 200);
    calYMax = calPrefs.getInt("yMax", 3900);
    brightness = calPrefs.getInt("bri", 255);
    highContrast = false; // contrast option removed
    accentColor = migrateAccent(calPrefs.getUShort("acc", accentColor));
    wdgwTheme = calPrefs.getBool("wdgw", false);
    hudTheme = calPrefs.getBool("hud", true);
    studioIdx = calPrefs.getUChar("studio", 0); if (studioIdx >= STUDIO_N) studioIdx = 0;
    proMode = calPrefs.getBool("pro", false);
    proWifiOn = calPrefs.getBool("pWifi", true);
    proBleOn = calPrefs.getBool("pBle", true);
    proBleDuty = calPrefs.getInt("pDuty", 1);
    proIntervalMs = calPrefs.getInt("pInt", 8000);
    proWifiRssiMin = calPrefs.getInt("pWmin", -95);
    proWifiRssiMax = calPrefs.getInt("pWmax", -25);
    proBleRssiMin = calPrefs.getInt("pBmin", -100);
    proBleRssiMax = calPrefs.getInt("pBmax", -25);
    proGpsGate = calPrefs.getBool("pGps", false);
    proSkipOpen = calPrefs.getBool("pOpen", false);
    proDedupe = calPrefs.getBool("pDed", true);
    proChanMode = calPrefs.getInt("pCh", 0);
    if (!SKIRF_TAB5_5GHZ && proChanMode == 2) proChanMode = 0;   // no 5 GHz on this build
    proAccMode = calPrefs.getInt("pAcc", 0);
    preferredRotation = calPrefs.getInt("rot", 0);
    calRotation = calPrefs.getInt("calRot", preferredRotation);
    calPrefs.end();
    Serial.printf("Cal NVS affine=%d\n", (int)calAffineOk);
    return true;
  }
  calPrefs.end();

  if (!sdReady) {
    if (!SD.begin(SD_CS)) return false;
    sdReady = true;
  }
  if (!SD.exists(CAL_FILE)) return false;
  File f = SD.open(CAL_FILE, FILE_READ);
  if (!f) return false;
  StaticJsonDocument<384> doc;
  if (deserializeJson(doc, f)) { f.close(); return false; }
  f.close();
  calAffineOk = doc["affine"] | false;
  calAx = doc["ax"] | 0.0;
  calBx = doc["bx"] | 0.0;
  calDx = doc["dx"] | 0.0;
  calAy = doc["ay"] | 0.0;
  calBy = doc["by"] | 0.0;
  calDy = doc["dy"] | 0.0;
  calXMin = doc["xMin"] | 200;
  calXMax = doc["xMax"] | 3900;
  calYMin = doc["yMin"] | 200;
  calYMax = doc["yMax"] | 3900;
  brightness = doc["brightness"] | 255;
  highContrast = false; // contrast option removed
  accentColor = migrateAccent(doc["accentColor"] | accentColor);
  wdgwTheme = doc["wdgwTheme"] | false;
  hudTheme = doc["hudTheme"] | true;
  studioIdx = doc["studioTheme"] | 0; if (studioIdx >= STUDIO_N) studioIdx = 0;
  preferredRotation = doc["rotation"] | 0;
  calRotation = doc["calRotation"] | preferredRotation;
  Serial.println("Cal loaded from SD");
  return true;
}

void saveCalibration() {
  calPrefs.begin("skirf_cal", false);
  calPrefs.putBool("lgfxok", lgfxCalOk);
  for (int i = 0; i < 8; i++) {
    char k[8]; snprintf(k, sizeof(k), "lc%d", i);
    calPrefs.putUShort(k, lgfxCal[i]);
  }
  calPrefs.putBool("affine", calAffineOk);
  calPrefs.putFloat("ax", calAx);
  calPrefs.putFloat("bx", calBx);
  calPrefs.putFloat("dx", calDx);
  calPrefs.putFloat("ay", calAy);
  calPrefs.putFloat("by", calBy);
  calPrefs.putFloat("dy", calDy);
  calPrefs.putInt("xMin", calXMin);
  calPrefs.putInt("xMax", calXMax);
  calPrefs.putInt("yMin", calYMin);
  calPrefs.putInt("yMax", calYMax);
  calPrefs.putInt("bri", brightness);
  calPrefs.putBool("hc", highContrast);
  calPrefs.putUShort("acc", accentColor);
  calPrefs.putBool("wdgw", wdgwTheme);
  calPrefs.putBool("hud", hudTheme);
  calPrefs.putUChar("studio", studioIdx);
  // clear flags left by themes that were removed before Beta 1
  calPrefs.putBool("lcars", false);
  calPrefs.putBool("kitt", false);
  calPrefs.putBool("jaws", false);
  calPrefs.putBool("matrix", false);
  calPrefs.putBool("pro", proMode);
  calPrefs.putBool("pWifi", proWifiOn);
  calPrefs.putBool("pBle", proBleOn);
  calPrefs.putInt("pDuty", proBleDuty);
  calPrefs.putInt("pInt", proIntervalMs);
  calPrefs.putInt("pWmin", proWifiRssiMin);
  calPrefs.putInt("pWmax", proWifiRssiMax);
  calPrefs.putInt("pBmin", proBleRssiMin);
  calPrefs.putInt("pBmax", proBleRssiMax);
  calPrefs.putBool("pGps", proGpsGate);
  calPrefs.putBool("pOpen", proSkipOpen);
  calPrefs.putBool("pDed", proDedupe);
  calPrefs.putInt("pCh", proChanMode);
  calPrefs.putInt("pAcc", proAccMode);
  calPrefs.putInt("rot", preferredRotation);
  calPrefs.putInt("calRot", calRotation);
  calPrefs.putBool("ok", true);
  calPrefs.putInt("uiVer", 6);
  calPrefs.end();
  Serial.println("Cal saved to NVS (affine)");

  if (!sdReady) {
    if (SD.begin(SD_CS)) sdReady = true;
  }
  if (!sdReady) return;
  if (SD.exists(CAL_FILE)) SD.remove(CAL_FILE);
  File f = SD.open(CAL_FILE, FILE_WRITE);
  if (!f) return;
  StaticJsonDocument<384> doc;
  doc["affine"] = calAffineOk;
  doc["ax"] = calAx; doc["bx"] = calBx; doc["dx"] = calDx;
  doc["ay"] = calAy; doc["by"] = calBy; doc["dy"] = calDy;
  doc["xMin"] = calXMin; doc["xMax"] = calXMax;
  doc["yMin"] = calYMin; doc["yMax"] = calYMax;
  doc["brightness"] = brightness;
  doc["highContrast"] = highContrast;
  doc["accentColor"] = accentColor;
  doc["wdgwTheme"] = wdgwTheme;
  doc["hudTheme"] = hudTheme;
  doc["studioTheme"] = studioIdx;
  doc["rotation"] = preferredRotation;
  doc["calRotation"] = calRotation;
  serializeJson(doc, f);
  f.close();
  Serial.println("Cal saved to SD");
}

void drawCrosshair(int x, int y, uint16_t color) {
  tft.drawFastHLine(x - 12, y, 24, color);
  tft.drawFastVLine(x, y - 12, 24, color);
  tft.drawCircle(x, y, 6, color);
}

bool c5RawTouch(int &rx, int &ry) {
  lgfx::touch_point_t tp;
  if (tft.getTouchRaw(&tp, 1) < 1) return false;
  rx = tp.x; ry = tp.y;
  return true;
}

CalPoint waitForTap() {
  int rx, ry;
  while (c5RawTouch(rx, ry)) delay(10);
  delay(80);
  while (true) {
    if (c5RawTouch(rx, ry)) {
      delay(25);
      int ax, ay, n = 0;
      long sx = 0, sy = 0;
      unsigned long t0 = millis();
      while (millis() - t0 < 200) {
        if (c5RawTouch(ax, ay)) { sx += ax; sy += ay; n++; }
        delay(8);
      }
      if (n >= 2) { rx = sx / n; ry = sy / n; }
      while (c5RawTouch(ax, ay)) delay(8);
      delay(100);
      return {rx, ry};
    }
    delay(8);
  }
}


bool computeAffine(const float sx[3], const float sy[3],
                   const float rx[3], const float ry[3]) {
  float det = rx[0]*(ry[1]-ry[2]) + rx[1]*(ry[2]-ry[0]) + rx[2]*(ry[0]-ry[1]);
  if (fabsf(det) < 1e-3f) {
    Serial.println("Affine: degenerate points");
    return false;
  }
  calAx = (sx[0]*(ry[1]-ry[2]) + sx[1]*(ry[2]-ry[0]) + sx[2]*(ry[0]-ry[1])) / det;
  calBx = (sx[0]*(rx[2]-rx[1]) + sx[1]*(rx[0]-rx[2]) + sx[2]*(rx[1]-rx[0])) / det;
  calDx = (sx[0]*(rx[1]*ry[2]-rx[2]*ry[1]) + sx[1]*(rx[2]*ry[0]-rx[0]*ry[2]) + sx[2]*(rx[0]*ry[1]-rx[1]*ry[0])) / det;
  calAy = (sy[0]*(ry[1]-ry[2]) + sy[1]*(ry[2]-ry[0]) + sy[2]*(ry[0]-ry[1])) / det;
  calBy = (sy[0]*(rx[2]-rx[1]) + sy[1]*(rx[0]-rx[2]) + sy[2]*(rx[1]-rx[0])) / det;
  calDy = (sy[0]*(rx[1]*ry[2]-rx[2]*ry[1]) + sy[1]*(rx[2]*ry[0]-rx[0]*ry[2]) + sy[2]*(rx[0]*ry[1]-rx[1]*ry[0])) / det;
  calAffineOk = true;
  Serial.printf("Affine X: %.6f %.6f %.2f\n", calAx, calBx, calDx);
  Serial.printf("Affine Y: %.6f %.6f %.2f\n", calAy, calBy, calDy);
  return true;
}

// Tab5: the GT911 is capacitive and already maps to the panel, so there is nothing to
// calibrate. Kept so every caller (Settings, orientation change, first boot) still works.
void runCalibration() {
  lgfxCalOk = true;
  calAffineOk = false;
  calRotation = preferredRotation;
  saveCalibration();
  calLoaded = true;
}



unsigned long lastUiTouchMs = 0;


bool getTouchMapped(int &tx, int &ty) {
  static bool down = false;
  static unsigned long lastSeen = 0;
  uint16_t lx, ly;
  if (!tft.getTouch(&lx, &ly)) { down = false; return false; }
  tx = constrain((int)lx, 0, tft.width() - 1);
  ty = constrain((int)ly, 0, tft.height() - 1);
  unsigned long now = millis();
  if (!down || now - lastSeen > 150) tapClick(tx, ty);   // a new press
  down = true;
  lastSeen = now;
  return true;
}



// ---------- GPS serial: module set-up and reading ----------
// Send "$<body>*CS\r\n" with a correct NMEA checksum
void gpsSendNmea(const char* body) {
  uint8_t cs = 0;
  for (const char* p = body; *p; p++) cs ^= (uint8_t)*p;
  char tail[8];
  snprintf(tail, sizeof(tail), "*%02X\r\n", cs);
  gpsSerial.print('$');
  gpsSerial.print(body);
  gpsSerial.print(tail);
  delay(25);
}

// Optional: tune the module (sentences / rate). OFF by default: every common module
// (ATGM336H, NEO-6M/M8N, PA6H) already sends GGA, GSA, GSV and RMC at 1 Hz and 9600
// baud from the factory, which is all the wardriver needs. Sending set-up commands
// meant for one maker to another maker's module can stop it talking until it is
// powered off, so the board only listens unless you turn this on.
#define SKIRF_GPS_CONFIGURE 0
void gpsApplyConfig() {
#if SKIRF_GPS_CONFIGURE
  gpsSendNmea("PCAS03,1,0,1,1,1,0,0,0");   // ATGM336H / CASIC: GGA GSA GSV RMC
  gpsSendNmea("PCAS02,1000");              // 1 Hz
#endif
}

static void gpsPumpUart() {
  int n;
  while ((n = gpsSerial.available()) > 0) {
    uint8_t tmp[128];
    int k = gpsSerial.read(tmp, n < 128 ? n : 128);
    if (k <= 0) break;
    for (int i = 0; i < k; i++) {
      uint32_t h = gpsRingHead, nh = (h + 1) % GPS_RING_SZ;
      if (nh == gpsRingTail) { gpsRingDrops++; continue; }
      gpsRing[h] = tmp[i];
      gpsRingHead = nh;
    }
  }
}
#ifndef SKIRF_HOST_PREVIEW
static void gpsPumpTask(void*) {
  for (;;) {
    if (xSemaphoreTake(gpsPortMux, pdMS_TO_TICKS(50)) == pdTRUE) {
      gpsPumpUart();
      xSemaphoreGive(gpsPortMux);
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}
#endif

void gpsOpenPort(int rx, int tx, uint32_t baud) {
  if (!gpsRing) {
#ifndef SKIRF_HOST_PREVIEW
    gpsRing = (uint8_t*)heap_caps_malloc(GPS_RING_SZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);   // keep internal RAM for Wi-Fi, BLE and the SD card
#endif
    if (!gpsRing) gpsRing = (uint8_t*)malloc(GPS_RING_SZ);
#ifndef SKIRF_HOST_PREVIEW
    gpsPortMux = xSemaphoreCreateMutex();
    xTaskCreate(gpsPumpTask, "gpsPump", 3072, nullptr, 5, nullptr);   // above loop(): never starved
#endif
  }
#ifndef SKIRF_HOST_PREVIEW
  xSemaphoreTake(gpsPortMux, portMAX_DELAY);
#endif
  gpsSerial.end();
  delay(30);
  gpsSerial.setRxBufferSize(1024);   // the pump task empties it every 5 ms
  gpsSerial.onReceiveError([](hardwareSerial_error_t) { gpsUartErrs++; });   // FIFO / buffer overflow, framing
  gpsSerial.begin(baud, SERIAL_8N1, rx, tx);
  gpsRingTail = gpsRingHead;
  gpsNavModeSent = -1;
#ifndef SKIRF_HOST_PREVIEW
  xSemaphoreGive(gpsPortMux);
#endif
  gpsBaudNow = baud;
  gpsChars = 0;
  gpsLastByteMs = millis();
  gpsCharsAtOpen = gps.charsProcessed();
  gpsPassAtOpen = gps.passedChecksum();
  Serial.printf("GPS UART RX=%d TX=%d baud=%lu\n", rx, tx, (unsigned long)baud);
  delay(80);
  if (baud == 9600 && rx == gpsRxPin) gpsApplyConfig();
}

// TinyGPS++ only accepts GGA / RMC from the talkers GP, GN, GA, GB and GL. A GPS + BeiDou
// module (ATGM336H and friends) labels a sentence "BD" whenever BeiDou alone carries the fix,
// and some firmware flips between GN, GP and BD from one second to the next. Those sentences
// used to be thrown away silently, so the position and speed froze and the fix kept dropping.
// Relabel them as GN (fixing the checksum) before the parser sees them.
static void gpsFeedLine(char* s, int len) {
  if (len >= 7 && s[0] == '$' && (!strncmp(s + 3, "GGA", 3) || !strncmp(s + 3, "RMC", 3) || !strncmp(s + 3, "GSA", 3))) {
    bool known = s[1] == 'G' && strchr("PNABL", s[2]) != NULL;
    char* star = strchr(s, '*');
    if (!known && star && star - s > 6 && star[1] && star[2]) {
      auto hx = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c >= 'A' && c <= 'F' ? c - 'A' + 10 : (c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1)); };
      int h1 = hx(star[1]), h2 = hx(star[2]);
      if (h1 >= 0 && h2 >= 0) {
        uint8_t cs = (uint8_t)(h1 * 16 + h2);
        cs ^= (uint8_t)s[1] ^ (uint8_t)s[2] ^ (uint8_t)'G' ^ (uint8_t)'N';
        s[1] = 'G'; s[2] = 'N';
        static const char HX[] = "0123456789ABCDEF";
        star[1] = HX[cs >> 4]; star[2] = HX[cs & 15];
        gpsRelabelCount++;
      }
    }
  }
  if (len >= 7 && s[0] == '$') {
    bool isGGA = !strncmp(s + 3, "GGA", 3), isRMC = !strncmp(s + 3, "RMC", 3);
    if (isGGA || isRMC) {
      int want = isGGA ? 6 : 2, commas = 0; const char* q = s;
      while (*q && commas < want) { if (*q == ',') commas++; q++; }
      gpsWinPos++;
      if (commas == want && (isGGA ? (*q > '0' && *q <= '9') : *q == 'A')) gpsWinFix++;
    }
  }
  for (int i = 0; i < len; i++) gps.encode(s[i]);
  gps.encode('\r'); gps.encode('\n');
}

void readGPS() {
#ifdef SKIRF_HOST_PREVIEW
  if (gpsRing) gpsPumpUart();
#endif
  {   // loop health: the longest gap between two readGPS() calls
    unsigned long now = millis();
    if (gpsLoopLastMs && now - gpsLoopLastMs > gpsLoopMaxMs) gpsLoopMaxMs = now - gpsLoopLastMs;
    gpsLoopLastMs = now;
    if (now - gpsWinStart >= 5000) {
      unsigned long lost = gpsRingDrops + gpsUartErrs;
      gpsDiagFixPct = gpsWinPos ? (int)(gpsWinFix * 100 / gpsWinPos) : -1;
      gpsDiagBad = gps.failedChecksum() - gpsWinFail0;
      gpsDiagLost = lost - gpsWinLost0;
      gpsDiagLag = gpsLoopMaxMs;
      gpsWinStart = now; gpsWinPos = gpsWinFix = 0; gpsWinFail0 = gps.failedChecksum(); gpsWinLost0 = lost; gpsLoopMaxMs = 0;
    }
  }
  while (gpsRing && gpsRingTail != gpsRingHead) {
    char c = (char)gpsRing[gpsRingTail];
    gpsRingTail = (gpsRingTail + 1) % GPS_RING_SZ;
    gpsChars++;
    gpsLastByteMs = millis();
    if (gpsChars < 400) Serial.write(c);   // first bytes after each (re)open, for diagnosis
    if (c == '$') { gpsLineLen = 0; gpsLine[gpsLineLen++] = c; continue; }
    if (c == '\n' || c == '\r') {
      if (gpsLineLen > 6 && gpsLine[0] == '$') {
        gpsLine[gpsLineLen] = 0;
        if (!strncmp(gpsLine + 3, "TXT", 3)) {           // $xxTXT,nn,nn,nn,text*CS
          const char* s = gpsLine; int commas = 0;
          while (*s && commas < 4) { if (*s == ',') commas++; s++; }
          int k = 0; while (s[k] && s[k] != '*' && k < (int)sizeof(gpsTxt) - 1) { gpsTxt[k] = s[k]; k++; } gpsTxt[k] = 0;
          gpsTxtMs = millis();
          if (strstr(gpsTxt, "ANTENNA OPEN")) strcpy(gpsAnt, "OPEN");
          else if (strstr(gpsTxt, "ANTENNA SHORT")) strcpy(gpsAnt, "SHORT");
          else if (strstr(gpsTxt, "ANTENNA OK")) strcpy(gpsAnt, "OK");
          Serial.printf("GPS module says: %s\n", gpsTxt);
        }
        gpsFeedLine(gpsLine, gpsLineLen);
      }
      gpsLineLen = 0;
    } else if (gpsLineLen > 0 && gpsLineLen < (int)sizeof(gpsLine) - 1) gpsLine[gpsLineLen++] = c;
    else if (gpsLineLen > 0) { gps.encode('$'); gpsLineLen = 0; }   // over-long line: count it as garbage, start over
    else gps.encode(c);   // stray bytes between sentences still count, so a wrong baud is spotted
  }
  if (gps.location.isValid() && gps.location.age() < 4000) {
    gpsLat = gps.location.lat();
    gpsLng = gps.location.lng();
    if (gpsLat != gpsRawLat || gpsLng != gpsRawLng) { gpsRawLat = gpsLat; gpsRawLng = gpsLng; gpsMovedMs = millis(); }
    gpsValid = true;
  } else if (!gps.location.isValid() || gps.location.age() > 8000) {
    gpsValid = false;
  }
  if (gps.satellites.isValid()) {
    int s = (int)gps.satellites.value();
    if (s >= 0 && s <= 36) gpsSats = s;
  }
  {
    TinyGPSCustom* g5[6] = { &gsvGP, &gsvGL, &gsvGB, &gsvBD, &gsvGA, &gsvGN };
    unsigned long now = millis();
    int sum = 0;
    for (int i = 0; i < 6; i++) {
      if (g5[i]->isUpdated()) { gsvN[i] = atoi(g5[i]->value()); gsvMs[i] = now; }
      if (gsvMs[i] && now - gsvMs[i] < 5000) sum += gsvN[i];
    }
    gpsInView = sum;
  }
  if (millis() - gpsDiagMs > 10000) {
    gpsDiagMs = millis();
    if (gpsAnt[0]) Serial.printf("GPS antenna: %s\n", gpsAnt);
    Serial.printf("GPS: RX=%d TX=%d baud=%lu last byte %lus ago chars=%lu ok=%lu bad=%lu relabelled=%lu used=%d view=%d fix=%d hdop=%.1f | 5s: fix %d%% bad %lu lost %lu lag %lums moved %lus ago\n",
                  gpsPinsSwapped ? gpsTxPin : gpsRxPin, gpsPinsSwapped ? gpsRxPin : gpsTxPin,
                  (unsigned long)gpsBaudNow, (millis() - gpsLastByteMs) / 1000, (unsigned long)gps.charsProcessed(),
                  (unsigned long)gps.passedChecksum(), (unsigned long)gps.failedChecksum(), gpsRelabelCount,
                  gpsSats, gpsInView, (int)gpsValid, gps.hdop.isValid() ? gps.hdop.hdop() : 0.0,
                  gpsDiagFixPct, gpsDiagBad, gpsDiagLost, gpsDiagLag, gpsMovedMs ? (millis() - gpsMovedMs) / 1000 : 0);
  }
  if (gps.course.isValid()) gpsCourse = gps.course.deg();
  if (gps.speed.isValid()) gpsSpeed = gps.speed.mph();
  if (gps.altitude.isValid()) gpsAlt = gps.altitude.meters();

  // Hunt for the right baud / pin order only when the link is silent, or when bytes
  // arrive but not one sentence has passed its checksum (a module at another baud
  // produces exactly that). A module that is talking sensibly is never touched.
  if (!gpsLinkLocked && gps.passedChecksum() > gpsPassAtOpen + 2) {
    gpsLinkLocked = true;
    Serial.printf("GPS link locked: RX=%d TX=%d baud=%lu\n", gpsPinsSwapped ? gpsTxPin : gpsRxPin, gpsPinsSwapped ? gpsRxPin : gpsTxPin, (unsigned long)gpsBaudNow);
    gpsRememberPins();   // Tab5: start on the pins that worked next time
  }
  // Dynamic model for CASIC modules (ATGM336H and other AT6558 boards). Many ship in vehicle
  // mode, which holds the position still at walking speed, so the fix updates in bursts.
  // Portable on the GPS page, walking or vehicle during a run to match the ride. Not saved in
  // the module (no $PCAS00), and modules of other makes ignore the sentence.
  if (gpsLinkLocked && gpsTxPin >= 0) {
    int want = wardriveActive ? (wdTransport == WD_XPORT_WALK ? 2 : 3) : 0;
    if (want != gpsNavModeSent) {
      char cmd[16]; snprintf(cmd, sizeof(cmd), "PCAS11,%d", want);
      gpsSendNmea(cmd);
      gpsNavModeSent = want;
      Serial.printf("GPS: dynamic model $%s (%s)\n", cmd, want == 0 ? "portable" : (want == 2 ? "walking" : "vehicle"));
    }
  }
  if (!gpsLinkLocked && !gpsValid && (millis() - gpsLastHuntMs > 8000)) {
    gpsLastHuntMs = millis();
    bool quiet = (millis() - gpsLastByteMs > 4000);
    bool garbled = (gps.charsProcessed() - gpsCharsAtOpen > 600) && (gps.passedChecksum() == gpsPassAtOpen);
    Serial.printf("GPS hunt valid=%d sats=%d view=%d chars=%lu baud=%lu swapped=%d quiet=%d garbled=%d\n",
                  (int)gpsValid, gpsSats, gpsInView, (unsigned long)gpsChars,
                  (unsigned long)gpsBaudNow, (int)gpsPinsSwapped, (int)quiet, (int)garbled);
    if (quiet || garbled) {
      static const uint32_t bauds[3] = { 9600, 38400, 115200 };
      // Tab5: a GPS can be on PORT.A (G53/G54) or on G37/G38. While the pins are one of those
      // two pairs, alternate between them every hunt and move on to the next baud every other.
      static bool otherPair = false;
      bool advance = true;
      if (gpsKnownPair(gpsRxPin, gpsTxPin)) {
        bool onA = (gpsRxPin == 53 || gpsRxPin == 54);
        gpsRxPin = onA ? 38 : 53;
        gpsTxPin = onA ? 37 : 54;
        otherPair = !otherPair;
        advance = !otherPair;
      }
      if (advance) gpsHuntStep = (gpsHuntStep + 1) % 6;   // 9600, 38400, 115200, then the same with RX/TX swapped
      if (gpsTxPin < 0 && gpsHuntStep >= 3) gpsHuntStep = 0;   // nothing to swap with an RX-only module
      gpsPinsSwapped = gpsHuntStep >= 3;
      uint32_t bd = bauds[gpsHuntStep % 3];
      if (gpsPinsSwapped) gpsOpenPort(gpsTxPin, gpsRxPin, bd);
      else gpsOpenPort(gpsRxPin, gpsTxPin, bd);
    }
  }
}

// ================= CAPTURE ENGINE =================
// Dual-band Wi-Fi via ESP-IDF directly (tuned per-channel dwell), async BLE,
// a session-wide unique table, and batched WiGLE 1.6 CSV writes.

void performScan();
void updateWardrivingScreen();
void drawWardrivingScreen();
void drawWdModeScreen();
void applyTransportProfile(int mode);
void drawProScreen();
void drawProSessionScreen();
void activateProRow(int i);

// Per-transport radio timing (set by applyTransportProfile)
uint16_t wdActMinMs = 40, wdActMaxMs = 90, wdPassiveMs = 110;
uint8_t  wdBleSec = 1;
bool     wdBleActive = false;
bool     wdSkipDfsMost = true;   // CAR: skip passive DFS on 2 of 3 sweeps

void applyTransportProfile(int mode) {
  CRUMB("transport");
  if (mode < WD_XPORT_CAR) mode = WD_XPORT_CAR;
  if (mode > WD_XPORT_WALK) mode = WD_XPORT_WALK;
  wdTransport = mode;
  wdDoWifi = true;
  wdDoBle = true;
  wdChanFilter = 0;
  wdWifiRssiMax = -20;
  wdBleRssiMax = -20;
  wdGpsGate = true;

  // Speed vs dwell: faster platforms sweep more often with shorter channel
  // dwell; walk/bike dwells longer for a complete dual-band + BLE pass.
  if (mode == WD_XPORT_CAR) {
    wdSweepMs = 2500;  wdActMinMs = 40; wdActMaxMs = 90;  wdPassiveMs = 110;
    wdBleDuty = 0;     wdBleSec = 1;    wdBleActive = false; wdSkipDfsMost = true;
    wdWifiRssiMin = -92; wdBleRssiMin = -88; wdGpsMinSats = 4;
  } else if (mode == WD_XPORT_MOTO) {
    wdSweepMs = 3500;  wdActMinMs = 50; wdActMaxMs = 110; wdPassiveMs = 120;
    wdBleDuty = 1;     wdBleSec = 1;    wdBleActive = false; wdSkipDfsMost = true;
    wdWifiRssiMin = -94; wdBleRssiMin = -92; wdGpsMinSats = 4;
  } else {
    wdSweepMs = 6000;  wdActMinMs = 70; wdActMaxMs = 160; wdPassiveMs = 200;
    wdBleDuty = 2;     wdBleSec = 2;    wdBleActive = true;  wdSkipDfsMost = false;
    wdWifiRssiMin = -98; wdBleRssiMin = -100; wdGpsMinSats = 5;
  }
  Serial.printf("Transport %s: sweep=%lums dwell=%u-%u/%u ble=%us wifi>=%d ble>=%d\n",
                wdTransportShort(-1), wdSweepMs, wdActMinMs, wdActMaxMs, wdPassiveMs,
                wdBleSec, wdWifiRssiMin, wdBleRssiMin);
}

// ---------- Session unique table (open addressing, PSRAM when present) ----------
struct SeenSlot { uint32_t h; int8_t best; };
SeenSlot* seenTab = nullptr;
uint32_t seenCap = 0, seenUsed = 0;
bool seenRelogDb = true;   // re-log a known MAC when RSSI improves >= 10 dB

void seenInit() {
  if (!seenTab) {
    uint32_t cap = 16384;
    size_t bytes = cap * sizeof(SeenSlot);
#if defined(BOARD_HAS_PSRAM) || defined(CONFIG_SPIRAM)
    if (psramFound()) seenTab = (SeenSlot*)ps_malloc(bytes);
#endif
    if (!seenTab) { cap = 4096; bytes = cap * sizeof(SeenSlot); seenTab = (SeenSlot*)malloc(bytes); }
    seenCap = seenTab ? cap : 0;
  }
  if (seenTab) memset(seenTab, 0, seenCap * sizeof(SeenSlot));
  seenUsed = 0;
}

static uint32_t macHash(const char* m, uint8_t kind) {
  uint32_t h = 2166136261u ^ kind;
  while (m && *m) { h ^= (uint8_t)toupper(*m++); h *= 16777619u; }
  return h ? h : 1;
}

// 0 = brand new, 1 = known but much stronger now, 2 = duplicate
static int seenCheck(const char* mac, uint8_t kind, int rssi) {
  if (!seenTab || !seenCap) return 0;
  if (seenUsed > (seenCap * 7) / 8) {   // table nearly full: start fresh
    memset(seenTab, 0, seenCap * sizeof(SeenSlot));
    seenUsed = 0;
  }
  uint32_t h = macHash(mac, kind);
  uint32_t mask = seenCap - 1;
  uint32_t i = h & mask;
  while (seenTab[i].h) {
    if (seenTab[i].h == h) {
      if (rssi >= seenTab[i].best + 10) { seenTab[i].best = (int8_t)rssi; return 1; }
      return 2;
    }
    i = (i + 1) & mask;
  }
  seenTab[i].h = h;
  seenTab[i].best = (int8_t)constrain(rssi, -127, 0);
  seenUsed++;
  return 0;
}

// ---------- Session stats ----------
unsigned long wdStartMs = 0;
unsigned long wdSweepStartMs = 0;
unsigned long wdPhaseStartMs = 0;
unsigned long wdLastSweepMs = 0;      // duration of the last full sweep
int  sweepNew24 = 0, sweepNew5 = 0, sweepNewBle = 0;
uint32_t rowsLogged = 0;
bool wdWaitingGps = false;
double wdDistM = 0;
double wdLastLat = 0, wdLastLng = 0;
bool wdHaveLast = false;
int  wdBestRssi = -127;
char wdBestName[24] = "";
uint32_t recBestSession = 0, recLifetime = 0, recSessions = 0;
bool wdNewRecord = false;
uint32_t wdLastSessionTotal = 0;
unsigned long wdLastSessionMs = 0;

uint32_t sessionUnique() { return (uint32_t)(sessionWifi24Total + sessionWifi5Total + sessionBleTotal); }

void loadRecords() {
  Preferences p;
  if (!p.begin("skirf_rec", true)) return;
  recBestSession = p.getUInt("best", 0);
  recLifetime = p.getUInt("life", 0);
  recSessions = p.getUInt("sess", 0);
  p.end();
}
void saveRecords() {
  Preferences p;
  if (!p.begin("skirf_rec", false)) return;
  p.putUInt("best", recBestSession);
  p.putUInt("life", recLifetime);
  p.putUInt("sess", recSessions);
  p.end();
}

// ---------- Storage ----------
// Card clock: starts at 16 MHz; every remount after a failed write steps down, because the
// card shares the display's bus and long or noisy wiring can corrupt writes at speed.
uint32_t sdMaxHz = 16000000, sdHzNow = 0;
uint8_t logStoreMode = 0;          // 0 auto (card, flash if the card fails), 1 card only, 2 flash only
bool tryMountSd() {
  if (sdReady) return true;
  SPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);  // Tab5 microSD slot in SPI mode
  delay(30);
  const uint32_t speeds[] = { 16000000, 8000000, 4000000, 1000000, 400000 };
  for (uint32_t hz : speeds) {
    if (hz > sdMaxHz) continue;
    if (SD.begin(SD_CS, SPI, hz)) {
      sdReady = true; sdHzNow = hz;
      Serial.printf("SD OK @ %lu Hz\n", (unsigned long)hz);
      return true;
    }
    SD.end();
    delay(20);
  }
  sdHzNow = 0;
  Serial.println("SD FAIL");
  return false;
}
void sdStepDown() {   // next mount uses a slower clock
  if (sdHzNow > 1000000) sdMaxHz = sdHzNow / 2;
  Serial.printf("SD clock capped at %lu Hz\n", (unsigned long)sdMaxHz);
}

// Logs a run had to save in the board's flash (card missing or failing at the time) are
// moved onto the card as soon as it works again, so the Logs list, the portal and uploads
// (which use the card when there is one) never lose sight of them.
bool isCsvName(const String& name);
static void migrateFlashLogs(bool force = false) {
  if (wardriveActive || logStoreMode == 2) return;
  static unsigned long lastTry = 0;
  if (!force && lastTry && millis() - lastTry < 5000) return;
  lastTry = millis();
  if (!flashUp()) return;
  String names[16]; int n = 0;
  File root = LittleFS.open("/");
  if (root) {
    File f = root.openNextFile();
    while (f && n < 16) {
      String name = f.name(); if (name.startsWith("/")) name = name.substring(1);
      if (!f.isDirectory() && isCsvName(name)) names[n++] = name;
      f = root.openNextFile();
    }
    root.close();
  }
  for (int i = 0; i < n; i++) {
    String path = "/" + names[i];
    tft.waitDMA(); tft.endWrite();
    File src = LittleFS.open(path, FILE_READ);
    if (!src) continue;
    String dstPath = path;
    if (SD.exists(dstPath)) {
      File have = SD.open(dstPath, FILE_READ);
      bool same = have && have.size() == src.size();
      if (have) have.close();
      if (same) { src.close(); continue; }                 // already copied
      dstPath = "/" + names[i].substring(0, names[i].length() - 4) + "_flash.csv";
      if (SD.exists(dstPath)) { src.close(); continue; }
    }
    File dst = SD.open(dstPath, FILE_WRITE);
    bool ok = (bool)dst;
    uint8_t buf[512];
    while (ok && src.available()) { int k = src.read(buf, sizeof(buf)); if (k <= 0) break; ok = dst.write(buf, k) == (size_t)k; }
    size_t want = src.size();
    src.close();
    if (dst) dst.close();
    if (ok) { File chk = SD.open(dstPath, FILE_READ); ok = chk && chk.size() == want; if (chk) chk.close(); }
    // Copy only: the flash copy stays until the user moves it (Settings > Storage), which
    // re-checks the card copy after a fresh mount before deleting anything.
    if (ok) Serial.printf("Copied %s from board flash to the card (flash copy kept)\n", names[i].c_str());
    else { Serial.printf("Could not copy %s to the card\n", names[i].c_str()); SD.remove(dstPath); }
  }
}

bool openLogFS() {
  if (logStoreMode == 2) { if (LittleFS.begin(true)) { logUseLittleFS = true; return true; } return false; }
  if (tryMountSd()) { logUseLittleFS = false; migrateFlashLogs(); return true; }
  if (logStoreMode == 1) return false;                 // card only: never fall back to flash
  if (LittleFS.begin(true)) { logUseLittleFS = true; return true; }
  return false;
}

// The filesystem that holds wardrive logs (SD, or internal flash fallback)
fs::FS& logFs() {
  if (!logUseLittleFS && sdReady) return SD;
  return LittleFS;
}

File openLogFile(const char* path, const char* mode) {
  return logFs().open(path, mode);
}

// ---------- Logs on both stores ----------
// A log can be on the card, in the board's flash, or both. Everything that lists, opens or
// deletes logs looks at both, so a log never "disappears" because the board switched stores.
uint8_t fileWhere[MAX_LOG_FILES];        // per Logs-list row: 1 card, 2 flash, 3 both
static bool flashUp() { return LittleFS.begin(false); }   // never formats

File logOpenRead(const String &path) {
  tft.waitDMA(); tft.endWrite();
  if (sdReady) { File f = SD.open(path, FILE_READ); if (f) return f; }
  if (flashUp()) { File f = LittleFS.open(path, FILE_READ); if (f) return f; }
  return File();
}
bool logExistsAny(const String &path) {
  tft.waitDMA(); tft.endWrite();
  return (sdReady && SD.exists(path)) || (flashUp() && LittleFS.exists(path));
}
int logRemoveAny(const String &path) {
  tft.waitDMA(); tft.endWrite();
  int n = 0;
  if (sdReady && SD.exists(path) && SD.remove(path)) n++;
  if (flashUp() && LittleFS.exists(path) && LittleFS.remove(path)) n++;
  return n;
}
bool isCsvName(const String& name);
static void listOneStore(fs::FS &store, uint8_t bit, String* names, uint32_t* sizes, uint8_t* where, int &n, int maxN) {
  File root = store.open("/");
  if (!root) return;
  File f = root.openNextFile();
  while (f) {
    String name = f.name(); if (name.startsWith("/")) name = name.substring(1);
    if (!f.isDirectory() && isCsvName(name)) {
      int k = -1;
      for (int i = 0; i < n; i++) if (names[i] == name) { k = i; break; }
      if (k >= 0) { if (where) where[k] |= bit; if (sizes && f.size() > sizes[k]) sizes[k] = f.size(); }
      else if (n < maxN) { names[n] = name; if (sizes) sizes[n] = f.size(); if (where) where[n] = bit; n++; }
    }
    f = root.openNextFile();
  }
  root.close();
}
// Every log on the card and in flash, newest first (by the date in the name).
int listAllLogs(String* names, int maxN, uint32_t* sizes = nullptr, uint8_t* where = nullptr) {
  tft.waitDMA(); tft.endWrite();
  int n = 0;
  if (sdReady) listOneStore(SD, 1, names, sizes, where, n, maxN);
  if (flashUp()) listOneStore(LittleFS, 2, names, sizes, where, n, maxN);
  auto key = [](const String &s) { int i = s.indexOf('_', 9); return (s.startsWith("SKIrf_WD_") && i > 0) ? s.substring(i + 1) : String(""); };
  for (int i = 1; i < n; i++) {
    String cn = names[i], ck = key(cn); uint32_t cs = sizes ? sizes[i] : 0; uint8_t cw = where ? where[i] : 0;
    int j = i - 1;
    while (j >= 0 && key(names[j]) < ck) { names[j + 1] = names[j]; if (sizes) sizes[j + 1] = sizes[j]; if (where) where[j + 1] = where[j]; j--; }
    names[j + 1] = cn; if (sizes) sizes[j + 1] = cs; if (where) where[j + 1] = cw;
  }
  return n;
}

// ---------- WiGLE 1.6 CSV writer ----------
// The run's file is opened ONCE, before Wi-Fi and Bluetooth start, and stays open for the
// whole run: opening a file on the card needs internal RAM, and with both radios running
// there is not enough of it, so re-opening the file for every batch made the writes fail
// mid-run while a card test (radios off) passed. Rows wait in a PSRAM buffer (512 KB, about
// 4,700 rows) and are only dropped from it once they are on the card; at the end of a run
// the radios are switched off first and whatever is left is written then.
static char* wdLogBuf = nullptr;
static size_t wdLogCap = 0, wdLogLen = 0;
static File wdLogFile;
static bool wdLogOpen = false;

// Run statistics for the journal and Settings > Storage
uint32_t wdLogWrites = 0, wdLogWriteFails = 0, wdLogBytes = 0;
int wdLogLastErrno = 0;
String wdLogLastErr = "";
String wdLastRunLine = "";   // last journal line, shown in Settings > Storage

// The card driver can't DMA from PSRAM: a big write straight from the PSRAM buffer makes it
// allocate on-chip bounce buffers, which fail while Wi-Fi and Bluetooth hold the RAM. Copy
// through a small static on-chip buffer instead, 512 bytes (one sector) at a time.
static size_t wdLogWriteChunked(const uint8_t* src, size_t len) {
  static uint8_t bounce[512];
  size_t done = 0;
  while (done < len) {
    size_t n = len - done; if (n > sizeof(bounce)) n = sizeof(bounce);
    memcpy(bounce, src + done, n);
    errno = 0;
    size_t w = wdLogFile.write(bounce, n);
    if (w != n) { wdLogLastErrno = errno; done += w; break; }
    done += n;
  }
  return done;
}


bool wdLogFailed = false;          // the last write did not reach the log (shown on the run screen)
String wdLogSummary = "";          // run report: "152 rows saved to microSD"
uint16_t wdLogSummaryCol = 0;
static const char WD_CSV_HEADER[] =
  "WigleWifi-1.6,appRelease=" SKIRF_APP_RELEASE ",model=M5Stack-Tab5,release=" SKIRF_APP_RELEASE
  ",device=SKIrf-Wardriver,display=MIPI-DSI,board=" SKIRF_TAB5_BOARD ",brand=SKIrf,star=Sol,body=3,subBody=0\n"
  "MAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,CurrentLatitude,CurrentLongitude,AltitudeMeters,AccuracyMeters,RCOIs,MfgrId,Type\n";

static void wdLogBufInit() {
  if (wdLogBuf) return;
#ifndef SKIRF_HOST_PREVIEW
  wdLogBuf = (char*)heap_caps_malloc(512 * 1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (wdLogBuf) wdLogCap = 512 * 1024;
#endif
  if (!wdLogBuf) { wdLogBuf = (char*)malloc(4096); wdLogCap = wdLogBuf ? 4096 : 0; }
}

static bool wdLogOpenFile(const char* mode) {
  tft.waitDMA(); tft.endWrite();   // the card shares the display's SPI bus
  if (wdLogOpen) { wdLogFile.close(); wdLogOpen = false; }
  wdLogFile = openLogFile(wardriveFile.c_str(), mode);
  wdLogOpen = (bool)wdLogFile;
  return wdLogOpen;
}

// Create the run's file with its header and keep it open. Called before the radios start.
bool wdLogBegin() {
  wdLogBufInit();
  wdLogLen = 0;
  if (!wdLogOpenFile(FILE_WRITE)) { wdLogFailed = true; wdLogLastErr = "could not create the file"; return false; }
  size_t hl = strlen(WD_CSV_HEADER);
  wdLogWrites = wdLogWriteFails = wdLogBytes = 0; wdLogLastErr = "";
  bool ok = wdLogWriteChunked((const uint8_t*)WD_CSV_HEADER, hl) == hl;
  wdLogFile.flush();
  wdLogFailed = !ok;
  if (!ok) wdLogLastErr = "header write failed errno " + String(wdLogLastErrno);
  return ok;
}

// Write what is buffered. Rows leave the buffer only once they are written.
void wdLogFlush() {
  if (!wdLogLen || wardriveFile == "") return;
  if (!wdLogOpen && !wdLogOpenFile(FILE_APPEND)) {
    wdLogWriteFails++;
    wdLogLastErr = "reopen failed, RAM " + String(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024) + " KB";
    if (!wdLogFailed) Serial.printf("Log: cannot open %s (internal RAM free %u)\n", wardriveFile.c_str(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    wdLogFailed = true;
    return;
  }
  tft.waitDMA(); tft.endWrite();
  size_t w = wdLogWriteChunked((const uint8_t*)wdLogBuf, wdLogLen);
  wdLogFile.flush();
  wdLogWrites++;
  wdLogBytes += w;
  if (w == wdLogLen) { wdLogLen = 0; wdLogFailed = false; return; }
  wdLogWriteFails++;
  wdLogLastErr = "write " + String((unsigned)w) + "/" + String((unsigned)wdLogLen) + " errno " + String(wdLogLastErrno) +
                 ", RAM " + String(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024) + " KB";
  // Partial or failed write: drop only what reached the file, keep the rest, reopen next time.
  if (w > 0 && w < wdLogLen) { memmove(wdLogBuf, wdLogBuf + w, wdLogLen - w); wdLogLen -= w; }
  Serial.printf("Log: write failed (%u of %u bytes, internal RAM free %u)\n", (unsigned)w, (unsigned)wdLogLen, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  wdLogFile.close(); wdLogOpen = false;
  wdLogFailed = true;
}

// End of run (radios already off): write the rest, with a remount and, in Auto mode only,
// the board's flash as the last resort.
void wdLogFinish() {
  wdLogFlush();
  if (wdLogLen) {
    Serial.println("Log: remounting the card for the final write");
    if (wdLogOpen) { wdLogFile.close(); wdLogOpen = false; }
    if (!logUseLittleFS) { SD.end(); sdReady = false; sdStepDown(); delay(30); tryMountSd(); }
    wdLogFlush();
  }
  if (wdLogLen && !logUseLittleFS && logStoreMode == 0 && LittleFS.begin(true)) {
    Serial.println("Log: card still refuses - saving this run in the board's flash");
    logUseLittleFS = true;
    if (wdLogOpenFile(FILE_WRITE)) {
      wdLogWriteChunked((const uint8_t*)WD_CSV_HEADER, strlen(WD_CSV_HEADER));
      wdLogFile.flush();
      wdLogFlush();
    }
  }
  if (wdLogOpen) { wdLogFile.close(); wdLogOpen = false; }
}

static void wdLogAppend(const char* line) {
  wdLogBufInit();
  size_t n = strlen(line);
  if (wdLogLen + n >= wdLogCap) wdLogFlush();
  if (wdLogLen + n >= wdLogCap) { wdLogFailed = true; return; }   // buffer full and the card refuses
  memcpy(wdLogBuf + wdLogLen, line, n);
  wdLogLen += n;
}

static void csvClean(const char* in, char* out, size_t outSz) {
  size_t o = 0;
  for (const char* p = in ? in : ""; *p && o + 1 < outSz; p++) {
    char c = *p;
    if ((uint8_t)c < 0x20) continue;     // drop control chars
    if (c == ',') c = ' ';
    if (c == '"') c = '\'';
    out[o++] = c;
  }
  out[o] = 0;
}

int wifiChanToFreq(int ch) {
  if (ch >= 1 && ch <= 13) return 2407 + ch * 5;
  if (ch == 14) return 2484;
  if (ch >= 32) return 5000 + ch * 5;
  return 0;
}

// Writes one observation. Only called with a valid GPS fix + UTC date.
void logWigleRow(const char* mac, const char* ssid, const char* authMode,
                 int channel, int rssi, const char* type, int mfgr = -1) {
  if (!wardriveActive || wardriveFile == "") return;
  if (!gpsValid || !gps.date.isValid() || gps.date.year() < 2020) return;
  char firstSeen[32];
  snprintf(firstSeen, sizeof(firstSeen), "%04d-%02d-%02d %02d:%02d:%02d",
           gps.date.year(), gps.date.month(), gps.date.day(),
           gps.time.hour(), gps.time.minute(), gps.time.second());
  float acc = gps.hdop.isValid() ? (float)gps.hdop.hdop() * 4.0f : 10.0f;
  if (acc < 2.0f) acc = 2.0f;
  char clean[40];
  csvClean(ssid, clean, sizeof(clean));
  bool ble = (type[0] == 'B');
  char freq[12] = "";
  if (!ble) snprintf(freq, sizeof(freq), "%d", wifiChanToFreq(channel));
  char mf[12] = "";
  if (ble && mfgr >= 0) snprintf(mf, sizeof(mf), "%d", mfgr);
  char line[256];
  snprintf(line, sizeof(line), "%s,%s,%s,%s,%d,%s,%d,%.6f,%.6f,%.1f,%.1f,,%s,%s\n",
           mac, clean, authMode, firstSeen, ble ? 0 : channel, freq, rssi,
           gpsLat, gpsLng, gpsAlt, acc, mf, type);
  wdLogAppend(line);
  rowsLogged++;
}

static const char* wigleAuthStr(wifi_auth_mode_t auth) {
  switch (auth) {
    case WIFI_AUTH_OPEN:            return "[ESS]";
    case WIFI_AUTH_WEP:             return "[WEP][ESS]";
    case WIFI_AUTH_WPA_PSK:         return "[WPA-PSK-TKIP][ESS]";
    case WIFI_AUTH_WPA2_PSK:        return "[WPA2-PSK-CCMP][ESS]";
    case WIFI_AUTH_WPA_WPA2_PSK:    return "[WPA-PSK-CCMP][WPA2-PSK-CCMP][ESS]";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "[WPA2-EAP-CCMP][ESS]";
    case WIFI_AUTH_WPA3_PSK:        return "[RSN-SAE-CCMP][ESS]";
    case WIFI_AUTH_WPA2_WPA3_PSK:   return "[WPA2-PSK-CCMP][RSN-SAE-CCMP][ESS]";
    case WIFI_AUTH_OWE:             return "[RSN-OWE-CCMP][ESS]";
    case WIFI_AUTH_WAPI_PSK:        return "[WAPI-PSK][ESS]";
    case WIFI_AUTH_WPA3_ENT_192:    return "[RSN-EAP-SUITE-B-192][ESS]";
    default:                        return "[WPA2-EAP-CCMP][ESS]";
  }
}

static bool channelIs5GHz(int ch) { return ch >= 32; }

static bool proAcceptRssi(int rssi, bool ble) {
  int mn = ble ? wdBleRssiMin : wdWifiRssiMin;
  int mx = ble ? wdBleRssiMax : wdWifiRssiMax;
  if (proMode) {
    int pmn = ble ? proBleRssiMin : proWifiRssiMin;
    int pmx = ble ? proBleRssiMax : proWifiRssiMax;
    if (pmn > mn) mn = pmn;
    if (pmx < mx) mx = pmx;
  }
  if (mn > mx) { int t = mn; mn = mx; mx = t; }
  return rssi >= mn && rssi <= mx;
}

static bool proChanOk(int ch) {
  int mode = wdChanFilter;
  if (proMode && proChanMode != 0) mode = proChanMode;
  if (mode == 1) return ch > 0 && ch < 32;
  if (mode == 2) return ch >= 32;
  if (mode == 3) return ch == 1 || ch == 6 || ch == 11;
  return true;
}

static bool proGpsAccOk() {
  if (wdGpsGate) {
    if (!gpsValid) return false;
    if (gpsSats < wdGpsMinSats) return false;
  }
  if (!proMode) return true;
  if (proGpsGate && !gpsValid) return false;
  if (proAccMode == 0) return true;
  if (!gpsValid) return false;
  if (proAccMode == 3) return gpsSats >= 6;
  if (!gps.hdop.isValid()) return false;
  float hd = gps.hdop.value() / 100.0f;
  if (proAccMode == 1) return hd <= 5.0f;
  if (proAccMode == 2) return hd <= 2.0f;
  return true;
}

static void proPushHit(const char* name, int rssi, char kind, uint8_t band = 0) {
  ProHit &h = proHits[proHitHead];
  memset(h.name, 0, sizeof(h.name));
  strncpy(h.name, (name && name[0]) ? name : "--", sizeof(h.name) - 1);
  h.rssi = rssi;
  h.kind = kind;
  h.band = band ? band : (kind == 'B' ? 3 : 1);
  proHitHead = (proHitHead + 1) % PRO_HITS;
  if (proHitN < PRO_HITS) proHitN++;
}

// Decide whether an observation is written: new MAC, or a much stronger
// re-sighting (better location for WiGLE). PRO + DEDUPE OFF logs everything.
static int wdObserve(const char* mac, uint8_t kind, int rssi) {
  int s = seenCheck(mac, kind, rssi);
  if (proMode && !proDedupe) return (s == 0) ? 0 : 1;
  if (proMode && proDedupe) return s == 0 ? 0 : 2;
  return s;
}

void scopeAddBlip(const char* mac, int rssi, uint8_t kind);

// ---------- Wi-Fi: direct ESP-IDF scan ----------
volatile bool wdWifiScanDone = false;
volatile bool wdBleScanDone = false;
bool wdBleFailed = false;          // Bluetooth could not start or would not scan this run (shown on the run screen)
uint16_t wdBleStartFails = 0;
bool wdBleRecoverTried = false;
String wdBleErr = "";              // why Bluetooth is off this run, e.g. "start failed, 38 KB free"
extern "C" int ble_hs_synced(void);
extern "C" int ble_gap_disc_active(void);
bool wdScanEvtRegistered = false;
bool wdLocalScanning = false;      // the Tab5's C6 is sweeping 2.4 GHz
bool wdC5Scanning = false;         // the C5 on the link is sweeping (5 GHz)
uint32_t wdC5Rows = 0;             // APs the C5 reported this run
bool wdWifiFailed = false; uint16_t wdWifiStartFails = 0; String wdWifiErr = "";

static void wdScanDoneEvt(void*, esp_event_base_t, int32_t, void*) { wdWifiScanDone = true; }
static void wdBleDoneCb(BLEScanResults) { wdBleScanDone = true; }

bool wdStartWifiScan() {
  if (!wdScanEvtRegistered) {
    if (esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, &wdScanDoneEvt, NULL) == ESP_OK)
      wdScanEvtRegistered = true;
  }
  wifi_scan_config_t c;
  memset(&c, 0, sizeof(c));
  c.show_hidden = true;
  c.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  c.scan_time.active.min = wdActMinMs;
  c.scan_time.active.max = wdActMaxMs;
  c.scan_time.passive = wdPassiveMs;
  int mode = (proMode && proChanMode != 0) ? proChanMode : wdChanFilter;
  const uint16_t all24 = 0x3FFE;                         // ch 1-13
  const uint32_t nonDfs5 = 0x1Eu | (0x1Fu << 21);        // 36-48 + 149-165
  if (mode == 1) { c.channel_bitmap.ghz_2_channels = all24; c.channel_bitmap.ghz_5_channels = 1; }
  else if (mode == 2) { c.channel_bitmap.ghz_2_channels = 1; c.channel_bitmap.ghz_5_channels = 0; }
  else if (mode == 3) { c.channel_bitmap.ghz_2_channels = (1 << 1) | (1 << 6) | (1 << 11); c.channel_bitmap.ghz_5_channels = 1; }
  else if (wdSkipDfsMost && (proSweepCount % 3) != 0) {
    // Fast sweep: every 2.4 channel + the busy non-DFS 5 GHz blocks.
    // Every third sweep is a full sweep that includes passive DFS channels.
    c.channel_bitmap.ghz_2_channels = all24;
    c.channel_bitmap.ghz_5_channels = nonDfs5;
  }
  // Tab5 split: the on-board ESP32-C6 sweeps 2.4 GHz, the ESP32-C5 on the link sweeps
  // 5 GHz at the same time. Bitmaps: 0 = every channel, 1 = none (bit 0 is not a channel).
  uint16_t want24 = c.channel_bitmap.ghz_2_channels;
  uint32_t want5  = c.channel_bitmap.ghz_5_channels;
  bool need24 = (want24 != 1), need5 = (want5 != 1);
  bool c5Up = c5.linked();
  // no 2.4 GHz from the C6 (it failed 3 times in a row): let the C5 do both bands
  bool c5Does24 = need24 && wdWifiFailed && c5Up;
  wdLocalScanning = false; wdC5Scanning = false;
  wdWifiScanDone = false;
  if (c5Up && (need5 || c5Does24)) {
    wdC5Scanning = c5.requestScan(c5Does24 ? want24 : 1, need5 ? want5 : 1,
                                  wdActMinMs, wdActMaxMs, wdPassiveMs);
  }
  if (need24 && !c5Does24) {
    c.channel_bitmap.ghz_2_channels = want24;
    c.channel_bitmap.ghz_5_channels = 0;     // the C6 has no 5 GHz: leave it at "default"
    esp_err_t e = esp_wifi_scan_start(&c, false);
    if (e != ESP_OK) {
      wdWifiErr = String(esp_err_to_name(e)) + ", " + String((unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024)) + " KB free";
      Serial.printf("Wi-Fi (C6) scan would not start: %s\n", wdWifiErr.c_str());
      if (++wdWifiStartFails >= 3) wdWifiFailed = true;
    } else {
      wdLocalScanning = true;
      wdWifiStartFails = 0; wdWifiFailed = false; wdWifiErr = "";
    }
  }
  if (!wdLocalScanning) wdWifiScanDone = true;   // nothing to wait for on the C6
  return wdLocalScanning || wdC5Scanning;
}

// ---- Channel waterfall (live run): one row per sweep, one column per Wi-Fi channel ----
static const uint8_t WF_CH5[] = { 36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124,
                                  128, 132, 136, 140, 144, 149, 153, 157, 161, 165 };
#if SKIRF_TAB5_5GHZ
#define WF_BINS (14 + (int)sizeof(WF_CH5))
#else
#define WF_BINS 14
#endif
#define WF_ROWS 56
uint16_t wfCur[WF_BINS];             // this sweep: RSSI-weighted sightings per channel
uint8_t wfRows[WF_ROWS][WF_BINS];    // finished sweeps, newest at wfHead
int wfHead = -1, wfCount = 0;
uint32_t wfVersion = 0;
static int wfBin(int ch) {
  if (ch >= 1 && ch <= 14) return ch - 1;
#if SKIRF_TAB5_5GHZ
  for (int i = 0; i < (int)sizeof(WF_CH5); i++) if (WF_CH5[i] == ch) return 14 + i;
#endif
  return -1;
}
static void wfSee(int ch, int rssi) {
  int b = wfBin(ch);
  if (b < 0) return;
  int wgt = constrain((rssi + 96) / 4, 1, 16);
  wfCur[b] = (uint16_t)min(60000, wfCur[b] + wgt);
}
static void wfPushRow() {
  wfHead = (wfHead + 1) % WF_ROWS;
  for (int i = 0; i < WF_BINS; i++) { wfRows[wfHead][i] = (uint8_t)min(255, wfCur[i] * 10); wfCur[i] = 0; }
  if (wfCount < WF_ROWS) wfCount++;
  wfVersion++;
}
static void wfReset() { memset(wfCur, 0, sizeof(wfCur)); wfHead = -1; wfCount = 0; wfVersion++; }

// One access point from either radio (the Tab5's C6 or the C5 on the link)
static void wdTakeAp(const uint8_t* bssid, const char* ssid, wifi_auth_mode_t auth, int ch, int rssi, int& seen24, int& seen5) {
  char mac[18];
  {
    bool is5 = channelIs5GHz(ch);
    if (!proChanOk(ch)) return;
    if (unitRole == UNIT_NODE && !meshForwardChan(ch)) return;   // another node covers this channel
    if (!proAcceptRssi(rssi, false)) return;
    if (proMode && proSkipOpen && auth == WIFI_AUTH_OPEN) return;
    if (is5) seen5++; else seen24++;
    wfSee(ch, rssi);
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
             bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5]);
    int s = wdObserve(mac, is5 ? 2 : 1, rssi);
    if (s == 2) return;
    if (unitRole == UNIT_NODE) meshNodePushWifi(bssid, ssid, auth, ch, rssi);   // the Core logs it with its GPS
    else logWigleRow(mac, ssid, wigleAuthStr(auth), ch, rssi, "WIFI");
    if (s == 0) {
      if (is5) { sessionWifi5Total++; sweepNew5++; } else { sessionWifi24Total++; sweepNew24++; }
      sessionWifiTotal++;
      proPushHit(ssid[0] ? ssid : mac, rssi, 'W', is5 ? 2 : 1);
      scopeAddBlip(mac, rssi, is5 ? 2 : 1);
      if (rssi > wdBestRssi) { wdBestRssi = rssi; strncpy(wdBestName, ssid[0] ? ssid : mac, sizeof(wdBestName) - 1); }
    }
    if (rssi < proRssiSeenMin) proRssiSeenMin = rssi;
    if (rssi > proRssiSeenMax) proRssiSeenMax = rssi;
  }
}

static C5Ap* c5Batch = nullptr;
void wdHarvestWifi() {
  int seen24 = 0, seen5 = 0;
  if (wdLocalScanning) {
    wifi_ap_record_t r;
    while (esp_wifi_scan_get_ap_record(&r) == ESP_OK)
      wdTakeAp(r.bssid, (const char*)r.ssid, r.authmode, r.primary, r.rssi, seen24, seen5);
    esp_wifi_clear_ap_list();
    wdLocalScanning = false;
  }
  if (wdC5Scanning) {
    if (!c5Batch) {
      c5Batch = (C5Ap*)heap_caps_malloc(sizeof(C5Ap) * SkiC5Link::MAX_AP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!c5Batch) c5Batch = (C5Ap*)malloc(sizeof(C5Ap) * SkiC5Link::MAX_AP);
    }
    if (!c5.done()) c5.stop();       // timed out: take whatever arrived
    int n = c5Batch ? c5.take(c5Batch, SkiC5Link::MAX_AP) : 0;
    for (int i = 0; i < n; i++)
      wdTakeAp(c5Batch[i].bssid, c5Batch[i].ssid, (wifi_auth_mode_t)c5Batch[i].auth, c5Batch[i].ch, c5Batch[i].rssi, seen24, seen5);
    wdC5Rows += n;
    wdC5Scanning = false;
  }
  if (unitRole == UNIT_NODE) meshReturnHome();   // back on the cluster channel
  wardriveWifi24Count = seen24;
  wardriveWifi5Count = seen5;
  wardriveWifiCount = seen24 + seen5;
}

// ---------- BLE: async scan ----------
bool wdStartBleScan() {
  if (huntC6.present()) { wdBleScanDone = false; return true; }   // the C6 engine scans all the time
  if (!pBLEScan) return false;
  int duty = proMode ? proBleDuty : wdBleDuty;
  pBLEScan->setActiveScan(proMode ? (duty == 2) : wdBleActive);
  pBLEScan->setInterval(80);
  pBLEScan->setWindow(duty == 0 ? 60 : 79);    // near 100% duty while BLE owns the radio
  wdBleScanDone = false;
  uint32_t sec = proMode ? (duty == 2 ? 2 : 1) : wdBleSec;
  bool ok = pBLEScan->start(sec, wdBleDoneCb, false);
  if (!ok) {
    wdBleStartFails++;
    unsigned kb = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
    if (!ble_hs_synced()) wdBleErr = "host not ready, " + String(kb) + " KB free";
    else if (ble_gap_disc_active()) wdBleErr = "scan stuck";
    else wdBleErr = "scan refused, " + String(kb) + " KB free";
    if (wdBleStartFails == 1 || wdBleStartFails % 20 == 0)
      Serial.printf("BLE scan would not start (%u times): %s\n", wdBleStartFails, wdBleErr.c_str());
    if (wdBleStartFails >= 3 && !wdBleRecoverTried) {
      // one recovery per run: restart the Bluetooth stack between sweeps
      wdBleRecoverTried = true;
      Serial.println("BLE: restarting the stack once");
      bleShutdown();
      if (BLEDevice::init("")) { pBLEScan = BLEDevice::getScan(); wdBleStartFails = 0; }
      else wdBleErr = "restart failed, " + String((unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024)) + " KB free";
    }
    if (wdBleStartFails >= 3) wdBleFailed = true;
  } else { wdBleStartFails = 0; wdBleFailed = false; wdBleErr = ""; }
  return ok;
}

// Advertisements from HUNTR/SEEKR's C6 radio engine, collected since the last sweep
void wdHarvestBleHunt() {
  HuntBle e;
  int seen = 0;
  char addr[18];
  for (int budget = SkiHuntC6::RING; budget > 0 && huntC6.pop(e); budget--) {
    int rssi = e.rssi;
    if (!proAcceptRssi(rssi, true)) continue;
    seen++;
    snprintf(addr, sizeof(addr), "%02x:%02x:%02x:%02x:%02x:%02x", e.mac[0], e.mac[1], e.mac[2], e.mac[3], e.mac[4], e.mac[5]);
    int s = wdObserve(addr, 3, rssi);
    if (s == 2) continue;
    if (unitRole == UNIT_NODE) meshNodePushBle(e.mac, e.name, e.atype, rssi, e.mfgr);
    else logWigleRow(addr, e.name, "Misc [LE]", 0, rssi, "BLE", e.mfgr);
    if (s == 0) {
      sessionBleTotal++;
      sweepNewBle++;
      proPushHit(e.name[0] ? e.name : addr, rssi, 'B');
      scopeAddBlip(addr, rssi, 3);
    }
    if (rssi < proRssiSeenMin) proRssiSeenMin = rssi;
    if (rssi > proRssiSeenMax) proRssiSeenMax = rssi;
  }
  wardriveBleCount = seen;
  wdBleFailed = huntC6.bleErr() != 0;
  wdBleErr = wdBleFailed ? String("C6 engine error ") + String((int)huntC6.bleErr()) : String("");
}

void wdHarvestBle() {
  if (huntC6.present()) { wdHarvestBleHunt(); return; }
  if (!pBLEScan) return;
  BLEScanResults* found = pBLEScan->getResults();
  int seen = 0;
  if (found) {
    int count = found->getCount();
    for (int i = 0; i < count; i++) {
      BLEAdvertisedDevice d = found->getDevice(i);
      int rssi = d.getRSSI();
      if (!proAcceptRssi(rssi, true)) continue;
      seen++;
      String addr = d.getAddress().toString();
      int s = wdObserve(addr.c_str(), 3, rssi);
      if (s == 2) continue;
      String name = d.haveName() ? String(d.getName().c_str()) : String("");
      int mfgr = -1;
      if (d.haveManufacturerData()) {
        String md = d.getManufacturerData();
        if (md.length() >= 2) mfgr = (uint8_t)md[0] | ((uint8_t)md[1] << 8);
      }
      if (unitRole == UNIT_NODE) {
        uint8_t bda[6];
        if (meshParseMac(addr.c_str(), bda)) meshNodePushBle(bda, name.c_str(), (uint8_t)d.getAddressType(), rssi, mfgr);
      } else logWigleRow(addr.c_str(), name.c_str(), "Misc [LE]", 0, rssi, "BLE", mfgr);
      if (s == 0) {
        sessionBleTotal++;
        sweepNewBle++;
        proPushHit(name.length() ? name.c_str() : addr.c_str(), rssi, 'B');
        scopeAddBlip(addr.c_str(), rssi, 3);
      }
      if (rssi < proRssiSeenMin) proRssiSeenMin = rssi;
      if (rssi > proRssiSeenMax) proRssiSeenMax = rssi;
    }
  }
  pBLEScan->clearResults();
  wardriveBleCount = seen;
}

// ---------- Cluster: Core side ----------
// A Core does not scan. It logs what its nodes send, stamped with its own GPS fix and clock.
static bool coreCanLog() {
  return gpsValid && gps.date.isValid() && gps.date.year() >= 2020 && proGpsAccOk();
}

void coreDrain() {
  static unsigned long lastFlush = 0, lastTick = 0;
  bool can = coreCanLog();
  if (wdWaitingGps == can) {                // flag flips: refresh the status line
    wdWaitingGps = !can;
    if (currentScreen == WARDRIVING_SCREEN) updateWardrivingScreen();
  }
  int newRows = 0, got = 0;
  MeshWifiRow w;
  for (int budget = 48; budget > 0 && meshPopWifi(w); budget--) {
    if (!can) { meshCoreDropNoGps++; continue; }
    int ch = w.ch, rssi = w.rssi;
    if (!proChanOk(ch) || !proAcceptRssi(rssi, false)) continue;
    wifi_auth_mode_t am = meshAuthToWifi(w.auth);
    if (proMode && proSkipOpen && am == WIFI_AUTH_OPEN) continue;
    char mac[18]; meshMacStr(w.bssid, mac);
    bool is5 = channelIs5GHz(ch);
    got++;
    int s = wdObserve(mac, is5 ? 2 : 1, rssi);
    if (s == 2) continue;
    logWigleRow(mac, w.ssid, wigleAuthStr(am), ch, rssi, "WIFI");
    if (s == 0) {
      if (is5) { sessionWifi5Total++; sweepNew5++; } else { sessionWifi24Total++; sweepNew24++; }
      sessionWifiTotal++;
      newRows++;
      proPushHit(w.ssid[0] ? w.ssid : mac, rssi, 'W', is5 ? 2 : 1);
      scopeAddBlip(mac, rssi, is5 ? 2 : 1);
      if (rssi > wdBestRssi) { wdBestRssi = rssi; strncpy(wdBestName, w.ssid[0] ? w.ssid : mac, sizeof(wdBestName) - 1); }
    }
    if (rssi < proRssiSeenMin) proRssiSeenMin = rssi;
    if (rssi > proRssiSeenMax) proRssiSeenMax = rssi;
  }
  MeshBleRow b;
  for (int budget = 16; budget > 0 && meshPopBle(b); budget--) {
    if (!can) { meshCoreDropNoGps++; continue; }
    int rssi = b.rssi;
    if (!proAcceptRssi(rssi, true)) continue;
    char addr[18]; meshMacStr(b.bda, addr);
    for (char* p = addr; *p; p++) if (*p >= 'A' && *p <= 'F') *p += 32;
    got++;
    int s = wdObserve(addr, 3, rssi);
    if (s == 2) continue;
    logWigleRow(addr, b.name, "Misc [LE]", 0, rssi, "BLE", b.mfgr ? (int)b.mfgr : -1);
    if (s == 0) {
      sessionBleTotal++; sweepNewBle++; newRows++;
      proPushHit(b.name[0] ? b.name : addr, rssi, 'B');
      scopeAddBlip(addr, rssi, 3);
    }
    if (rssi < proRssiSeenMin) proRssiSeenMin = rssi;
    if (rssi > proRssiSeenMax) proRssiSeenMax = rssi;
  }
  if (got) { wardriveWifi24Count = got; wardriveBleCount = 0; }
  unsigned long now = millis();
  static unsigned long lastUi = 0;
  if ((got || newRows) && currentScreen == WARDRIVING_SCREEN && now - lastUi > 600) { lastUi = now; updateWardrivingScreen(); }   // live counts without leaving the page
  if (newRows && now - lastTick > 1500) { lastTick = now; M5.Speaker.tone(3200, 8); }
  if (wdLogLen && now - lastFlush > 4000) { lastFlush = now; wdLogFlush(); }
}

// ---------- Session control ----------
void startWardriving() {
  CRUMB("wd start");
  if (wardriveActive) return;
  if (apActive) stopPortalAP();

  freeLogNameLists();
  Serial.printf("Run start: on-chip RAM %u KB free, largest block %u KB\n", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024), (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
  seenInit();
  if (!openLogFS()) Serial.println("No SD and no LittleFS — scanning anyway, no file");

  // Unique, sortable file name. Never append to an older session's file.
  char base[48];
  snprintf(base, sizeof(base), "/SKIrf_WD_%s_%04d%02d%02d_%02d%02d%02d",
           wdTransportTag(-1),
           gps.date.isValid() && gps.date.year() > 2000 ? gps.date.year() : 2026,
           gps.date.month() > 0 ? gps.date.month() : 1,
           gps.date.day() > 0 ? gps.date.day() : 1,
           gps.time.hour(), gps.time.minute(), gps.time.second());
  String fn = String(base) + ".csv";
  for (int n = 2; n < 100 && logFs().exists(fn); n++) fn = String(base) + "_" + String(n) + ".csv";
  wardriveFile = (unitRole == UNIT_NODE) ? String("") : fn;   // a Node saves nothing: its Core does

  // Create the log (with its header) before the radios start: the card is set up while
  // internal memory is still free, and a card problem shows at once.
  if (unitRole == UNIT_NODE)
    Serial.println("Node: nothing is logged here, results go to the Core");
  else if (wdLogBegin())
    Serial.printf("Wardrive started: %s (%s)\n", wardriveFile.c_str(), logUseLittleFS ? "LittleFS" : "SD");
  else
    Serial.println("CSV not created - UI will still show live counts");

  // Bluetooth first, while the on-chip RAM is free: its controller needs a block of it, and
  // with Wi-Fi already running it could fail to start, leaving the run with 0 Bluetooth.
  wdBleFailed = false; wdBleStartFails = 0; wdBleRecoverTried = false; wdBleErr = "";
  wdWifiFailed = false; wdWifiStartFails = 0; wdWifiErr = "";
  if (unitRole != UNIT_CORE) huntC6.probe();   // which C6 firmware? (instant once known)
  if (huntC6.present() && unitRole != UNIT_CORE) {
    // HUNTR/SEEKR's C6 firmware: its radio engine scans Bluetooth; the P4's own Bluetooth cannot start
    huntC6.setBle(true, proMode ? (proBleDuty == 2) : wdBleActive);
    Serial.println("BLE: from the C6 radio engine (HUNTR/SEEKR firmware)");
  } else if (pBLEScan == nullptr && unitRole != UNIT_CORE) {   // a Core never scans Bluetooth: keep its RAM
    if (BLEDevice::init("")) pBLEScan = BLEDevice::getScan();
    else {
      wdBleFailed = true;
      wdBleErr = "start failed, " + String((unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024)) + " KB free";
      Serial.printf("BLE did not start (internal RAM %u KB) - this run is Wi-Fi only\n", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    }
  }

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(60);
  esp_wifi_set_ps(WIFI_PS_NONE);
#if defined(WIFI_BAND_MODE_AUTO)
  WiFi.setBandMode(WIFI_BAND_MODE_AUTO);
#endif
  esp_wifi_set_country_code(SKIRF_WIFI_COUNTRY, false);

  meshFailed = false; meshCoreDropNoGps = 0;
  if (unitRole != UNIT_SOLO) {                // Core or Node: bring up the cluster radio (ESP-NOW, channel 6)
    meshFailed = !meshBegin(unitRole);
    if (meshFailed) Serial.println("Cluster radio did not start");
  }

  wardriveActive = true;
  sessionWifiTotal = sessionWifi24Total = sessionWifi5Total = sessionBleTotal = 0;
  wardriveWifiCount = wardriveWifi24Count = wardriveWifi5Count = wardriveBleCount = 0;
  sweepNew24 = sweepNew5 = sweepNewBle = 0;
  proSweepCount = 0;
  wdC5Rows = 0;
  c5.clear();
  proRssiSeenMin = 0;
  proRssiSeenMax = -127;
  proHitN = 0;
  wfReset();
  proHitHead = 0;
  rowsLogged = 0;
  wdDistM = 0;
  wdHaveLast = false;
  wdBestRssi = -127;
  wdBestName[0] = 0;
  wdNewRecord = false;
  wdLogLen = 0;
  wdStartMs = millis();
  wdSweepStartMs = 0;
  lastWardriveScan = 0;
  scanPhase = 0;

  beep(2, 70);
}

void stopWardriving() {
  if (!wardriveActive) return;
  // Finish whatever radio work is in flight, then flush
  if (scanPhase == 1) { esp_wifi_scan_stop(); if (wdC5Scanning) c5.stop(); wdC5Scanning = wdLocalScanning = false; }
  if (scanPhase == 3 && pBLEScan) pBLEScan->stop();
  scanPhase = 0;
  wardriveActive = false;
  // radios off first: their memory is what the card needs for the final write
  meshEnd();
  if (!homeWifiConnected) WiFi.mode(WIFI_OFF);
  bleShutdown();
  wdLogFinish();
  {   // where did this run's log end up? (shown on the run report)
    String shortName = wardriveFile; if (shortName.startsWith("/")) shortName = shortName.substring(1);
    if (unitRole == UNIT_NODE) {
      wdLogSummary = String("Node: sent ") + String((unsigned long)(meshNodeSentWifi + meshNodeSentBle)) + " rows to the Core";
      wdLogSummaryCol = (meshNodeSentWifi + meshNodeSentBle) ? C_OK : C_WARN;
    } else if (rowsLogged == 0) {
      tft.waitDMA(); tft.endWrite();
      if (wardriveFile.length() && logFs().exists(wardriveFile)) logFs().remove(wardriveFile);   // header only: nothing to upload
      wdLogSummary = gpsValid ? "No log: nothing was found" : "No log: the GPS had no fix";
      wdLogSummaryCol = C_WARN;
    } else if (wdLogFailed || wdLogLen) {
      wdLogSummary = "Log NOT saved - check the card"; wdLogSummaryCol = C_BAD;
    } else {
      wdLogSummary = String(rowsLogged) + " rows saved to " + (logUseLittleFS ? "board flash" : "microSD");
      wdLogSummaryCol = logUseLittleFS ? C_WARN : C_OK;
    }
    Serial.printf("Run log %s: %s\n", shortName.c_str(), wdLogSummary.c_str());
    // journal on the card (radios are off now): what happened, for Settings > Storage and for support
    char jl[200];
    snprintf(jl, sizeof(jl), "%s,%s,mode=%s,rows=%lu,bytes=%lu,writes=%lu,fails=%lu,unsaved=%u,%s,%s\n",
             shortName.c_str(), logUseLittleFS ? "flash" : "SD", logStoreMode == 1 ? "card" : (logStoreMode == 2 ? "flash" : "auto"),
             (unsigned long)rowsLogged, (unsigned long)wdLogBytes, (unsigned long)wdLogWrites, (unsigned long)wdLogWriteFails,
             (unsigned)wdLogLen, wdLogSummary.c_str(), wdLogLastErr.length() ? wdLogLastErr.c_str() : "no errors");
    wdLastRunLine = String(jl); wdLastRunLine.trim();
    tft.waitDMA(); tft.endWrite();
    if (unitRole != UNIT_NODE) {
      File jf = logFs().open("/SKIrf_runlog.txt", FILE_APPEND);
      if (jf) { jf.print(jl); jf.close(); }
    }
  }

  uint32_t total = sessionUnique();
  wdLastSessionTotal = total;
  wdLastSessionMs = millis() - wdStartMs;
  loadRecords();
  recSessions++;
  recLifetime += total;
  wdNewRecord = (total > recBestSession && total > 0);
  if (wdNewRecord) recBestSession = total;
  saveRecords();
  beep(1, 90);
  Serial.printf("Wardrive stopped: %lu unique, %lu rows\n", (unsigned long)total, (unsigned long)rowsLogged);
}

// Called ~1 Hz: accumulate distance travelled while recording
void wdTrackDistance() {
  if (!wardriveActive || !gpsValid) return;
  if (!wdHaveLast) { wdLastLat = gpsLat; wdLastLng = gpsLng; wdHaveLast = true; return; }
  double d = TinyGPSPlus::distanceBetween(wdLastLat, wdLastLng, gpsLat, gpsLng);
  if (d > 4.0 && d < 500.0) {           // ignore jitter and teleports
    wdDistM += d;
    wdLastLat = gpsLat; wdLastLng = gpsLng;
  } else if (d >= 500.0) {
    wdLastLat = gpsLat; wdLastLng = gpsLng;
  }
}

static void wdFinishSweep() {
  wfPushRow();
  wdLogFlush();
  lastWardriveScan = millis();
  wdLastSweepMs = lastWardriveScan - wdSweepStartMs;
  proLastSweepMs = lastWardriveScan;
  proSweepCount++;
  scanPhase = 0;
  Serial.printf("Sweep %d: 2.4=%d 5=%d BLE=%d  new %d/%d/%d  %lums\n", proSweepCount,
                wardriveWifi24Count, wardriveWifi5Count, wardriveBleCount,
                sweepNew24, sweepNew5, sweepNewBle, wdLastSweepMs);
  if (sweepNew24 + sweepNew5 + sweepNewBle > 0 && currentScreen == WARDRIVING_SCREEN) {
    M5.Speaker.tone(3200, 8);   // tiny tick when the sweep found new stuff
  }
  if (currentScreen == WARDRIVING_SCREEN) updateWardrivingScreen();
}

void pumpWardriveScan() {
  if (!wardriveActive) { scanPhase = 0; return; }
  unsigned long now = millis();
  bool doWifi = wdDoWifi && (!proMode || proWifiOn);
  bool doBle  = wdDoBle  && (!proMode || proBleOn);
  if (unitRole == UNIT_CORE) return;                       // a Core never scans: it listens for its nodes (coreDrain)
  if (unitRole != UNIT_SOLO && meshFailed) return;
  if (unitRole == UNIT_NODE) {                             // the Core decides what this node scans
    uint8_t nr = meshNodeRole();
    if (nr == NR_BLE) doWifi = false;
    if (nr == NR_WIFI) doBle = false;
  }

  if (scanPhase == 0) {
    unsigned long period = wdSweepMs;
    if (proMode && proIntervalMs > 0) period = (unsigned long)proIntervalMs;
    if (wdSweepStartMs && now - wdSweepStartMs < period) return;
    if (unitRole == UNIT_NODE ? !meshNodeLinked() : !proGpsAccOk()) {
      // No logging without a usable fix — wait (radios idle) and say so
      if (!wdWaitingGps) {
        wdWaitingGps = true;
        if (currentScreen == WARDRIVING_SCREEN) updateWardrivingScreen();
      }
      return;
    }
    if (wdWaitingGps) wdWaitingGps = false;
    if (!doWifi && !doBle) return;
    wdSweepStartMs = now;
    wdPhaseStartMs = now;
    sweepNew24 = sweepNew5 = sweepNewBle = 0;
    if (doWifi && wdStartWifiScan()) scanPhase = 1;
    else if (doBle && wdStartBleScan()) scanPhase = 3;
    else { wdSweepStartMs = now; return; }
    if (currentScreen == WARDRIVING_SCREEN) updateWardrivingScreen();
    return;
  }

  if (scanPhase == 1) {
    bool c5Wait = wdC5Scanning && !c5.done();
    if (!wdWifiScanDone || c5Wait) {
      if (now - wdPhaseStartMs < 20000) return;
      if (!wdWifiScanDone) { esp_wifi_scan_stop(); Serial.println("Wi-Fi (C6) scan timeout"); }
      if (c5Wait) Serial.println("Wi-Fi (C5) sweep timeout");
    }
    wdHarvestWifi();
    wdLogFlush();
    if (doBle && wdStartBleScan()) {
      scanPhase = 3;
      wdPhaseStartMs = millis();
      if (currentScreen == WARDRIVING_SCREEN) updateWardrivingScreen();
      return;
    }
    wardriveBleCount = 0;
    wdFinishSweep();
    return;
  }

  if (scanPhase == 3 && huntC6.present()) {
    // the C6 engine has been listening the whole sweep; give Bluetooth its usual window, then collect
    uint32_t win = proMode ? 1500UL : (uint32_t)wdBleSec * 1000UL;
    if (now - wdPhaseStartMs < win) return;
    wdHarvestBle();
    wdFinishSweep();
    return;
  }
  if (scanPhase == 3) {
    uint32_t limit = (uint32_t)(proMode ? 2 : wdBleSec) * 1000UL + 2500UL;
    if (!wdBleScanDone) {
      if (now - wdPhaseStartMs < limit) return;
      if (pBLEScan) pBLEScan->stop();
    }
    wdHarvestBle();
    wdFinishSweep();
  }
}

void performScan() {
  wdSweepStartMs = 0;
  scanPhase = 0;
}


// ================= ANIMATION LANES =================
// Each lane is rendered into an offscreen canvas and pushed in one SPI burst:
// no flicker, no erase trails, and nothing ever paints over the UI.

SkiCanvas laneCanvas(&tft);
Lane lanes[2];
unsigned long laneLastFrame = 0;

// Vehicle body colours (intended on-glass RGB)
static const uint32_t CAR_BODIES[] = {
  0xDC1E28, 0x2C6EE6, 0xC0C6CE, 0xEEF0F4, 0x2A2C32, 0xF8C814,
  0x1EAA5A, 0xFF7814, 0x00AAB4, 0x8C46DC
};

void laneSetupActor(Lane &L);

void lanesStop() {
  for (int i = 0; i < 2; i++) lanes[i].on = false;
}

bool laneCanvasFor(int w, int h) {
  if (laneCanvas.width() == w && laneCanvas.height() == h && laneCanvas.getBuffer()) return true;
  laneCanvas.deleteSprite();
  laneCanvas.setColorDepth(16);
  laneCanvas.setPsram(false);
  if (laneCanvas.createSprite(w, h)) return true;
  laneCanvas.setPsram(true);          // internal RAM tight (Wi-Fi + BLE up): use PSRAM
  return laneCanvas.createSprite(w, h) != nullptr;
}

void laneConfigure(int idx, int x, int y, int w, int h, uint8_t scene, uint8_t role, bool treadmill, bool goRight) {
  if (idx < 0 || idx > 1) return;
  Lane &L = lanes[idx];
  L.on = (w > 20 && h > 12 && scene != SC_NONE);
  L.x = x; L.y = y; L.w = w; L.h = h;
  L.scene = scene; L.role = role; L.treadmill = treadmill; L.goRight = goRight;
  L.scroll = 0; L.tick = 0;
  L.a.active = false;
  L.a.nextSpawn = millis() + (idx ? 900 : 200);
  if (treadmill) laneSetupActor(L);
}

// Pick what drives through this lane
const SkiSprite* laneVehicleFor(uint8_t role, int &kind) {
  if (role == ROLE_WD) {
    if (wdTransport == WD_XPORT_MOTO) { kind = 4; return &SPR_MOTO; }
    if (wdTransport == WD_XPORT_WALK) { kind = 5; return &SPR_CYCLIST; }
    static const SkiSprite* cars4[] = { &SPR_SEDAN, &SPR_SPORTS, &SPR_PICKUP, &SPR_VAN };
    kind = (int)random(0, 4);
    return cars4[kind];
  }
  static const SkiSprite* all6[] = { &SPR_SEDAN, &SPR_SPORTS, &SPR_PICKUP, &SPR_VAN, &SPR_MOTO, &SPR_CYCLIST };
  int r = (int)random(0, 10);
  kind = (r < 7) ? (r % 4) : (r == 7 ? 4 : (r == 8 ? 5 : (int)random(0, 4)));
  return all6[kind];
}

void laneSetupActor(Lane &L) {
  LaneActor &a = L.a;
  a.active = (L.scene == SC_ROAD);
  a.frame = 0;
  a.dist = 0;
  a.right = L.goRight;
  if (!a.active) return;
  a.spr = laneVehicleFor(L.role, a.kind);
  if (a.spr->h > L.h - 2) { a.spr = &SPR_SEDAN; a.kind = 0; }   // never clip the roof off
  if (wdgwTheme) a.body = random(0, 2) ? wdgwChrome : wdgwText;
  else a.body = C565x(CAR_BODIES[random(0, sizeof(CAR_BODIES) / sizeof(CAR_BODIES[0]))]);
  if (a.kind == 4) a.speed = 4.4f;
  else if (a.kind == 5) a.speed = 2.0f;
  else a.speed = 3.0f + random(0, 12) / 10.0f;
  if (L.treadmill) a.x = (L.w - a.spr->w) / 2.0f;
  else a.x = a.right ? -a.spr->w - 2.0f : (float)L.w + 2.0f;
}

// ---------- Sprite blit (4-bit palette, optional body recolour) ----------
void blitSkiSprite(SkiGfx &g, const SkiSprite &s, int frame, int dx, int dy, bool faceRight, uint16_t body) {
  uint16_t pal[16];
  for (int i = 0; i < 16; i++) pal[i] = C565x(s.pal[i]);
  if ((s.flags & SPR_RECOLOR) && body) {
    pal[1] = blend565(body, TFT_WHITE, 120);
    pal[2] = body;
    pal[3] = blend565(body, TFT_BLACK, 90);
    pal[4] = blend565(body, TFT_BLACK, 170);
  }
  int bpr = (s.w + 1) / 2;
  const uint8_t* base = s.data + (size_t)(frame % s.frames) * s.h * bpr;
  for (int y = 0; y < s.h; y++) {
    const uint8_t* row = base + y * bpr;
    int runStart = -1;
    uint8_t runIdx = 0;
    for (int x = 0; x <= s.w; x++) {
      uint8_t idx = 0;
      if (x < s.w) {
        uint8_t b = row[x >> 1];
        idx = (x & 1) ? (b & 0x0F) : (b >> 4);
      }
      if (idx != runIdx || x == s.w) {
        if (runIdx && runStart >= 0) {
          int len = x - runStart;
          int px = faceRight ? (dx + runStart) : (dx + s.w - x);
          g.fillRect(px, dy + y, len, 1, pal[runIdx]);   // exact 3x on the Tab5
        }
        runIdx = idx;
        runStart = x;
      }
    }
  }
}


// ---------- Scene backgrounds ----------
void laneDrawRoad(SkiGfx &g, Lane &L, int groundY) {
  g.fillScreen(TFT_BLACK);
  uint16_t edge = blend565(TFT_BLACK, getAccent(), 60);
  g.drawFastHLine(0, groundY + 1, L.w, blend565(TFT_BLACK, UI_LINE, 200));
  // lane dashes: move only when the vehicle is on the treadmill
  int s = ((int)L.scroll) % 22;
  int off = L.a.right ? (22 - s) % 22 : s;   // scenery streams opposite to travel
  for (int x = -22 + off; x < L.w; x += 22) g.drawFastHLine(x, groundY + 3, 11, edge);
}






// ---------- One frame ----------
void laneRender(Lane &L) {
  if (!laneCanvasFor(L.w, L.h)) return;
  SkiCanvas &g = laneCanvas;
  LaneActor &a = L.a;
  int groundY = L.h - 4;
  laneDrawRoad(g, L, groundY);
  if (a.active && a.spr) {
    const SkiSprite &s = *a.spr;
    // sprites face right; mirror for left-bound traffic so the nose always leads
    blitSkiSprite(g, s, a.frame, (int)a.x, groundY - s.h + 2, a.right, a.body);
  }
  g.pushSprite(L.x, L.y);
}

void laneStep(Lane &L) {
  LaneActor &a = L.a;
  L.tick++;
  bool moving = L.treadmill ? (wardriveActive || currentScreen != WARDRIVING_SCREEN) : true;
  if (L.treadmill) {
    if (!a.active) laneSetupActor(L);
    if (moving) {
      float spd = a.speed;
      if (gpsValid && gpsSpeed > 3.0) spd *= constrain((float)(gpsSpeed / 30.0), 0.7f, 2.2f);
      L.scroll += spd;
      if (L.scroll > 1000000.0f) L.scroll = 0;
      a.dist += spd;
    }
  } else if (!a.active) {
    if ((long)(millis() - a.nextSpawn) >= 0) laneSetupActor(L);
  } else {
    a.x += a.right ? a.speed : -a.speed;
    a.dist += a.speed;
    int aw = a.spr ? a.spr->w : 70;
    if ((a.right && a.x > L.w + 2) || (!a.right && a.x < -aw - 2)) {
      a.active = false;
      a.nextSpawn = millis() + random(500, 2400);
      if (L.role != ROLE_HOME_A && L.role != ROLE_HOME_B && L.role != ROLE_SPLASH_A && L.role != ROLE_SPLASH_B) L.goRight = !L.goRight;
    }
  }
  // wheels turn with distance travelled (clockwise when heading right)
  if (a.active && a.spr) a.frame = moving ? ((int)(a.dist / 4.0f)) % a.spr->frames : 0;
}

// Called from loop(): advances and draws every active lane
void scopeTick();
extern bool scopeOn;
void updateCarAnimation() {
  if (currentScreen != HOME_SCREEN) scopeOn = false;
  scopeTick();
  if (proMode) return;
  if (!lanes[0].on && !lanes[1].on) return;
  unsigned long now = millis();
  unsigned long frameMs = (currentScreen == WARDRIVING_SCREEN) ? 50 : 40;
  if (!gpsValid) frameMs = 100;   // 10 fps while the GPS hunts for its first fix: less display-bus noise near the antenna
  if (now - laneLastFrame < frameMs) return;
  laneLastFrame = now;
  for (int i = 0; i < 2; i++) {
    if (!lanes[i].on) continue;
    laneStep(lanes[i]);
    laneRender(lanes[i]);
  }
}

// Scene for a lane given the theme and its role on screen
uint8_t laneSceneFor(uint8_t role) {
  if (proMode) return SC_NONE;
  return SC_ROAD;
}

const char* settingsLabels[] = {
  "BRIGHTNESS",
  "UI COLOR",
  "ORIENTATION",
  "WEB PORTAL",
  "FILES",
  "WIFI",
  "DISCLAIMER",
  "GPS PINS",
  "TOUCH CAL",
  "WDGW STATS",
  "PRO MODE",
  "STORAGE"
};
const int settingsCount = 13;

// Grid geometry for settings icons (portrait & landscape)
void settingsIconGeom(int &cols, int &rows, int &cellW, int &cellH,
                      int &gridLeft, int &gridTop, int &iconR, int &maxScroll) {
  int w = tft.width();
  int h = tft.height();
  bool landscape = (w > h);
  int listTop = 54;
  int listBottom = (h - 50); // keep clear of HOME
  int viewH = listBottom - listTop;

  if (landscape) {
    cols = 4;
    rows = 3;
  } else {
    // 3 x 4 = 12 slots — all 11 items stay above HOME
    cols = 3;
    rows = 4;
  }
  cellW = (w - 8) / cols;
  cellH = viewH / rows;
  int needH = ((settingsCount + cols - 1) / cols) * cellH;
  maxScroll = needH - viewH;
  if (maxScroll < 0) maxScroll = 0;

  gridLeft = 4;
  gridTop = listTop;
  // Landscape: smaller icons so label text is not crushed
  if (landscape) {
    iconR = min(cellW / 3, cellH / 3);
    if (iconR < 11) iconR = 11;
    if (iconR > 18) iconR = 18;
  } else {
    iconR = min(cellW, cellH) / 3;
    if (iconR < 12) iconR = 12;
    if (iconR > 26) iconR = 26;
  }
}

bool settingsIconHit(int tx, int ty, int &outIndex) {
  int w = tft.width();
  int h = tft.height();
  // Never treat HOME (bottom-left) as an icon
  if (ty >= h - 48 && tx <= 100) return false;

  int cols, rows, cellW, cellH, gridLeft, gridTop, iconR, maxScroll;
  settingsIconGeom(cols, rows, cellW, cellH, gridLeft, gridTop, iconR, maxScroll);
  int listTop = 54;
  int listBottom = h - 50;
  int hitTop = listTop;
  int hitBot = listBottom;
  if (ty < hitTop || ty > hitBot) return false;
  if (tx < gridLeft || tx > gridLeft + cols * cellW) return false;

  int localY = ty - gridTop + settingsScroll;
  int row = localY / cellH;
  int col = (tx - gridLeft) / cellW;
  if (col < 0 || col >= cols || row < 0) return false;
  int idx = row * cols + col;
  if (idx < 0 || idx >= settingsCount) return false;
  outIndex = idx;
  return true;
}



// ================= SCREENS: HOME / TRANSPORT / WARDRIVING / REPORT =================
#include <functional>

// Paint a region through an offscreen canvas (flicker-free). Falls back to
// drawing straight on the panel if the canvas can't be allocated.
void paintRegion(int x, int y, int w, int h, std::function<void(SkiGfx&, int, int)> fn) {
  SkiCanvas c(&tft);
  c.setColorDepth(16);
  // Tab5 canvases are 9x the CYD area: anything over 16 KB goes to PSRAM, so a big region never
  // takes the internal RAM the Wi-Fi / BLE / C6-link tasks need (an allocation failure there reboots).
  if ((long)w * h * 9 * 2 > 16 * 1024) c.setPsram(true);
  bool ok = (w > 0 && h > 0) && c.createSprite(w, h);
  if (!ok && w > 0 && h > 0) { c.setPsram(true); ok = c.createSprite(w, h); }
  if (ok) {
    c.setGridOrigin(x, y);      // HUD backdrop grid lines up with the screen's
    c.fillScreen(TFT_BLACK);
    fn(c, 0, 0);
    c.pushSprite(x, y);
    c.deleteSprite();
  } else {
    tft.fillRect(x, y, w, h, TFT_BLACK);
    fn(tft, x, y);
  }
}

void fmtNum(uint32_t v, char* out, size_t n) {
  char tmp[16];
  snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)v);
  int len = strlen(tmp), o = 0;
  for (int i = 0; i < len && o + 1 < (int)n; i++) {
    out[o++] = tmp[i];
    int rem = len - i - 1;
    if (rem > 0 && rem % 3 == 0 && o + 1 < (int)n) out[o++] = ',';
  }
  out[o] = 0;
}

void fmtDur(unsigned long ms, char* out, size_t n) {
  unsigned long s = ms / 1000;
  if (s >= 3600) snprintf(out, n, "%lu:%02lu:%02lu", s / 3600, (s / 60) % 60, s % 60);
  else snprintf(out, n, "%02lu:%02lu", s / 60, s % 60);
}

int transportIcon(int m) {
  if (m == WD_XPORT_MOTO) return ICON_MOTO;
  if (m == WD_XPORT_WALK) return ICON_BIKE;
  return ICON_CAR;
}

// ================= HOME: radar scope + one primary action =================
// Shared home geometry (draw + touch)
void homeGeo(HomeGeo &G) {
  int W = tft.width(), H = tft.height();
  G.land = W > H;
  G.nprof = 0;
  if (tft.isWide() && pageStyle() >= 2) { studioHomeGeo(G); return; }   // Cockpit / Race (StudioPages.ino)
  if (tft.isWide()) {   // Spectrum home: airspace card left, action column right
    int cw = 142, cx = W - 12 - cw;
    G.scope = { 12, 34, cx - 8 - 12, H - 34 - 8 };
    G.lane = { 0, 0, 0, 0 };
    G.primary = { cx, 34, cw, 76 };
    for (int i = 0; i < 3; i++) G.sec[i] = { cx, 116 + i * 40, cw, 34 };
    return;
  }
  if (!G.land) {
    G.scope = { W / 2 - 76, 36, 152, 152 };
    G.lane = { 0, 189, W, 38 };
    G.primary = { 12, 232, W - 24, 40 };
    int w0 = 58, w1 = 62, w2 = W - 24 - 12 - w0 - w1;   // GPS | Logs | Settings
    G.sec[0] = { 12, 280, w0, 34 };
    G.sec[1] = { 12 + w0 + 6, 280, w1, 34 };
    G.sec[2] = { 12 + w0 + w1 + 12, 280, w2, 34 };
  } else {
    G.scope = { 8, 54, 156, 156 };
    G.lane = { 0, 0, 0, 0 };
    G.primary = { 176, 44, W - 190, 44 };
    for (int i = 0; i < 3; i++) G.sec[i] = { 176, 98 + i * 44, W - 190, 38 };
  }
}
// legacy hooks
void homeBtnGeom(int &btnH, int &gap, int &top, int &blockH) {
  HomeGeo G; homeGeo(G);
  btnH = G.primary.h; gap = 8; top = G.primary.y; blockH = G.sec[2].y + G.sec[2].h - top;
}
// 0 = primary (wardrive), 1 = GPS, 2 = Logs, 3 = Settings, -1 = nothing
int homeTileHit(int tx, int ty) {
  HomeGeo G; homeGeo(G);
  auto in = [&](const Rect &r, int p) { return tx >= r.x - p && tx <= r.x + r.w + p && ty >= r.y - p && ty <= r.y + r.h + p; };
  if (in(G.primary, 5)) return 0;
  for (int i = 0; i < 3; i++) if (in(G.sec[i], 3)) return i + 1;
  for (int i = 0; i < G.nprof; i++) if (in(G.prof[i], 3)) return 4 + i;   // Cockpit: CAR / MOTO / WALK
  return -1;
}

// ---------- Radar scope ----------
Blip scopeBlips[28];
uint8_t scopeBlipHead = 0;
bool scopeOn = false;
Rect scopeRect = { 0, 0, 0, 0 };
SkiCanvas scopeCanvas(&tft);
unsigned long scopeLastFrame = 0;

void scopeAddBlip(const char* mac, int rssi, uint8_t kind) {
  uint32_t h = 2166136261u;
  for (const char* p = mac; p && *p; p++) { h ^= (uint8_t)*p; h *= 16777619u; }
  Blip &b = scopeBlips[scopeBlipHead];
  b.ang = (uint8_t)(h & 0xFF);
  // strong signals sit near the centre, weak ones out at the rim
  int r = map(constrain(rssi, -95, -35), -35, -95, 30, 250);
  b.rad = (uint8_t)constrain(r + (int)((h >> 8) % 20) - 10, 20, 255);
  b.kind = kind;
  b.t = millis() | 1;
  scopeBlipHead = (scopeBlipHead + 1) % 28;
}

uint16_t blipColor(uint8_t kind) { return kind == 3 ? C_BLE : (kind == 2 ? C_W5 : C_W24); }

// HUD radar: grid backdrop, hairline rings and crosshair, a trailing sweep wedge, square
// contacts in their band colour that flare when the arm passes and fade over ~14 s.
void scopeRenderHud(SkiCanvas &g, int S, unsigned long now) {
  uint16_t acc = getAccent();
  uint16_t bg = skiHud.bg;
  int c = S / 2, R = S / 2 - 3;
  g.setGridOrigin(scopeRect.x, scopeRect.y);
  g.fillScreen(TFT_BLACK);
  g.fillCircle(c, c, R, blend565(bg, acc, 10));
  g.drawCircle(c, c, R, blend565(bg, acc, 170));
  g.drawCircle(c, c, R * 3 / 4, UI_LINE);
  g.drawCircle(c, c, R / 2, UI_LINE);
  g.drawCircle(c, c, R / 4, UI_LINE);
  g.drawFastHLine(c - R, c, 2 * R, UI_LINE);
  g.drawFastVLine(c, c - R, 2 * R, UI_LINE);
  for (int d = 0; d < 360; d += 10) {
    float a = d * DEG_TO_RAD;
    int len = (d % 90 == 0) ? 8 : (d % 30 == 0 ? 5 : 2);
    g.drawLine(c + (int)((R - len) * cosf(a)), c + (int)((R - len) * sinf(a)),
               c + (int)(R * cosf(a)), c + (int)(R * sinf(a)), d % 90 == 0 ? acc : blend565(bg, acc, 110));
  }
  float period = wardriveActive ? 2600.0f : 5200.0f;
  float sweep = fmodf(now / period * 360.0f, 360.0f);
  auto wedge = [&](float span, uint16_t col) {          // trailing wedge, split across 0 degrees
    float a0 = sweep - span;
    if (a0 >= 0) g.fillArc(c, c, 0, R - 2, a0, sweep, col);
    else { g.fillArc(c, c, 0, R - 2, a0 + 360.0f, 360.0f, col); if (sweep > 0) g.fillArc(c, c, 0, R - 2, 0, sweep, col); }
  };
  wedge(40.0f, blend565(bg, acc, 34));
  wedge(14.0f, blend565(bg, acc, 60));
  g.drawLine(c, c, c + (int)((R - 2) * cosf(sweep * DEG_TO_RAD)), c + (int)((R - 2) * sinf(sweep * DEG_TO_RAD)), acc);
  for (int i = 0; i < 28; i++) {
    Blip &b = scopeBlips[i];
    if (!b.t) continue;
    unsigned long age = now - b.t;
    if (age > 14000) { b.t = 0; continue; }
    float ba = b.ang * (360.0f / 256.0f);
    float since = fmodf(sweep - ba + 360.0f, 360.0f);
    float glow = 1.0f - since / 360.0f;
    float life = 1.0f - age / 14000.0f;
    uint8_t lvl = (uint8_t)(50 + 205 * glow * life);
    float rr = b.rad / 255.0f * (R - 6);
    int bx = c + (int)(rr * cosf(ba * DEG_TO_RAD));
    int by = c + (int)(rr * sinf(ba * DEG_TO_RAD));
    uint16_t col = blend565(bg, blipColor(b.kind), lvl);
    if (age < 1600) g.drawRect(bx - 4, by - 4, 9, 9, blend565(bg, C_NEW, (uint8_t)(255 - age * 255 / 1600)));
    g.fillRect(bx - 1, by - 1, 3, 3, col);
  }
  // centre readout on a small chamfered plate
  g.hudPanel(c - 30, c - 19, 60, 38, UI_CARD, blend565(UI_CARD, acc, 120), 9);
  g.setTextDatum(MC_DATUM);
  if (wardriveActive) {
    char n[16];
    fmtNum(sessionUnique(), n, sizeof(n));
    g.setFont(F_L);
    if (g.textWidth(n) > 56) g.setFont(F_M);
    g.setTextColor(UI_TEXT);
    g.drawString(n, c, c - 5);
    g.setFont(F_XS);
    g.setTextColor(UI_MUTE);
    g.drawString("unique", c, c + 11);
  } else {
    g.setFont(F_S);
    g.setTextColor(gpsValid ? C_OK : UI_TEXT);
    g.drawString(gpsValid ? "Ready" : "No fix", c, c - 5);
    g.setFont(F_XS);
    g.setTextColor(UI_MUTE);
    char b[16];
    snprintf(b, sizeof(b), "%d sats", gpsSats);
    g.drawString(b, c, c + 10);
  }
  g.pushSprite(scopeRect.x, scopeRect.y);
}

// Spectrum home: "Airspace now" - per-channel bars from the latest sweep (peak of the last few
// sweeps drawn faint behind), run totals underneath. Redrawn only when the data changes.
void airspaceRender(bool force) {
  static uint32_t lastSig = 0;
  uint32_t sig = wfVersion * 2654435761u ^ (uint32_t)sessionUnique() ^ (wardriveActive ? 0x80000000u : 0) ^ (uint32_t)studioIdx << 8;
  if (!force && sig == lastSig) return;
  lastSig = sig;
  Rect R = scopeRect;
  paintRegion(R.x, R.y, R.w, R.h, [&](SkiGfx &g, int bx, int by) {
    uint16_t f = uiCardFill();
    uiCardOn(g, bx, by, R.w, R.h, UI_LINE, false, f);
    g.setFont(F_M);
    g.setTextDatum(TL_DATUM);
    g.setTextColor(UI_TEXT, f);
    g.drawString("Airspace now", bx + 12, by + 9);
    g.setFont(F_XS);
    g.setTextDatum(TR_DATUM);
    g.setTextColor(UI_MUTE, f);
    g.drawString(SKIRF_TAB5_5GHZ ? "2.4 + 5 GHz channels" : "2.4 GHz channels", bx + R.w - 12, by + 11);
    int px = bx + 12, py = by + 32, pw = R.w - 24, ph = R.h - 32 - 30;
    for (int k = 1; k <= 4; k++) g.drawFastHLine(px, py + ph - ph * k / 4, pw, UI_LINE);
    g.drawFastHLine(px, py + ph, pw, blend565(f, UI_MUTE, 120));
    auto bar = [&](int bin, int x, int bw) {
      uint8_t v = 0, pk = 0;
      for (int rr = 0; rr < min(wfCount, 4); rr++) {
        uint8_t q = wfRows[(wfHead - rr + WF_ROWS) % WF_ROWS][bin];
        if (rr == 0) v = q;
        if (q > pk) pk = q;
      }
      uint16_t c = bin < 14 ? C_W24 : C_W5;
      int hp = pk * ph / 255, hv = v * ph / 255;
      if (hp > 0) g.fillRect(x, py + ph - hp, bw, hp, blend565(f, c, 60));
      if (hv > 0) g.fillRect(x, py + ph - max(2, hv), bw, max(2, hv), c);
    };
    if (wfCount) {
      int w24 = WF_BINS > 14 ? pw * 30 / 100 : pw;
      for (int b = 0; b < 14; b++) { int slot = w24 / 14; bar(b, px + b * slot + slot / 5, max(1, slot * 3 / 5)); }
      if (WF_BINS > 14) {
        int x5 = px + pw * 35 / 100, w5 = pw - pw * 35 / 100, n5 = WF_BINS - 14, slot = w5 / n5;
        for (int b = 0; b < n5; b++) bar(14 + b, x5 + b * slot + slot / 5, max(1, slot * 3 / 5));
      }
    } else {
      g.setFont(F_S);
      g.setTextDatum(MC_DATUM);
      g.setTextColor(UI_DIM, f);
      g.drawString(wardriveActive ? "First sweep coming in" : "Start a run to see the airspace", px + pw / 2, py + ph / 2);
    }
    // legend: run totals in band colours, best run on the right
    char a[16], line[40];
    int lx = px, ly = by + R.h - 12;
    g.setFont(F_XS);
    g.setTextDatum(ML_DATUM);
    struct { const char* n; uint16_t c; long v; bool on; } lg[3] = {
      { "2.4 GHz", C_W24, sessionWifi24Total, true }, { "5 GHz", C_W5, sessionWifi5Total, WD_BANDS > 2 }, { "BLE", C_BLE, sessionBleTotal, true } };
    for (auto &e : lg) {
      if (!e.on) continue;
      g.fillRect(lx, ly - 3, 6, 6, e.c);
      fmtNum((uint32_t)e.v, a, sizeof(a));
      snprintf(line, sizeof(line), "%s %s", e.n, a);
      g.setTextColor(e.c, f);
      lx += 10 + g.drawString(line, lx + 10, ly) + 14;
    }
    if (recBestSession > 0) {
      fmtNum(recBestSession, a, sizeof(a));
      snprintf(line, sizeof(line), "best %s", a);
      g.setTextDatum(MR_DATUM);
      g.setTextColor(UI_MUTE, f);
      if (lx < px + pw - g.textWidth(line) - 6) g.drawString(line, px + pw, ly);
    }
  });
}

void scopeRender() {
  if (tft.isWide() && currentScreen == HOME_SCREEN) {
    if (pageStyle() >= 2) studioHomeTick(false); else airspaceRender(false);
    return;
  }
  int S = scopeRect.w;
  if (scopeCanvas.width() != S || !scopeCanvas.getBuffer()) {
    scopeCanvas.deleteSprite();
    scopeCanvas.setColorDepth(16);
    scopeCanvas.setPsram(false);
    if (!scopeCanvas.createSprite(S, S)) { scopeCanvas.setPsram(true); if (!scopeCanvas.createSprite(S, S)) return; }
  }
  SkiCanvas &g = scopeCanvas;
  uint16_t acc = getAccent();
  int c = S / 2, R = S / 2 - 3;
  unsigned long now = millis();
  if (skiHud.on) { scopeRenderHud(g, S, now); return; }
  g.fillScreen(TFT_BLACK);
  // phosphor disc + rings
  g.fillCircle(c, c, R, blend565(TFT_BLACK, acc, 16));
  g.drawCircle(c, c, R, blend565(TFT_BLACK, acc, 140));
  g.drawCircle(c, c, R - 1, blend565(TFT_BLACK, acc, 50));
  g.drawCircle(c, c, R * 2 / 3, blend565(TFT_BLACK, acc, 64));
  g.drawCircle(c, c, R / 3, blend565(TFT_BLACK, acc, 64));
  g.drawFastHLine(c - R + 8, c, 2 * R - 16, blend565(TFT_BLACK, acc, 30));
  g.drawFastVLine(c, c - R + 8, 2 * R - 16, blend565(TFT_BLACK, acc, 30));
  for (int d = 0; d < 360; d += 15) {
    float a = d * DEG_TO_RAD;
    int len = (d % 90 == 0) ? 7 : 3;
    g.drawLine(c + (int)((R - len) * cosf(a)), c + (int)((R - len) * sinf(a)),
               c + (int)(R * cosf(a)), c + (int)(R * sinf(a)), blend565(TFT_BLACK, acc, d % 90 == 0 ? 110 : 55));
  }
  // sweep: faster while recording
  float period = wardriveActive ? 2600.0f : 5200.0f;
  float sweep = fmodf(now / period * 360.0f, 360.0f);
  for (int k = 26; k >= 0; k--) {
    float a = (sweep - k * 1.6f) * DEG_TO_RAD;
    uint8_t lvl = (uint8_t)(k == 0 ? 255 : 150 - k * 5);
    g.drawLine(c, c, c + (int)((R - 2) * cosf(a)), c + (int)((R - 2) * sinf(a)), blend565(TFT_BLACK, acc, k == 0 ? 255 : lvl * 2 / 3));
  }
  // blips glow when the arm passes, then fade over ~14 s
  for (int i = 0; i < 28; i++) {
    Blip &b = scopeBlips[i];
    if (!b.t) continue;
    unsigned long age = now - b.t;
    if (age > 14000) { b.t = 0; continue; }
    float ba = b.ang * (360.0f / 256.0f);
    float since = fmodf(sweep - ba + 360.0f, 360.0f);     // degrees since the arm passed
    float glow = 1.0f - since / 360.0f;
    float life = 1.0f - age / 14000.0f;
    uint8_t lvl = (uint8_t)(40 + 215 * glow * life);
    float rr = b.rad / 255.0f * (R - 6);
    int bx = c + (int)(rr * cosf(ba * DEG_TO_RAD));
    int by = c + (int)(rr * sinf(ba * DEG_TO_RAD));
    uint16_t col = blendColor(blipColor(b.kind), lvl);
    if (age < 1600) g.drawCircle(bx, by, 3 + age / 250, blend565(TFT_BLACK, C_NEW, (uint8_t)(255 - age * 255 / 1600)));
    g.fillCircle(bx, by, 2, col);
  }
  // centre readout
  g.fillCircle(c, c, 30, TFT_BLACK);
  g.drawCircle(c, c, 30, blend565(TFT_BLACK, acc, 90));
  g.setTextDatum(MC_DATUM);
  if (wardriveActive) {
    char n[16];
    fmtNum(sessionUnique(), n, sizeof(n));
    g.setFont(F_L);
    if (g.textWidth(n) > 56) g.setFont(F_M);
    g.setTextColor(UI_TEXT);
    g.drawString(n, c, c - 4);
    g.setFont(F_XS);
    g.setTextColor(UI_MUTE);
    g.drawString("unique", c, c + 16);
  } else {
    g.setFont(F_S);
    g.setTextColor(UI_TEXT);
    g.drawString(gpsValid ? "Ready" : "No fix", c, c - 5);
    g.setFont(F_XS);
    g.setTextColor(UI_MUTE);
    char b[16];
    snprintf(b, sizeof(b), "%d sats", gpsSats);
    g.drawString(b, c, c + 11);
  }
  g.pushSprite(scopeRect.x, scopeRect.y);
}

void scopeTick() {
  if (!scopeOn) return;
  unsigned long now = millis();
  if (now - scopeLastFrame < 66) return;
  scopeLastFrame = now;
  scopeRender();
}

// ---------- Home chrome ----------
String homeStatusLast = "";

void drawHomeStatusBar() {
  if (currentScreen != HOME_SCREEN) return;
  bool wifiOn = (WiFi.status() == WL_CONNECTED);
  homeWifiConnected = wifiOn;
  if (wifiOn) homeWifiIP = WiFi.localIP().toString();
  char st[40];
  snprintf(st, sizeof(st), "%d sats  %s%s", gpsSats, sdReady ? "SD" : (logUseLittleFS ? "Flash" : "No SD"), wifiOn ? "  LAN" : "");
  String sig = String(st) + (gpsValid ? "L" : "-");
  char c6l[24] = "";
  if (tft.isWide()) {
    c6FwLabel(c6l, sizeof(c6l));
    sig += c6l;
#if SKIRF_TAB5_5GHZ
    sig += c5.linked() ? "5" : "-";
#endif
  }
  if (homeStatusLast == sig) return;
  homeStatusLast = sig;
  int w = tft.width();
  if (tft.isWide() && pageStyle() >= 2) { studioHomeStatus(c6l, wifiOn); return; }
  if (tft.isWide()) {   // Spectrum status strip: label + value pairs after the wordmark
    int x = 96;
    tft.fillRect(x, 2, w - x - 4, 26, TFT_BLACK);
    tft.setFont(F_XS);
    tft.setTextDatum(ML_DATUM);
    char gv[24];
    snprintf(gv, sizeof(gv), "%s %d", gpsValid ? "3D" : "no fix", gpsSats);
    struct { const char* k; const char* v; uint16_t c; } it[5] = {
      { "GPS", gv, gpsValid ? C_OK : UI_TEXT },
#if SKIRF_TAB5_5GHZ
      { "5 GHz", c5.linked() ? "C5 linked" : "no C5", c5.linked() ? UI_TEXT : UI_DIM },
#else
      { "", "", UI_TEXT },
#endif
      { "C6", c6l, UI_TEXT },
      { "LOG", sdReady ? "SD card" : (logUseLittleFS ? "flash" : "none"), sdReady ? UI_TEXT : C_WARN },
      { "LAN", wifiOn ? "on" : "", UI_TEXT } };
    for (auto &e : it) {
      if (!e.k[0] || !e.v[0]) continue;
      tft.setTextColor(UI_MUTE, TFT_BLACK);
      int kw = tft.drawString(e.k, x, 15);
      tft.setTextColor(e.c, TFT_BLACK);
      int vw = tft.drawString(e.v, x + kw + 5, 15);
      x += kw + 5 + vw + 16;
      if (x > w - 20) break;
    }
    tft.drawFastHLine(0, 29, w, UI_LINE);
    uiResetFont();
    return;
  }
  tft.fillRect(w - 130, 4, 126, 24, TFT_BLACK);
  tft.setFont(F_XS);
  tft.setTextDatum(MR_DATUM);
  tft.setTextColor(UI_MUTE, TFT_BLACK);
  tft.drawString(st, w - 12, 16);
  int tw = tft.textWidth(st);
  uint16_t col = gpsValid ? C_OK : (gpsSats > 0 ? C_NEW : UI_DIM);
  tft.fillCircle(w - 12 - tw - 8, 16, 3, col);
  uiResetFont();
}

void updateHomeStatusBar(bool force = false) {
  if (currentScreen != HOME_SCREEN) return;
  if (force) homeStatusLast = "";
  if (!force && millis() - lastHomeStatusSwap < 500) return;
  lastHomeStatusSwap = millis();
  drawHomeStatusBar();
}

void homeHint(int i, char* out, size_t n) {
  char a[16];
  if (i == 0) {
    bool land = tft.width() > tft.height();
    if (wardriveActive) { fmtNum(sessionUnique(), a, sizeof(a)); snprintf(out, n, land ? "%s" : "Recording  %s", a); }
    else snprintf(out, n, land ? "Start" : "Start wardrive");
  } else if (i == 1) {
    snprintf(out, n, "%d", gpsValid ? 1 : 0);
  } else {
    if (recBestSession > 0) { fmtNum(recBestSession, a, sizeof(a)); snprintf(out, n, "Best run %s", a); }
    else snprintf(out, n, SKIRF_TAB5_5GHZ ? "2.4 + 5 GHz + BLE" : "2.4 GHz + BLE");
  }
}

void drawHomePrimary() {
  HomeGeo G; homeGeo(G);
  char lab[40];
  homeHint(0, lab, sizeof(lab));
  Rect r = G.primary;
  uint16_t f = wardriveActive ? C_BAD : getAccent();
  uint16_t ink = inkOn(f);
  tapZone(r.x, r.y, r.w, r.h);
  tft.fillRect(r.x, r.y, r.w, r.h, TFT_BLACK);
  if (tft.isWide() && pageStyle() >= 2) { studioHomePrimary(r); return; }
  if (tft.isWide()) {   // Spectrum: a big solid action with a one-line subtitle
    tft.hudPanel(r.x, r.y, r.w, r.h, f, f);
    tft.setFont(F_L);
    if (tft.textWidth(wardriveActive ? "RECORDING" : "WARDRIVE") > r.w - 12) tft.setFont(F_M);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(ink, f);
    tft.drawString(wardriveActive ? "Recording" : "Wardrive", r.x + r.w / 2, r.y + r.h / 2 - 7);
    char sub[32], a[16];
    if (wardriveActive) { fmtNum(sessionUnique(), a, sizeof(a)); snprintf(sub, sizeof(sub), "%s unique", a); }
    else snprintf(sub, sizeof(sub), "%s profile", wdTransportLabel(-1));
    tft.setFont(F_XS);
    tft.setTextColor(blend565(f, ink, 200), f);
    tft.drawString(sub, r.x + r.w / 2, r.y + r.h / 2 + 15);
    uiResetFont();
    return;
  }
  if (skiHud.on) tft.hudPanel(r.x, r.y, r.w, r.h, f, f);
  else tft.fillRoundRect(r.x, r.y, r.w, r.h, r.h / 2, f);
  // play triangle / rec dot as the only glyph on the screen
  int gx = r.x + 22, gy = r.y + r.h / 2;
  if (wardriveActive) tft.fillCircle(gx, gy, 5, ink);
  else tft.fillTriangle(gx - 4, gy - 7, gx - 4, gy + 7, gx + 7, gy, ink);
  tft.setFont(F_M);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(ink, f);
  tft.drawString(lab, r.x + r.w / 2 + 8, gy + 1);
  uiResetFont();
}

void drawHomeTile(int i) {   // kept name: i=0 primary, others secondary
  HomeGeo G; homeGeo(G);
  if (i == 0) { drawHomePrimary(); return; }
}

void drawHomeScreen() {
  paletteRefresh();
  lanesStop();
  scopeOn = false;
  tft.fillScreen(TFT_BLACK);
  if (tft.isWide() && pageStyle() >= 2) {   // Cockpit / Race home (StudioPages.ino)
    homeStatusLast = "";
    studioHomeDraw();
    scopeOn = true;
    return;
  }
  HomeGeo G; homeGeo(G);
  int w = tft.width();
  {
    // wordmark, same voice as the boot screen
    tft.setFont(&fonts::Orbitron_Light_24);
    tft.setTextDatum(ML_DATUM);
    int sx = 12;
    tft.setTextColor(C565(255, 128, 0), TFT_BLACK);
    tft.drawString("SKI", sx, 16);
    int skiW = tft.textWidth("SKI");
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString("rf", sx + skiW, 16);
    if (proMode) {
      int x2 = sx + skiW + tft.textWidth("rf") + 8;
      tft.setFont(F_XS);
      tft.setTextColor(proCyan, TFT_BLACK);
      tft.drawString("PRO", x2, 18);
    }
    uiResetFont();
  }
  (void)w;
  drawHomePrimary();
  const char* sec[3] = { "GPS", "LOGS", "SETTINGS" };
  for (int i = 0; i < 3; i++) drawThemedButton(G.sec[i].x, G.sec[i].y, G.sec[i].w, G.sec[i].h, sec[i], getBtnFill(), TFT_WHITE);
  // caption under the scope (best run / capabilities)
  char cap[40];
  homeHint(2, cap, sizeof(cap));
  homeStatusLast = "";
  if (true) drawHomeStatusBar();
  scopeRect = G.scope;
  scopeOn = true;
  if (tft.isWide()) { airspaceRender(true); return; }
  scopeRender();
  if (G.land) {
    tft.setFont(F_XS);
    tft.setTextDatum(TC_DATUM);
    tft.setTextColor(UI_DIM, TFT_BLACK);
    tft.drawString(cap, G.scope.x + G.scope.w / 2, G.scope.y + G.scope.h + 6 > tft.height() - 12 ? tft.height() - 12 : G.scope.y + G.scope.h + 2);
    uiResetFont();
  } else {
    laneConfigure(0, G.lane.x, G.lane.y, G.lane.w, G.lane.h, laneSceneFor(ROLE_HOME_B), ROLE_HOME_B, false, false);
  }
}

// ---------- Transport picker ----------
void wdModeTileRect(int i, int &x, int &y, int &w, int &h) {
  int W = tft.width(), H = tft.height();
  if (W > H) { w = 96; h = 140; x = 10 + i * (w + 6); y = 54; }
  else { w = W - 20; h = 68; x = 10; y = 54 + i * (h + 6); }
}
// transport picker geometry (shared with the touch handler)
void wdModeBtnGeom(int &btnH, int &gap, int &top, int &blockH) {
  int x, y, w, h; wdModeTileRect(0, x, y, w, h);
  btnH = h; gap = 6; top = y; blockH = 3 * h + 12;
}

const SkiSprite* transportSprite(int m) {
  if (m == WD_XPORT_MOTO) return &SPR_MOTO;
  if (m == WD_XPORT_WALK) return &SPR_CYCLIST;
  return &SPR_SEDAN;
}

void drawWdModeScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("TRANSPORT");
  bool land = (tft.width() > tft.height());
  const char* labels[3] = { "Car", "Motorcycle", "Walk or bike" };
  const char* specA[3]  = { "2.5 s sweeps", "3.5 s sweeps", "6 s sweeps" };
  const char* specB[3]  = { "Passive BLE", "Balanced BLE", "Active BLE" };
  for (int i = 0; i < 3; i++) {
    int x, y, w, h; wdModeTileRect(i, x, y, w, h);
    bool sel = (wdTransport == i);
    uint16_t fill = sel ? uiRaisedFill() : uiCardFill();
    tft.fillRoundRect(x, y, w, h, 12, fill);
    const SkiSprite* s = transportSprite(i);
    uint16_t body = wdgwTheme ? wdgwChrome : (getAccent());
    int pw = land ? w - 12 : 92, ph = land ? 50 : h - 12;
    int px = x + 6, py = y + 6;
    paintRegion(px, py, pw, ph, [&](SkiGfx &g, int bx, int by) {
      g.fillRect(bx, by, pw, ph, fill);
      g.drawFastHLine(bx + 6, by + ph - 6, pw - 12, blend565(fill, TFT_WHITE, 30));
      blitSkiSprite(g, *s, 0, bx + (pw - s->w) / 2, by + ph - 6 - s->h + 1, true, body);
    });
    if (!land) {
      int tx = x + 108;
      tft.setTextDatum(TL_DATUM);
      tft.setFont(F_L);
      if (tft.textWidth(labels[i]) > x + w - tx - 8) tft.setFont(F_M);
      tft.setTextColor(UI_TEXT, fill);
      tft.drawString(labels[i], tx, y + 10);
      tft.setFont(F_XS);
      tft.setTextColor(UI_MUTE, fill);
      tft.drawString(specA[i], tx, y + 38);
      tft.setTextColor(UI_DIM, fill);
      String sb = specB[i];
      while (sb.length() > 1 && tft.textWidth(sb) > x + w - tx - 6) sb = sb.substring(0, sb.length() - 1);
      tft.drawString(sb, tx, y + 51);
      if (sel) tft.fillCircle(x + w - 14, y + 14, 4, getAccent());
    } else {
      tft.setTextDatum(MC_DATUM);
      tft.setFont(F_M);
      const char* sl = (i == 2) ? "Walk/bike" : (i == 1 ? "Moto" : "Car");
      tft.setTextColor(UI_TEXT, fill);
      tft.drawString(sl, x + w / 2, y + 78);
      tft.setFont(F_XS);
      tft.setTextColor(UI_MUTE, fill);
      const char* sw[3] = { "2.5 s sweeps", "3.5 s sweeps", "6 s sweeps" };
      tft.drawString(sw[i], x + w / 2, y + 100);
      if (sel) tft.fillCircle(x + w / 2, y + h - 14, 4, getAccent());
    }
    uiResetFont();
  }
  drawBackButton("HOME");
  if (true) {
    tft.setFont(F_XS);
    tft.setTextDatum(MR_DATUM);
    tft.setTextColor(UI_DIM, TFT_BLACK);
    tft.drawString("Tap a ride to start", tft.width() - 14, tft.height() - 22);
    uiResetFont();
  }
}

// ---------- Wardriving dashboard ----------
unsigned long wdStopArmMs = 0;
unsigned long wdUiLastTick = 0;
int wdBtnSig = -1;
bool wdForceWf = false;

void wdLayout(WdLayout &L) {
  int W = tft.width(), H = tft.height();
  L.land = (W > H);
  L.wide = tft.isWide();
  if (L.wide && pageStyle() >= 2) { studioWdLayout(L); return; }   // Cockpit / Race live run
  if (L.wide) {
    // Spectrum layout on the full 1280 px: status strip + buttons, count tiles, waterfall + hits
    L.btnMain = { W - 12 - 104, 5, 104, 30 };
    L.btnHome = { L.btnMain.x - 8 - 76, 5, 76, 30 };
    L.top = { 0, 0, L.btnHome.x - 6, 40 };
    L.prog = { 0, 40, W, 2 };
    L.tiles = WD_BANDS + 1;
    int gap = 8, tw = (W - 24 - gap * (L.tiles - 1)) / L.tiles;
    for (int i = 0; i < L.tiles; i++) L.tile[i] = { 12 + i * (tw + gap), 48, tw, 72 };
    int by = 128, bh = H - by - 8;
    L.wf = { 12, by, 262, bh };
    L.hits = { 12 + 262 + 8, by, W - 24 - 262 - 8, bh };
    L.status = L.hero = L.gps = L.lane = L.side = { 0, 0, 0, 0 };
    for (int i = 0; i < 3; i++) L.band[i] = { 0, 0, 0, 0 };
    return;
  }
  if (!L.land) {
    L.hero = { 0, 50, W, 74 };
    L.status = { 14, 126, W - 28, 18 };
    L.prog = { 14, 148, W - 28, 2 };
    int bw = (W - 28) / WD_BANDS;
    for (int i = 0; i < WD_BANDS; i++) L.band[i] = { 14 + i * bw, 156, bw, 46 };
    L.gps = { 14, 205, W - 28, 14 };
    L.lane = { 0, 224, W, 42 };
    L.side = { 0, 0, 0, 0 };
    L.btnMain = { 14, H - 46, 140, 40 };
    L.btnHome = { 160, H - 46, W - 166, 40 };
  } else {
    int lw = 196;
    L.hero = { 0, 48, lw + 8, 58 };
    L.status = { 14, 108, lw - 14, 16 };
    L.prog = { 14, 127, lw - 14, 2 };
    int bw = (lw - 14) / WD_BANDS;
    for (int i = 0; i < WD_BANDS; i++) L.band[i] = { 14 + i * bw, 134, bw, 44 };
    L.gps = { 14, 183, lw - 14, 14 };
    L.lane = { 210, 52, W - 214, 70 };
    L.side = { 214, 128, W - 220, 70 };
    L.btnMain = { 14, H - 38, lw - 14, 34 };
    L.btnHome = { 214, H - 38, W - 220, 34 };
  }
}

const char* wdStatusText() {
  static char st[36];
  if (!wardriveActive) return "READY";
  if (unitRole != UNIT_SOLO && meshFailed) return "CLUSTER RADIO FAILED";
  if (unitRole == UNIT_NODE) {
    if (!meshNodeLinked()) return "SEARCHING FOR CORE";
    if (scanPhase == 1) return "NODE: SCAN WI-FI";
    if (scanPhase == 3) return "NODE: SCAN BLE";
    return "NODE: LINKED";
  }
  if (wdLogFailed) return "LOG NOT SAVING";
  if (wdWifiFailed && wdDoWifi) { snprintf(st, sizeof(st), "WIFI OFF: %s", wdWifiErr.c_str()); return st; }
  if (wdBleFailed && wdDoBle) { snprintf(st, sizeof(st), "BT OFF: %s", wdBleErr.length() ? wdBleErr.c_str() : "not scanning"); return st; }
  if (unitRole == UNIT_CORE) {
    if (wdWaitingGps) return gpsValid ? "WAIT GPS SATS" : "WAITING FOR GPS";
    int n = meshNodeCount();
    if (!n) return "CORE: WAITING FOR NODES";
    snprintf(st, sizeof(st), "CORE: %d NODE%s", n, n == 1 ? "" : "S");
    return st;
  }
  if (wdWaitingGps || !proGpsAccOk()) return gpsValid ? "WAIT GPS SATS" : "WAITING FOR GPS";
  if (scanPhase == 1) {
    int mode = (proMode && proChanMode != 0) ? proChanMode : wdChanFilter;
    snprintf(st, sizeof(st), "%s", (mode == 1 || !SKIRF_TAB5_5GHZ) ? "SCAN 2.4 GHz" : (mode == 2 ? "SCAN 5 GHz" : "SCAN 2.4 + 5 GHz"));
    return st;
  }
  if (scanPhase == 3) return "SCAN BLE";
  return "RECORDING";
}

uint16_t wdStatusColor() {
  if (!wardriveActive) return UI_MUTE;
  if (unitRole != UNIT_SOLO && meshFailed) return C_BAD;
  if (unitRole == UNIT_NODE) return meshNodeLinked() ? C_OK : C_WARN;
  if (wdLogFailed) return C_BAD;
  if ((wdBleFailed && wdDoBle) || (wdWifiFailed && wdDoWifi)) return C_WARN;
  if (wdWaitingGps || !proGpsAccOk()) return C_WARN;
  return C_OK;
}

void wdDrawStatus(SkiGfx &g, int bx, int by, int w, int h) {
  uint16_t sc = wdStatusColor();
  bool blink = (millis() / 450) & 1;
  int cy = by + h / 2;
  if (wardriveActive && (blink || wdWaitingGps)) g.fillCircle(bx + 4, cy, 3, sc);
  else g.drawCircle(bx + 4, cy, 3, sc);
  // sentence-case state, e.g. "Scanning 2.4 + 5 GHz"
  const char* raw = wdStatusText();
  String s2 = raw;
  if (s2 == "READY") s2 = String(wdTransportLabel(-1)) + " profile, ready";
  else if (s2 == "RECORDING") s2 = "Recording";
  else if (s2 == "SCAN BLE") s2 = "Scanning Bluetooth";
  else if (s2.startsWith("SCAN")) { s2.replace("SCAN", "Scanning"); s2.replace("GHZ", "GHz"); }
  else if (s2 == "WAITING FOR GPS") s2 = gpsLinkState() == 2 ? "No data from the GPS - check wiring" : "Waiting for a GPS fix";
  else if (s2 == "WAIT GPS SATS") s2 = "Waiting for more satellites";
  g.setFont(F_XS);
  g.setTextDatum(ML_DATUM);
  g.setTextColor(wardriveActive ? UI_TEXT : UI_MUTE, TFT_BLACK);
  g.drawString(s2.c_str(), bx + 14, cy);
  char t[16];
  if (wardriveActive) fmtDur(millis() - wdStartMs, t, sizeof(t));
  else snprintf(t, sizeof(t), "--:--");
  g.setTextDatum(MR_DATUM);
  g.setFont(F_S);
  g.setTextColor(wardriveActive ? UI_TEXT : UI_DIM, TFT_BLACK);
  g.drawString(t, bx + w, cy);
}

void wdDrawHero(SkiGfx &g, int bx, int by, int w, int h, bool land) {
  char n[16];
  fmtNum(sessionUnique(), n, sizeof(n));
  g.setTextDatum(TL_DATUM);
  g.setFont(F_XL);
  if (g.textWidth(n) > w - 96) g.setFont(F_L);
  g.setTextColor(wardriveActive ? UI_TEXT : UI_DIM, TFT_BLACK);
  g.drawString(n, bx + 12, by + (land ? 4 : 8));
  g.setFont(F_XS);
  g.setTextColor(UI_MUTE, TFT_BLACK);
  g.drawString(land ? "unique" : (wardriveActive || sessionUnique() ? "unique networks + devices" : "nothing captured yet"), bx + 14, by + (land ? 44 : 52));
  // the fresh-catch badge
  int nw = sweepNew24 + sweepNew5 + sweepNewBle;
  char p[12];
  snprintf(p, sizeof(p), "+%d", nw);
  g.setFont(F_L);
  int pw = g.textWidth(p) + 18, ph = 28;
  int px = bx + w - 14 - pw, py = by + (land ? 6 : 10);
  if (nw > 0) {
    g.fillRoundRect(px, py, pw, ph, ph / 2, C_NEW);
    g.setTextDatum(MC_DATUM);
    g.setTextColor(inkOn(C_NEW), C_NEW);
    g.drawString(p, px + pw / 2, py + ph / 2 + 1);
  } else {
    g.fillRoundRect(px, py, pw, ph, ph / 2, uiCardFill());
    g.setTextDatum(MC_DATUM);
    g.setTextColor(UI_DIM, uiCardFill());
    g.drawString(p, px + pw / 2, py + ph / 2 + 1);
  }
  g.setFont(F_XS);
  g.setTextDatum(TR_DATUM);
  g.setTextColor(UI_DIM, TFT_BLACK);
  g.drawString("last sweep", bx + w - 14, py + ph + 4);
}

void wdDrawBand(SkiGfx &g, int bx, int by, int w, int h, int i) {
  const char* lab[3] = { "2.4 GHz", "5 GHz", w >= 66 ? "Bluetooth" : "BLE" };
  const uint16_t col[3] = { C_W24, C_W5, C_BLE };
  long tot[3] = { sessionWifi24Total, sessionWifi5Total, sessionBleTotal };
  int nw[3] = { sweepNew24, sweepNew5, sweepNewBle };
  long mx = max(1L, max(tot[0], max(tot[1], tot[2])));
  bool live = (scanPhase == 1 && i < 2) || (scanPhase == 3 && i == 2);
  g.setFont(F_XS);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(col[i], TFT_BLACK);
  g.drawString(lab[i], bx, by);
  if (live && wardriveActive) g.fillCircle(bx + g.textWidth(lab[i]) + 6, by + 5, 2, col[i]);
  char nb[14];
  fmtNum((uint32_t)tot[i], nb, sizeof(nb));
  g.setFont(w >= 66 ? F_L : F_M);
  if (g.textWidth(nb) > w - 8) g.setFont(F_M);
  g.setTextColor(UI_TEXT, TFT_BLACK);
  g.drawString(nb, bx - 1, by + 13);
  // proportion bar
  int bw = w - 10;
  g.fillRoundRect(bx, by + h - 4, bw, 3, 1, UI_CARD);
  int fw = (int)(bw * (tot[i] / (float)mx));
  if (fw > 2) g.fillRoundRect(bx, by + h - 4, fw, 3, 1, col[i]);
  if (nw[i] > 0 && w >= 66) {
    char p[10];
    snprintf(p, sizeof(p), "+%d", nw[i] > 999 ? 999 : nw[i]);
    g.setFont(F_XS);
    g.setTextDatum(TR_DATUM);
    g.setTextColor(C_NEW, TFT_BLACK);
    g.drawString(p, bx + w - 10, by + 16);
  }
}

void wdDrawProgress(SkiGfx &g, int bx, int by, int w, int h) {
  g.fillRect(bx, by, w, h, UI_CARD);
  if (!wardriveActive) return;
  float p = 0;
  uint16_t c = getAccent();
  unsigned long now = millis();
  if (wdWaitingGps) {
    int seg = w / 4, pos = (int)((now / 12) % (w + seg)) - seg;
    int x0 = max(0, pos), x1 = min(w, pos + seg);
    if (x1 > x0) g.fillRect(bx + x0, by, x1 - x0, h, C_NEW);
    return;
  }
  if (scanPhase == 1) {
    unsigned long est = wdLastSweepMs ? (unsigned long)(wdLastSweepMs * 0.75f) : 3000UL;
    p = min(1.0f, (now - wdPhaseStartMs) / (float)max(500UL, est)) * 0.75f;
  } else if (scanPhase == 3) {
    unsigned long bl = (unsigned long)(proMode ? 2 : wdBleSec) * 1000UL;
    p = 0.75f + min(1.0f, (now - wdPhaseStartMs) / (float)bl) * 0.25f;
    c = C_BLE;
  } else {
    p = 1.0f;
    c = blend565(UI_CARD, getAccent(), 110);
  }
  int fw = (int)(w * p);
  if (fw > 0) g.fillRect(bx, by, fw, h, c);
}

void wdDrawGps(SkiGfx &g, int bx, int by, int w, int h) {
  uint16_t col = gpsValid ? C_OK : (gpsSats > 0 ? C_NEW : UI_DIM);
  int cy = by + h / 2;
  g.fillCircle(bx + 3, cy, 3, col);
  char b[48];
  if (gpsValid && w < 200) snprintf(b, sizeof(b), "%d sats  locked", gpsSats);
  else if (gpsValid) snprintf(b, sizeof(b), "%d sats   %.5f, %.5f", gpsSats, gpsLat, gpsLng);
  else snprintf(b, sizeof(b), "%d sats   logging pauses until GPS locks", gpsSats);
  g.setFont(F_XS);
  g.setTextDatum(ML_DATUM);
  g.setTextColor(UI_MUTE, TFT_BLACK);
  String bs = b;
  int room = w - 16 - (gpsValid ? 50 : 0);
  while (bs.length() > 1 && g.textWidth(bs.c_str()) > room) bs = bs.substring(0, bs.length() - 1);
  g.drawString(bs.c_str(), bx + 12, cy);
  if (gpsValid) {
    snprintf(b, sizeof(b), "%.0f mph", gpsSpeed);
    g.setTextDatum(MR_DATUM);
    g.setTextColor(UI_TEXT, TFT_BLACK);
    g.drawString(b, bx + w, cy);
  }
}

void wdDrawSide(SkiGfx &g, int bx, int by, int w, int h) {
  char b[24];
  g.setFont(F_XS);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(UI_DIM, TFT_BLACK);
  g.drawString("Distance", bx, by + 2);
  g.drawString("Sweep", bx, by + 36);
  snprintf(b, sizeof(b), "%.1f mi", wdDistM / 1609.344);
  g.setFont(F_M);
  g.setTextColor(UI_TEXT, TFT_BLACK);
  g.drawString(b, bx, by + 13);
  if (wdLastSweepMs) snprintf(b, sizeof(b), "%.1fs", wdLastSweepMs / 1000.0f);
  else snprintf(b, sizeof(b), "--");
  g.drawString(b, bx, by + 47);
  (void)w; (void)h;
}

void drawLastHits(int x, int y, int w, int maxRows) {
  paintRegion(x, y, w, maxRows * 14 + 2, [&](SkiGfx &g, int bx, int by) {
    g.setFont(F_XS);
    g.setTextDatum(TL_DATUM);
    if (proHitN == 0) {
      g.setTextColor(proText, TFT_BLACK);
      g.drawString("LAST HITS  --", bx, by + 2);
      return;
    }
    int shown = (proHitN < maxRows) ? proHitN : maxRows;
    for (int i = 0; i < shown; i++) {
      int idx = (proHitHead + PRO_HITS - 1 - i) % PRO_HITS;
      ProHit &hit = proHits[idx];
      int yy = by + i * 14 + 2;
      g.setTextColor(hit.kind == 'B' ? C_BLE : proCyan, TFT_BLACK);
      g.drawString(hit.kind == 'B' ? "BLE" : "WIFI", bx, yy);
      g.setTextColor(TFT_WHITE, TFT_BLACK);
      g.drawString(hit.name, bx + 30, yy);
      char rs[8];
      snprintf(rs, sizeof(rs), "%d", hit.rssi);
      g.setTextDatum(TR_DATUM);
      g.setTextColor(proAmber, TFT_BLACK);
      g.drawString(rs, bx + w, yy);
      g.setTextDatum(TL_DATUM);
    }
  });
}

// ---- Wide ("Spectrum") live run painters ----
String wdStatusSentence() {
  String s2 = wdStatusText();
  if (s2 == "READY") s2 = String(wdTransportLabel(-1)) + " profile, ready";
  else if (s2 == "RECORDING") s2 = "Recording";
  else if (s2 == "SCAN BLE") s2 = "Scanning Bluetooth";
  else if (s2.startsWith("SCAN")) { s2.replace("SCAN", "Scanning"); s2.replace("GHZ", "GHz"); }
  else if (s2 == "WAITING FOR GPS") s2 = gpsLinkState() == 2 ? "No data from the GPS - check wiring" : "Waiting for a GPS fix";
  else if (s2 == "WAIT GPS SATS") s2 = "Waiting for more satellites";
  return s2;
}

void wdDrawTop(SkiGfx &g, int bx, int by, int w, int h) {
  CRUMB("wd top");
  uint16_t sc = wdStatusColor();
  bool blink = (millis() / 450) & 1;
  int cy = by + h / 2;
  if (wardriveActive && (blink || wdWaitingGps)) g.fillRect(bx + 12, cy - 3, 7, 7, sc);
  else g.drawRect(bx + 12, cy - 3, 7, 7, sc);
  char t[16];
  if (wardriveActive) fmtDur(millis() - wdStartMs, t, sizeof(t)); else snprintf(t, sizeof(t), "--:--");
  g.setFont(F_L);
  g.setTextDatum(ML_DATUM);
  g.setTextColor(wardriveActive ? UI_TEXT : UI_DIM, TFT_BLACK);
  int tw = g.drawString(t, bx + 26, cy + 1);
  int tx = bx + 26 + tw + 14, room = w - (tx - bx) - 6;
  String s1 = wdStatusSentence();
  char b[64];
  if (gpsValid) snprintf(b, sizeof(b), "%d sats  -  %.0f mph  -  %.1f mi  -  sweep %.1fs", gpsSats, gpsSpeed, wdDistM / 1609.344,
                         wdLastSweepMs / 1000.0f);
  else snprintf(b, sizeof(b), "%d sats  -  logging pauses until GPS locks", gpsSats);
  String s2 = b;
  g.setFont(F_XS);
  g.setTextDatum(BL_DATUM);
  while (s1.length() > 3 && g.textWidth(s1.c_str()) > room) s1 = s1.substring(0, s1.length() - 3) + "..";
  while (s2.length() > 3 && g.textWidth(s2.c_str()) > room) s2 = s2.substring(0, s2.length() - 3) + "..";
  g.setTextColor(sc == C_OK ? UI_TEXT : sc, TFT_BLACK);
  g.drawString(s1.c_str(), tx, cy - 1);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(UI_MUTE, TFT_BLACK);
  g.drawString(s2.c_str(), tx, cy + 2);
}

// One count tile: band label, the total (font steps down until it fits), last-sweep gain, share bar
void wdDrawTile(SkiGfx &g, int bx, int by, int w, int h, int i) {
  CRUMB("wd tile");
  const char* lab[4] = { "2.4 GHz", "5 GHz", "BLE", "Unique" };
  const uint16_t col[4] = { C_W24, C_W5, C_BLE, UI_TEXT };
  long tot[4] = { sessionWifi24Total, sessionWifi5Total, sessionBleTotal, (long)sessionUnique() };
  int nw[3] = { sweepNew24, sweepNew5, sweepNewBle };
  uint16_t fill = uiCardFill();
  uiCardOn(g, bx, by, w, h, UI_LINE, false, fill);
  bool live = wardriveActive && ((scanPhase == 1 && i < 2) || (scanPhase == 3 && i == 2));
  g.setFont(F_XS);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(i == 3 ? UI_MUTE : col[i], fill);
  g.drawString(lab[i], bx + 8, by + 6);
  if (live) g.fillRect(bx + 8 + g.textWidth(lab[i]) + 5, by + 9, 4, 4, col[i]);
  char nb[16];
  fmtNum((uint32_t)tot[i], nb, sizeof(nb));
  // one size for every tile: the largest that fits the longest total, so the row stays even
  const lgfx::IFont* steps[4] = { F_XL, F_L, F_M, F_S };
  int widest = 0;
  for (int j = 0; j < 4; j++) {
    if (j == 1 && WD_BANDS == 2) continue;
    char t2[16];
    fmtNum((uint32_t)tot[j], t2, sizeof(t2));
    if (strlen(t2) > strlen(nb) || j == i) { if ((int)strlen(t2) > widest) widest = strlen(t2); }
  }
  char probe[16];
  memset(probe, '8', widest); probe[widest] = 0;
  if (widest > 3) probe[widest - 4] = ',';
  int k = 0;
  g.setFont(steps[0]);
  while (k < 3 && (g.textWidth(nb) > w - 16 || g.textWidth(probe) > w - 16)) g.setFont(steps[++k]);
  g.setTextDatum(ML_DATUM);
  g.setTextColor(wardriveActive || tot[i] ? col[i] : UI_DIM, fill);
  g.drawString(nb, bx + 8, by + h / 2 + 2);
  char d[24];
  if (i < 3) snprintf(d, sizeof(d), nw[i] > 0 ? "+%d last sweep" : "--", nw[i]);
  else snprintf(d, sizeof(d), "%lu rows", (unsigned long)rowsLogged);
  g.setFont(F_XS);
  g.setTextDatum(BL_DATUM);
  g.setTextColor(i < 3 && nw[i] > 0 ? C_NEW : UI_MUTE, fill);
  g.drawString(d, bx + 8, by + h - 7);
  if (i < 3) {
    long mx = max(1L, max(tot[0], max(tot[1], tot[2])));
    int bw = w - 16, fw = (int)(bw * (tot[i] / (float)mx));
    g.fillRect(bx + 8, by + h - 5, bw, 2, blend565(fill, col[i], 50));
    if (fw > 1) g.fillRect(bx + 8, by + h - 5, fw, 2, col[i]);
  }
}

// Waterfall: newest sweep on top, one column per channel, band colours on the panel colour
void wdDrawWaterfall(SkiGfx &g, int bx, int by, int w, int h) {
  CRUMB("wd waterfall");
  uint16_t fill = uiCardFill();
  uiCardOn(g, bx, by, w, h, UI_LINE, false, fill);
  g.setFont(F_XS);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(UI_MUTE, fill);
  g.drawString(SKIRF_TAB5_5GHZ ? "Waterfall  -  channels 1 - 165" : "Waterfall  -  channels 1 - 14", bx + 8, by + 5);
  int gx = bx + 8, gy = by + 20, gw = w - 16, gh = h - 20 - 16;
  int cw = gw / WF_BINS;
  if (cw < 1) cw = 1;
  gw = cw * WF_BINS;
  int rh = 2, rows = min(WF_ROWS, gh / rh);
  g.fillRect(gx, gy, gw, rows * rh, blend565(fill, TFT_BLACK, 80));
  for (int r = 0; r < rows && r < wfCount; r++) {
    const uint8_t* row = wfRows[(wfHead - r + WF_ROWS) % WF_ROWS];
    int y = gy + r * rh;
    for (int c = 0; c < WF_BINS; c++) {
      if (!row[c]) continue;
      g.fillRect(gx + c * cw, y, cw - (cw > 3 ? 1 : 0), rh, blend565(fill, c < 14 ? C_W24 : C_W5, row[c]));
    }
  }
  if (WF_BINS > 14) g.drawFastVLine(gx + 14 * cw - 1, gy - 2, rows * rh + 4, UI_LINE);
  int ly = gy + rows * rh + 3;
  g.setTextColor(C_W24, fill);
  g.drawString("1", gx, ly);
  g.setTextDatum(TR_DATUM);
  g.drawString("14", gx + 14 * cw - 3, ly);
  if (WF_BINS > 14) {
    g.setTextColor(C_W5, fill);
    g.setTextDatum(TL_DATUM);
    g.drawString("36", gx + 14 * cw + 2, ly);
    g.setTextDatum(TR_DATUM);
    g.drawString("165", gx + gw, ly);
  }
  if (!wfCount) {
    g.setTextDatum(MC_DATUM);
    g.setTextColor(UI_DIM, blend565(fill, TFT_BLACK, 80));
    g.drawString(wardriveActive ? "First sweep coming in" : "Starts with the run", gx + gw / 2, gy + rows * rh / 2);
  }
}

// Latest catches: band bar, name, signal
void wdDrawHits(SkiGfx &g, int bx, int by, int w, int h) {
  CRUMB("wd hits");
  uint16_t fill = uiCardFill();
  uiCardOn(g, bx, by, w, h, UI_LINE, false, fill);
  g.setFont(F_XS);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(UI_MUTE, fill);
  g.drawString("Latest", bx + 8, by + 5);
  int rowH = 12, y0 = by + 20, rows = min((int)proHitN, (h - 24) / rowH);
  if (!proHitN) {
    g.setTextColor(UI_DIM, fill);
    g.drawString("Nothing yet", bx + 8, y0 + 2);
    return;
  }
  for (int i = 0; i < rows; i++) {
    const ProHit &hit = proHits[(proHitHead + PRO_HITS - 1 - i) % PRO_HITS];
    int y = y0 + i * rowH;
    uint16_t bc = hit.band == 2 ? C_W5 : (hit.band == 3 ? C_BLE : C_W24);
    g.fillRect(bx + 8, y + 1, 3, rowH - 3, bc);
    char rs[8];
    snprintf(rs, sizeof(rs), "%d", hit.rssi);
    g.setTextDatum(TR_DATUM);
    g.setTextColor(UI_MUTE, fill);
    int rw = g.textWidth(rs);
    g.drawString(rs, bx + w - 8, y);
    String nm = hit.name;
    int room = w - 8 - 16 - rw - 6;
    while (nm.length() > 3 && g.textWidth(nm.c_str()) > room) nm = nm.substring(0, nm.length() - 3) + "..";
    g.setTextDatum(TL_DATUM);
    g.setTextColor(UI_TEXT, fill);
    g.drawString(nm.c_str(), bx + 16, y);
  }
}

void wdDrawButtons(bool force) {
  CRUMB("wd buttons");
  WdLayout L; wdLayout(L);
  bool armed = wardriveActive && wdStopArmMs && (millis() - wdStopArmMs < 3000);
  int sig = (wardriveActive ? 1 : 0) + (armed ? 2 : 0);
  if (!force && sig == wdBtnSig) return;
  wdBtnSig = sig;
  tft.fillRect(L.btnMain.x, L.btnMain.y, L.btnMain.w, L.btnMain.h, TFT_BLACK);
  if (!wardriveActive) drawThemedButton(L.btnMain.x, L.btnMain.y, L.btnMain.w, L.btnMain.h, "START", C_GREEN, TFT_WHITE);
  else if (armed) drawThemedButton(L.btnMain.x, L.btnMain.y, L.btnMain.w, L.btnMain.h, "TAP TO STOP", C_AMBER, TFT_WHITE);
  else drawThemedButton(L.btnMain.x, L.btnMain.y, L.btnMain.w, L.btnMain.h, "STOP", C_RED, TFT_WHITE);
  drawThemedButton(L.btnHome.x, L.btnHome.y, L.btnHome.w, L.btnHome.h, "HOME", getBtnFill(), getTextAccent());
}

void wdPaintDynamic(bool all) {
  WdLayout L; wdLayout(L);
  if (L.wide && pageStyle() >= 2) { studioWdPaint(L, all); return; }
  if (L.wide) {
    static uint32_t wfDrawn = 0xFFFFFFFF;
    paintRegion(L.top.x, L.top.y, L.top.w, L.top.h, [&](SkiGfx &g, int bx, int by) { wdDrawTop(g, bx, by, L.top.w, L.top.h); });
    paintRegion(L.prog.x, L.prog.y, L.prog.w, L.prog.h, [&](SkiGfx &g, int bx, int by) { wdDrawProgress(g, bx, by, L.prog.w, L.prog.h); });
    if (!all) return;
    for (int i = 0; i < L.tiles; i++) {
      int di = (WD_BANDS == 2 && i == 1) ? 2 : (WD_BANDS == 2 && i == 2 ? 3 : i);   // no 5 GHz: 2.4, BLE, unique
      paintRegion(L.tile[i].x, L.tile[i].y, L.tile[i].w, L.tile[i].h, [&](SkiGfx &g, int bx, int by) { wdDrawTile(g, bx, by, L.tile[i].w, L.tile[i].h, di); });
    }
    if (all == true && (wfDrawn != wfVersion || wdForceWf)) {
      wfDrawn = wfVersion; wdForceWf = false;
      paintRegion(L.wf.x, L.wf.y, L.wf.w, L.wf.h, [&](SkiGfx &g, int bx, int by) { wdDrawWaterfall(g, bx, by, L.wf.w, L.wf.h); });
    }
    paintRegion(L.hits.x, L.hits.y, L.hits.w, L.hits.h, [&](SkiGfx &g, int bx, int by) { wdDrawHits(g, bx, by, L.hits.w, L.hits.h); });
    return;
  }
  paintRegion(L.status.x, L.status.y, L.status.w, L.status.h, [&](SkiGfx &g, int bx, int by) { wdDrawStatus(g, bx, by, L.status.w, L.status.h); });
  paintRegion(L.prog.x, L.prog.y, L.prog.w, L.prog.h, [&](SkiGfx &g, int bx, int by) { wdDrawProgress(g, bx, by, L.prog.w, L.prog.h); });
  if (!all) return;
  paintRegion(L.hero.x, L.hero.y, L.hero.w, L.hero.h, [&](SkiGfx &g, int bx, int by) { wdDrawHero(g, bx, by, L.hero.w, L.hero.h, L.land); });
  for (int i = 0; i < WD_BANDS; i++) {
    int di = (WD_BANDS == 2 && i == 1) ? 2 : i;   // no 5 GHz: 2.4 GHz, then BLE
    paintRegion(L.band[i].x, L.band[i].y, L.band[i].w, L.band[i].h, [&](SkiGfx &g, int bx, int by) { wdDrawBand(g, bx, by, L.band[i].w, L.band[i].h, di); });
  }
  paintRegion(L.gps.x, L.gps.y, L.gps.w, L.gps.h, [&](SkiGfx &g, int bx, int by) { wdDrawGps(g, bx, by, L.gps.w, L.gps.h); });
  if (L.land) paintRegion(L.side.x, L.side.y, L.side.w, L.side.h, [&](SkiGfx &g, int bx, int by) { wdDrawSide(g, bx, by, L.side.w, L.side.h); });
  if (proMode) {
    if (L.land) drawLastHits(L.lane.x + 2, L.lane.y + 4, L.lane.w - 4, 4);
    else drawLastHits(L.lane.x + 10, L.lane.y + 1, L.lane.w - 20, 3);
  }
}

void drawWardrivingScreen() {
  CRUMB("wd screen");
  lanesStop();
  tft.fillScreen(TFT_BLACK);   // (goes full width here: see pageClear)
  WdLayout L; wdLayout(L);
  if (L.wide) {
    paletteRefresh();
    wdForceWf = true;
    wdPaintDynamic(true);
    wdBtnSig = -1;
    wdDrawButtons(true);
    return;
  }
  drawTitleBar("WARDRIVING");
  wdPaintDynamic(true);
  wdBtnSig = -1;
  wdDrawButtons(true);
  if (!proMode) {
    // the selected vehicle "drives" on a treadmill while recording, parks when stopped
    bool right = true;
    laneConfigure(0, L.lane.x, L.lane.y, L.lane.w, L.lane.h, laneSceneFor(ROLE_WD), ROLE_WD, true, right);
  }
}

void updateWardrivingScreen() {
  if (currentScreen != WARDRIVING_SCREEN) return;
  wdPaintDynamic(true);
  wdDrawButtons(false);
}

// 4 Hz light refresh: clock, progress, blinking dot, stop-arm timeout
void wdUiTick() {
  if (currentScreen != WARDRIVING_SCREEN) return;
  unsigned long now = millis();
  if (now - wdUiLastTick < 250) return;
  wdUiLastTick = now;
  wdPaintDynamic(false);
  static unsigned long lastGpsPaint = 0;
  if (now - lastGpsPaint > 1000) {
    lastGpsPaint = now;
    WdLayout L; wdLayout(L);
    if (L.wide) { wdDrawButtons(false); return; }
    paintRegion(L.gps.x, L.gps.y, L.gps.w, L.gps.h, [&](SkiGfx &g, int bx, int by) { wdDrawGps(g, bx, by, L.gps.w, L.gps.h); });
    if (L.land) paintRegion(L.side.x, L.side.y, L.side.w, L.side.h, [&](SkiGfx &g, int bx, int by) { wdDrawSide(g, bx, by, L.side.w, L.side.h); });
  }
  if (wdStopArmMs && now - wdStopArmMs >= 3000) { wdStopArmMs = 0; }
  wdDrawButtons(false);
}

bool wardriveTap(int tx, int ty) {
  if (currentScreen != WARDRIVING_SCREEN) return false;
  WdLayout L; wdLayout(L);
  const int pad = 6;
  auto in = [&](const Rect &r) { return tx >= r.x - pad && tx <= r.x + r.w + pad && ty >= r.y - pad && ty <= r.y + r.h + pad; };
  lastUiTouchMs = millis();
  if (in(L.btnMain)) {
    if (!wardriveActive) {
      wdStopArmMs = 0;
      startWardriving();
      if (lanes[0].on) laneSetupActor(lanes[0]);
      wdPaintDynamic(true);
      wdDrawButtons(true);
      return true;
    }
    if (wdStopArmMs && millis() - wdStopArmMs < 3000) {
      wdStopArmMs = 0;
      stopWardriving();
      currentScreen = SUMMARY_SCREEN;
      drawSummaryScreen();
      return true;
    }
    wdStopArmMs = millis();      // first tap arms; second tap within 3 s stops
    beep(1, 25);
    wdDrawButtons(true);
    return true;
  }
  if (in(L.btnHome)) {
    currentScreen = HOME_SCREEN;   // recording keeps running in the background
    drawHomeScreen();
    beep(1, 40);
    return true;
  }
  return false;
}

// ---------- Session report ----------
void drawStatTile(int x, int y, int w, int h, const char* label, const char* value, uint16_t col, int icon) {
  (void)icon;
  uint16_t fill = uiCardFill();
  tft.fillRoundRect(x, y, w, h, 10, fill);
  tft.setFont(F_XS);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(col == UI_MUTE ? UI_MUTE : col, fill);
  tft.drawString(label, x + 9, y + (h < 40 ? 4 : 7));
  tft.setTextDatum(BL_DATUM);
  tft.setFont(F_M);
  if (tft.textWidth(value) > w - 12) tft.setFont(F_S);
  tft.setTextColor(UI_TEXT, fill);
  tft.drawString(value, x + 8, y + h - (h < 40 ? 4 : 6));
  uiResetFont();
}

Rect summaryDoneRect() {
  int W = tft.width(), H = tft.height();
  if (W > H) return { 8, H - 38, W - 16, 32 };
  return { 8, H - 48, W - 16, 42 };
}

void drawSummaryScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("SESSION REPORT");
  int W = tft.width(), H = tft.height();
  bool land = W > H;
  char n[16], a[16], b[16], c[16];
  int y = 54;
  if (wdNewRecord) {
    tft.fillRoundRect(8, y, W - 16, 24, 12, C_NEW);
    drawIcon(ICON_TROPHY, 14, 18, y + 5, inkOn(C_NEW), C_NEW);
    tft.setTextDatum(ML_DATUM);
    tft.setFont(F_M);
    tft.setTextColor(inkOn(C_NEW), C_NEW);
    tft.drawString("New personal best", 38, y + 13);
    uiResetFont();
    y += 28;
  }
  Rect dr = summaryDoneRect();
  if (land) {
    // hero on the left, 2x3 stat grid on the right
    int heroW = 122, heroH = dr.y - 6 - y;
    uint16_t fill = TFT_BLACK;
    tft.setFont(F_XS);
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(UI_MUTE, fill);
    tft.drawString("Unique this run", 12, y + 6);
    fmtNum(wdLastSessionTotal, n, sizeof(n));
    tft.setFont(F_XL);
    if (tft.textWidth(n) > heroW - 10) tft.setFont(F_L);
    tft.setTextDatum(BL_DATUM);
    tft.setTextColor(UI_TEXT, fill);
    tft.drawString(n, 16, y + heroH - 22);
    uiResetFont();
    fmtNum(recBestSession, a, sizeof(a));
    char bl[24];
    snprintf(bl, sizeof(bl), "Best %s", a);
    tft.setTextDatum(BL_DATUM);
    tft.setTextColor(UI_DIM, fill);
    tft.drawString(bl, 18, y + heroH - 7);
    int gx = 8 + heroW + 6, gw = W - 8 - gx, gap = 4;
    int tw = (gw - gap) / 2, th = (heroH - 2 * gap) / 3;
    fmtNum(sessionWifi24Total, a, sizeof(a));
    fmtNum(sessionWifi5Total, b, sizeof(b));
    fmtNum(sessionBleTotal, c, sizeof(c));
    drawStatTile(gx, y, tw, th, "2.4 GHz", a, C_W24, -1);
    if (!SKIRF_TAB5_5GHZ) fmtNum(sessionUnique(), b, sizeof(b));
    drawStatTile(gx + tw + gap, y, tw, th, SKIRF_TAB5_5GHZ ? "5 GHz" : "Unique", b, SKIRF_TAB5_5GHZ ? C_W5 : getAccent(), -1);
    drawStatTile(gx, y + th + gap, tw, th, "BLE", c, C_BLE, -1);
    fmtDur(wdLastSessionMs, a, sizeof(a));
    drawStatTile(gx + tw + gap, y + th + gap, tw, th, "Time", a, UI_MUTE, -1);
    snprintf(b, sizeof(b), "%.1f mi", wdDistM / 1609.344);
    float mins = wdLastSessionMs / 60000.0f;
    if (mins > 0.1f) snprintf(c, sizeof(c), "%.0f/min", wdLastSessionTotal / mins); else snprintf(c, sizeof(c), "--");
    drawStatTile(gx, y + 2 * (th + gap), tw, th, "Distance", b, UI_MUTE, -1);
    drawStatTile(gx + tw + gap, y + 2 * (th + gap), tw, th, "Rate", c, UI_MUTE, -1);
    if (wdLogSummary.length()) {
      tft.setFont(F_XS); tft.setTextDatum(BL_DATUM); tft.setTextColor(wdLogSummaryCol, TFT_BLACK);
      tft.drawString(wdLogSummary.c_str(), 12, y + heroH + 2); uiResetFont();
    }
    drawThemedButton(dr.x, dr.y, dr.w, dr.h, "DONE", C_GREEN, TFT_WHITE);
    return;
  }
  // big total
  int heroH = 70;
  uint16_t fill = TFT_BLACK;
  fmtNum(wdLastSessionTotal, n, sizeof(n));
  tft.setFont(F_XL);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(UI_TEXT, fill);
  tft.drawString(n, 12, y + 6);
  tft.setFont(F_XS);
  tft.setTextColor(UI_MUTE, fill);
  tft.drawString("unique this run", 14, y + 50);
  uiResetFont();
  y += heroH + 6;
  // stat tiles
  int cols = 3, gap = 4;
  int tw = (W - 16 - gap * (cols - 1)) / cols, th = 44;
  fmtNum(sessionWifi24Total, a, sizeof(a));
  fmtNum(sessionWifi5Total, b, sizeof(b));
  fmtNum(sessionBleTotal, c, sizeof(c));
  drawStatTile(8, y, tw, th, "2.4 GHz", a, C_W24, -1);
  if (!SKIRF_TAB5_5GHZ) fmtNum(sessionUnique(), b, sizeof(b));
  drawStatTile(8 + tw + gap, y, tw, th, SKIRF_TAB5_5GHZ ? "5 GHz" : "Unique", b, SKIRF_TAB5_5GHZ ? C_W5 : getAccent(), -1);
  drawStatTile(8 + 2 * (tw + gap), y, tw, th, "BLE", c, C_BLE, -1);
  y += th + gap;
  fmtDur(wdLastSessionMs, a, sizeof(a));
  snprintf(b, sizeof(b), "%.1f mi", wdDistM / 1609.344);
  float mins = wdLastSessionMs / 60000.0f;
  if (mins > 0.1f) snprintf(c, sizeof(c), "%.0f/min", wdLastSessionTotal / mins);
  else snprintf(c, sizeof(c), "--");
  drawStatTile(8, y, tw, th, "Time", a, UI_MUTE, -1);
  drawStatTile(8 + tw + gap, y, tw, th, "Distance", b, UI_MUTE, -1);
  drawStatTile(8 + 2 * (tw + gap), y, tw, th, "Rate", c, UI_MUTE, -1);
  y += th + 6;
  // records line
  fmtNum(recBestSession, a, sizeof(a));
  fmtNum(recLifetime, b, sizeof(b));
  char line[64];
  snprintf(line, sizeof(line), "Best %s    lifetime %s    %lu run%s", a, b, (unsigned long)recSessions, recSessions == 1 ? "" : "s");
  Rect d = summaryDoneRect();
  tft.setFont(F_XS);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(UI_MUTE, TFT_BLACK);
  bool hasLog = wdLogSummary.length() > 0;
  bool both = !hasLog || (y + 6 + 13 <= d.y - 10);       // room for the records line and the log line?
  int ly = min(y + 6, d.y - 10);
  if (both) { tft.drawString(line, W / 2, ly); if (hasLog) ly += 13; }
  if (hasLog) {
    tft.setTextColor(wdLogSummaryCol, TFT_BLACK);
    tft.drawString(wdLogSummary.c_str(), W / 2, ly);
  }
  if (wdBestName[0] && !land && ly + 14 < d.y - 4) {
    char bl[48];
    snprintf(bl, sizeof(bl), "Strongest: %.20s (%d dBm)", wdBestName, wdBestRssi);
    tft.setTextColor(UI_DIM, TFT_BLACK);
    tft.drawString(bl, W / 2, ly + 13);
  }
  uiResetFont();
  drawThemedButton(d.x, d.y, d.w, d.h, "DONE", C_GREEN, TFT_WHITE);
}

// ================= GPS / NAVIGATION =================
// 0 fix, 1 searching (talking, no fix), 2 no data on the wire, 3 data but unreadable (baud / noise)
int gpsLinkState() {
  if (gpsValid) return 0;
  if (millis() - gpsLastByteMs > 6000) return 2;
  if (gps.charsProcessed() > 400 && gps.passedChecksum() == 0) return 3;
  return 1;
}
int satsToBars(int sats) {
  if (sats <= 0) return 0;
  if (sats <= 2) return 1;
  if (sats <= 4) return 2;
  if (sats <= 6) return 3;
  if (sats <= 8) return 4;
  return 5;
}

uint16_t barColor(int level) {
  if (level <= 1) return C_BAD;
  if (level == 2) return C_WARN;
  if (level == 3) return C_WARN;
  if (level == 4) return C565(150, 230, 60);
  return C_OK;
}

const char* courseLabel(double c) {
  static const char* n[] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
  int i = (int)((c + 11.25) / 22.5) % 16;
  if (i < 0) i += 16;
  return n[i];
}

void gpsLayout(GpsGeom &G) {
  int W = tft.width(), H = tft.height();
  if (W > H) {
    int cw = 96;
    G.card[0] = { 8, 52, cw, 40 };      G.card[1] = { 8 + cw + 6, 52, cw, 40 };
    G.card[2] = { 8, 96, cw, 40 };      G.card[3] = { 8 + cw + 6, 96, cw, 40 };
    G.card[4] = { 8, 140, cw, 40 };     G.card[5] = { 8 + cw + 6, 140, cw, 40 };
    G.compass = { 216, 52, 96, 96 };
    G.sig = { 214, 152, 100, 46 };
  } else {
    int cw = (W - 16 - 6) / 2;
    G.card[0] = { 8, 52, cw, 44 };      G.card[1] = { 8 + cw + 6, 52, cw, 44 };
    G.card[2] = { 8, 100, cw, 44 };     G.card[3] = { 8 + cw + 6, 100, cw, 44 };
    G.card[4] = { 8, 148, cw, 40 };     G.card[5] = { 8 + cw + 6, 148, cw, 40 };
    G.compass = { W - 8 - 92, 192, 92, 86 };
    G.sig = { 8, 194, W - 16 - 100, 82 };
  }
}

void gpsCardValue(int i, char* v, size_t n, uint16_t &col) {
  col = gpsValid ? UI_TEXT : UI_DIM;
  switch (i) {
    case 0:
      if (gpsInView > 0 && !gpsValid) snprintf(v, n, "%d / %d", gpsSats, gpsInView);
      else snprintf(v, n, "%d", gpsSats);
      col = UI_TEXT; break;
    case 1:
      if (gpsValid) { snprintf(v, n, gps.hdop.isValid() && gps.hdop.hdop() < 2.0 ? "3D LOCK" : "LOCKED"); col = getAccent(); }
      else {
        int ls = gpsLinkState();
        bool antBad = gpsAnt[0] && strcmp(gpsAnt, "OK");
        snprintf(v, n, "%s", ls == 2 ? "NO DATA" : (ls == 3 ? "BAD BAUD" : (antBad ? "NO ANTENNA" : "SEARCH")));
        col = (ls >= 2 || antBad) ? C_BAD : C_NEW;
      }
      break;
    case 2: if (gpsValid) snprintf(v, n, "%.0f ft", gpsAlt * 3.28084); else snprintf(v, n, "---"); break;
    case 3: if (gpsValid) snprintf(v, n, "%.1f mph", gpsSpeed); else snprintf(v, n, "---"); break;
    case 4: if (gpsValid) snprintf(v, n, "%.6f", gpsLat); else snprintf(v, n, "---"); break;
    default: if (gpsValid) snprintf(v, n, "%.6f", gpsLng); else snprintf(v, n, "---"); break;
  }
}

void gpsDrawCard(SkiGfx &g, int bx, int by, int w, int h, int i) {
  static const char* lab[6] = { "Satellites", "Fix", "Altitude", "Speed", "Latitude", "Longitude" };
  const char* lab0 = (i == 0 && gpsInView > 0 && !gpsValid) ? "Used / in view" : lab[i];
  char v[24]; uint16_t col;
  gpsCardValue(i, v, sizeof(v), col);
  if (i == 1) {
    int ls = gpsLinkState();
    if (gpsValid) snprintf(v, sizeof(v), "%s", gps.hdop.isValid() && gps.hdop.hdop() < 2.0 ? "3D lock" : "Locked");
    else snprintf(v, sizeof(v), "%s", ls == 2 ? "No data" : (ls == 3 ? "Bad data" : ((gpsAnt[0] && strcmp(gpsAnt, "OK")) ? "No antenna" : "Searching")));
  }
  uint16_t fill = uiCardFill();
  g.fillRoundRect(bx, by, w, h, 10, fill);
  g.setFont(F_XS);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(UI_MUTE, fill);
  g.drawString(lab0, bx + 10, by + 7);
  g.setTextDatum(BL_DATUM);
  g.setFont(i >= 4 ? F_M : F_L);
  if (g.textWidth(v) > w - 16) g.setFont(F_M);
  g.setTextColor(col == UI_TEXT || col == UI_DIM ? col : col, fill);
  g.drawString(v, bx + 9, by + h - 5);
  if (i == 0) {
    int bars = satsToBars(gpsValid ? gpsSats : max(gpsSats, gpsInView / 2));
    for (int k = 0; k < 5; k++) {
      int bh = 4 + k * 3, xx = bx + w - 34 + k * 5, yy = by + h - 8 - bh;
      g.fillRect(xx, yy, 3, bh, k < bars ? getAccent() : blend565(fill, TFT_WHITE, 30));
    }
  }
}

double gpsSmoothCourse = 0;

void gpsDrawCompass(SkiGfx &g, int bx, int by, int w, int h) {
  int r = min(w, h) / 2 - 10;
  int cx = bx + w / 2, cy = by + h / 2;
  uint16_t acc = getAccent();
  g.fillCircle(cx, cy, r + 2, uiCardFill());
  g.drawCircle(cx, cy, r + 2, blend565(TFT_BLACK, acc, 120));
  for (int d = 0; d < 360; d += 30) {
    float a = d * DEG_TO_RAD;
    int len = (d % 90 == 0) ? 6 : 3;
    g.drawLine(cx + (int)((r - len) * sinf(a)), cy - (int)((r - len) * cosf(a)),
               cx + (int)(r * sinf(a)), cy - (int)(r * cosf(a)), d % 90 == 0 ? UI_MUTE : UI_DIM);
  }
  g.setFont(F_XS);
  g.setTextDatum(MC_DATUM);
  g.setTextColor(getAccent());
  g.drawString("N", cx, cy - r - 7 < by + 4 ? by + 4 : cy - r - 7);
  g.setTextColor(UI_MUTE);
  g.drawString("S", cx, min(by + h - 4, cy + r + 7));
  g.drawString("E", min(bx + w - 3, cx + r + 7), cy);
  g.drawString("W", max(bx + 3, cx - r - 7), cy);
  bool moving = gpsValid && gpsSpeed >= 0.6;
  if (moving) {
    double diff = gpsCourse - gpsSmoothCourse;
    if (diff > 180) diff -= 360;
    if (diff < -180) diff += 360;
    gpsSmoothCourse += diff * 0.5;
    while (gpsSmoothCourse < 0) gpsSmoothCourse += 360;
    while (gpsSmoothCourse >= 360) gpsSmoothCourse -= 360;
  }
  float rad = gpsSmoothCourse * DEG_TO_RAD;
  if (!moving) {
    g.fillCircle(cx, cy, 4, UI_DIM);
    g.drawCircle(cx, cy, 8, UI_LINE);
    return;
  }
  int L = r - 7;
  int tipX = cx + (int)(L * sinf(rad)), tipY = cy - (int)(L * cosf(rad));
  int tailX = cx - (int)((L - 6) * sinf(rad)), tailY = cy + (int)((L - 6) * cosf(rad));
  float p = rad + 1.5708f;
  int wx = (int)(7 * sinf(p)), wy = (int)(-7 * cosf(p));
  int mx = cx - (int)(4 * sinf(rad)), my = cy + (int)(4 * cosf(rad));
  g.fillTriangle(tipX, tipY, tailX + wx, tailY + wy, mx, my, acc);
  g.fillTriangle(tipX, tipY, tailX - wx, tailY - wy, mx, my, blend565(acc, TFT_BLACK, 90));
  g.fillCircle(cx, cy, 2, TFT_WHITE);
}

void gpsDrawSig(SkiGfx &g, int bx, int by, int w, int h) {
  bool land = tft.width() > tft.height();
  char b[24];
  bool moving = gpsValid && gpsSpeed >= 0.6;
  g.setFont(F_XS);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(UI_MUTE, TFT_BLACK);
  g.drawString("Heading", bx + 4, by + 4);
  if (moving) snprintf(b, sizeof(b), "%.0f %s", gpsCourse, courseLabel(gpsCourse));
  else snprintf(b, sizeof(b), gpsValid ? "Parked" : "--");
  g.setFont(land ? F_M : F_L);
  if (g.textWidth(b) > w - 8) g.setFont(F_M);
  g.setTextColor(moving ? UI_TEXT : UI_DIM, TFT_BLACK);
  g.drawString(b, bx + 3, by + 18);
  if (!land) {
    g.setFont(F_XS);
    g.setTextColor(UI_DIM, TFT_BLACK);
    int ls = gpsLinkState();
    if (ls == 2) { g.setTextColor(C_BAD, TFT_BLACK); snprintf(b, sizeof(b), "No data on RX %d", gpsPinsSwapped ? gpsTxPin : gpsRxPin); }
    else if (ls == 3) { g.setTextColor(C_BAD, TFT_BLACK); snprintf(b, sizeof(b), "Unreadable: baud?"); }
    else if (ls == 1 && WiFi.getMode() != WIFI_OFF) { g.setTextColor(C_WARN, TFT_BLACK); snprintf(b, sizeof(b), "Wi-Fi on: slows the fix"); }
    else if (ls == 1) {
      if (gpsInView) snprintf(b, sizeof(b), "%d in view, no fix", gpsInView);
      else if (gpsSats) snprintf(b, sizeof(b), "%d used, no fix yet", gpsSats);   // module sends no GSV list
      else snprintf(b, sizeof(b), "Data OK, no sats yet");
    }
    else if (gpsDiagFixPct >= 0) {
      if (gpsDiagFixPct < 90) g.setTextColor(C_NEW, TFT_BLACK);
      snprintf(b, sizeof(b), "Fix %d%%  HDOP %.1f", gpsDiagFixPct, gps.hdop.isValid() ? gps.hdop.hdop() : 0.0);
    }
    else if (gps.hdop.isValid()) snprintf(b, sizeof(b), "HDOP %.1f", gps.hdop.hdop());
    else snprintf(b, sizeof(b), "HDOP --");
    g.drawString(b, bx + 4, by + h - 28);
    g.setTextColor(UI_DIM, TFT_BLACK);
    if (!gpsValid && gpsAnt[0] && strcmp(gpsAnt, "OK")) { g.setTextColor(C_BAD, TFT_BLACK); snprintf(b, sizeof(b), "Antenna %s", gpsAnt); }
    else if (!gpsValid && gpsAnt[0]) snprintf(b, sizeof(b), "Antenna OK");
    else if (gpsValid && gpsDiagFixPct >= 0) {   // link health: bad sentences, lost bytes, longest loop gap
      if (gpsDiagBad || gpsDiagLost || gpsDiagLag > 1000) {
        g.setTextColor(C_NEW, TFT_BLACK);
        snprintf(b, sizeof(b), "Bad %lu Lost %lu %lums", gpsDiagBad, gpsDiagLost, gpsDiagLag);
      } else {   // how long since the module last reported a new position
        unsigned long ago = gpsMovedMs ? (millis() - gpsMovedMs) / 100 : 0;
        if (ago >= 30) g.setTextColor(C_NEW, TFT_BLACK);
        snprintf(b, sizeof(b), "Moved %lu.%lu sec ago", ago / 10, ago % 10);
      }
    }
    else if (gps.time.isValid()) snprintf(b, sizeof(b), "%02d:%02d:%02d UTC", gps.time.hour(), gps.time.minute(), gps.time.second());
    else snprintf(b, sizeof(b), "--:--:-- UTC");
    g.drawString(b, bx + 4, by + h - 15);
  }
}

void drawGPSScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("GPS");
  GpsGeom G; gpsLayout(G);
  for (int i = 0; i < 6; i++) gpsDrawCard(tft, G.card[i].x, G.card[i].y, G.card[i].w, G.card[i].h, i);
  paintRegion(G.sig.x, G.sig.y, G.sig.w, G.sig.h, [&](SkiGfx &g, int bx, int by) { gpsDrawSig(g, bx, by, G.sig.w, G.sig.h); });
  paintRegion(G.compass.x, G.compass.y, G.compass.w, G.compass.h, [&](SkiGfx &g, int bx, int by) { gpsDrawCompass(g, bx, by, G.compass.w, G.compass.h); });
  drawBackButton("HOME");
}

void updateGPSScreen() {
  if (currentScreen != GPS_SCREEN) return;
  static String last[6];
  static int lastCourse = -999;
  static int lastSig = -1;
  GpsGeom G; gpsLayout(G);
  for (int i = 0; i < 6; i++) {
    char v[24]; uint16_t col;
    gpsCardValue(i, v, sizeof(v), col);
    String key = String(v) + (i == 0 ? String(satsToBars(gpsValid ? gpsSats : max(gpsSats, gpsInView / 2))) : String(""));
    if (key == last[i]) continue;
    last[i] = key;
    paintRegion(G.card[i].x, G.card[i].y, G.card[i].w, G.card[i].h, [&](SkiGfx &g, int bx, int by) { gpsDrawCard(g, bx, by, G.card[i].w, G.card[i].h, i); });
  }
  bool moving = gpsValid && gpsSpeed >= 0.6;
  int cKey = moving ? (int)(gpsCourse / 3) : -1;
  int sKey = (gpsValid ? 1 : 0) + (gps.time.isValid() ? gps.time.second() * 2 : 0) + (moving ? (int)gpsCourse * 1000 : 0)
           + gpsLinkState() * 200 + gpsInView * 7 + (int)gpsAnt[0] * 3
           + gpsDiagFixPct * 13 + (int)gpsDiagBad * 17 + (int)gpsDiagLost * 19 + (int)(gpsDiagLag / 50) * 23
           + (gpsMovedMs ? (int)((millis() - gpsMovedMs) / 400) * 29 : 0) + (WiFi.getMode() != WIFI_OFF ? 31 : 0);
  if (cKey != lastCourse || moving) {
    lastCourse = cKey;
    paintRegion(G.compass.x, G.compass.y, G.compass.w, G.compass.h, [&](SkiGfx &g, int bx, int by) { gpsDrawCompass(g, bx, by, G.compass.w, G.compass.h); });
  }
  if (sKey != lastSig) {
    lastSig = sKey;
    paintRegion(G.sig.x, G.sig.y, G.sig.w, G.sig.h, [&](SkiGfx &g, int bx, int by) { gpsDrawSig(g, bx, by, G.sig.w, G.sig.h); });
  }
}


// ---------- Settings list + UI colors ----------

void settingsGeom(int &listTop, int &listBottom, int &btnH, int &rowH, int &btnW, int &ax) {
  int w = tft.width();
  int h = tft.height();
  bool landscape = (w > h);
  listTop = 52;
  // Portrait: tighter rows so one more full button fits above HOME
  btnH = landscape ? 38 : 36;
  rowH = landscape ? 44 : 40;
  int rawBottom = h - (landscape ? 44 : 42);
  // Only whole rows — no partial/empty slot at top or bottom
  int visibleRows = (rawBottom - listTop) / rowH;
  if (visibleRows < 1) visibleRows = 1;
  if (visibleRows > settingsCount) visibleRows = settingsCount;
  listBottom = listTop + visibleRows * rowH;
  btnW = w - 58;
  ax = w - 36;
}

// ST7789 CYD is typically BGR: R and B bits are swapped on the glass.
// Each value is the RGB565 word that *looks like* the name on this panel.



// ================= DRAG-TO-SCROLL LISTS =================
// One component for every long list: drag with a finger, tap to pick (on
// release, so a drag never triggers a row), slim scrollbar on the right.


void listPaint(int top, int bot, int rowH, int count, int &scroll, RowFn row) {
  int w = tft.width(), vh = bot - top;
  int contentH = count * rowH;
  int maxS = max(0, contentH - vh);
  scroll = constrain(scroll, 0, maxS);
  tapZone(0, top, w, vh);
  paintRegion(0, top, w, vh, [&](SkiGfx &g, int bx, int by) {
    int first = scroll / rowH;
    for (int i = first; i < count; i++) {
      int y = by + i * rowH - scroll;
      if (y > by + vh) break;
      row(g, i, bx + 10, y, w - 26, rowH);
    }
    if (maxS > 0) {
      int th = max(18, vh * vh / max(1, contentH));
      int ty = by + (vh - th) * scroll / maxS;
      g.fillRoundRect(bx + w - 6, by, 3, vh, 1, UI_CARD);
      g.fillRoundRect(bx + w - 6, ty, 3, th, 1, UI_MUTE);
    }
  });
}

// Returns the tapped row index on a tap-release inside the list, else -1.
int listDragTouch(DragState &d, bool touching, int tx, int ty, int top, int bot, int rowH, int count,
                  int &scroll, std::function<void()> repaint) {
  if (touching && !d.down) {
    if (ty < top || ty > bot) return -1;          // buttons outside the list are handled elsewhere
    d.down = true; d.drag = false; d.x0 = tx; d.y0 = ty; d.s0 = scroll;
  }
  if (!d.down) return -1;
  if (touching) {
    int dy = ty - d.y0;
    if (!d.drag && abs(dy) > 10) d.drag = true;
    if (d.drag) {
      int maxS = max(0, count * rowH - (bot - top));
      int ns = constrain(d.s0 - dy, 0, maxS);
      if (ns != scroll && millis() - d.last > 35) { scroll = ns; repaint(); d.last = millis(); }
    }
    return -1;
  }
  d.down = false;
  if (d.drag) return -1;
  int idx = (d.y0 - top + scroll) / rowH;
  return (idx >= 0 && idx < count) ? idx : -1;
}

void listHint(const char* s) {
  tft.setFont(F_XS);
  tft.setTextDatum(MR_DATUM);
  tft.setTextColor(UI_DIM, TFT_BLACK);
  tft.drawString(s, tft.width() - 14, tft.height() - 22);
  uiResetFont();
}

// ---------- Theme ----------
const uint16_t colorOptions[] = {
  C565(64, 240, 150),  // Mint
  C565(64, 208, 255),  // Ice
  C565(255, 210, 70),  // Gold
  C565(255, 138, 60),  // Ember
  C565(255, 72, 96),   // Siren
  C565(236, 96, 232),  // Neon
  C565(104, 140, 255), // Cobalt
  C565(226, 230, 238), // Chrome
  C565(255, 0, 255)    // WDGW (pink + cyan)
};
const char* colorNames[] = { "Mint", "Ice", "Gold", "Ember", "Siren", "Neon", "Cobalt", "Chrome", "WDGW", "HUD", "Spectrum", "Cockpit", "Race" };
const int colorCount = 13;   // 9.. = studio themes (HUD, Spectrum, Cockpit, Race)
DragState themeDrag = {};
void themeGeom(int &top, int &bot) { top = 54; bot = tft.height() - 46; }

void themePaintList() {
  int top, bot; themeGeom(top, bot);
  listPaint(top, bot, 44, colorCount, colorScroll, [&](SkiGfx &g, int i, int x, int y, int w, int h) {
    bool selected = (i >= 9) ? (hudTheme && studioIdx == i - 9) : (i == 8) ? (!hudTheme && wdgwTheme) : (!hudTheme && !wdgwTheme && accentColor == colorOptions[i]);
    uint16_t fill = selected ? uiRaisedFill() : uiCardFill();
    int rh = h - 6;
    g.fillRoundRect(x, y + 3, w, rh, rh / 2, fill);
    int cx = x + 22, cy = y + 3 + rh / 2;
    uint16_t a = (i >= 9) ? TC(STUDIO_THEMES[i - 9]->accent) : (i == 8) ? wdgwChrome : colorOptions[i];
    g.fillCircle(cx, cy, 8, a);
    if (i == 8) g.fillArc(cx, cy, 8, 0, 270, 90, wdgwText);
    g.setFont(F_M);
    g.setTextDatum(ML_DATUM);
    g.setTextColor(UI_TEXT, fill);
    g.drawString(colorNames[i], x + 42, cy + 1);
    if (i >= 8) {
      g.setFont(F_XS);
      g.setTextDatum(MR_DATUM);
      g.setTextColor(UI_DIM, fill);
      static const char* const capt[5] = { "pink + cyan", "tactical, grid", "cyan, magenta, lime", "fighter MFD", "race dash, carbon" };
      g.drawString(capt[i - 8], x + w - (selected ? 34 : 16), cy + 1);
    }
    if (selected) drawIconOn(g, ICON_CHECK, 14, x + w - 26, cy - 7, getAccent(), fill);
  });
}

void drawUIColorScreen() {
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("UI COLOR");
  themePaintList();
  drawBackButton("BACK");
  listHint("Drag to scroll");
}

void applyHudTheme(uint8_t idx) {
  hudTheme = true;
  studioIdx = idx;
  wdgwTheme = false;
  saveCalibration();
  beep(2, 60);
  drawUIColorScreen();
}

void themeTap(int i) {
  if (i >= 9) applyHudTheme(i - 9); else if (i == 8) applyWdgwTheme(); else applyUIColor(colorOptions[i]);
}

// ---------- Logs (files) ----------
DragState filesDrag = {};
int filesScrollPx = 0;
void filesListGeom(int &top, int &bot, int &rowH) { top = 70; bot = tft.height() - 82; rowH = 36; }

void filesPaintList() {
  int top, bot, rowH; filesListGeom(top, bot, rowH);
  if (fileBrowserCount == 0) {
    paintRegion(0, top, tft.width(), bot - top, [&](SkiGfx &g, int bx, int by) {
      g.setFont(F_S);
      g.setTextDatum(MC_DATUM);
      g.setTextColor(UI_DIM, TFT_BLACK);
      g.drawString("Start a wardrive to create logs", bx + tft.width() / 2, by + (bot - top) / 2);
    });
    return;
  }
  listPaint(top, bot, rowH, fileBrowserCount, filesScrollPx, [&](SkiGfx &g, int row, int x, int y, int w, int h) {
    bool sel = fileSelected[row];
    uint16_t bg = sel ? uiRaisedFill() : uiCardFill();
    int rh = h - 4;
    g.fillRoundRect(x, y + 2, w, rh, rh / 2, bg);
    int cx = x + 18, cy = y + 2 + rh / 2;
    if (sel) {
      g.fillCircle(cx, cy, 7, getAccent());
      drawIconOn(g, ICON_CHECK, 14, cx - 7, cy - 7, inkOn(getAccent()), getAccent());
    } else {
      g.drawCircle(cx, cy, 6, UI_DIM);
    }
    String name = fileNames[row];
    int ic = ICON_FOLDER;
    if (name.startsWith("SKIrf_WD_C_")) ic = ICON_CAR;
    else if (name.startsWith("SKIrf_WD_M_")) ic = ICON_MOTO;
    else if (name.startsWith("SKIrf_WD_W_")) ic = ICON_BIKE;
    drawIconOn(g, ic, 14, x + 34, cy - 7, UI_MUTE, bg);
    String shown = name;
    if (shown.startsWith("SKIrf_WD_")) shown = shown.substring(11);
    if (shown.endsWith(".csv")) shown = shown.substring(0, shown.length() - 4);
    g.setFont(F_S);
    g.setTextDatum(ML_DATUM);
    g.setTextColor(UI_TEXT, bg);
    int maxW = w - 62;
    if (fileWhere[row] == 2) {   // only in the board's flash: tag it
      g.setFont(F_XS); g.setTextDatum(MR_DATUM); g.setTextColor(C_WARN, bg);
      g.drawString("FLASH", x + w - 12, cy + 1);
      maxW -= g.textWidth("FLASH") + 10;
      g.setFont(F_S); g.setTextDatum(ML_DATUM); g.setTextColor(UI_TEXT, bg);
    }
    while (shown.length() > 1 && g.textWidth(shown.c_str()) > maxW) shown = shown.substring(0, shown.length() - 1);
    g.drawString(shown.c_str(), x + 56, cy + 1);
  });
}

void drawFilesScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("FILES");
  int w = tft.width();
  int h = tft.height();
  int selN = filesSelectedCount();
  char sum[40];
  if (fileBrowserCount == 0) snprintf(sum, sizeof(sum), "No logs yet");
  else if (selN) snprintf(sum, sizeof(sum), "%d of %d selected", selN, fileBrowserCount);
  else snprintf(sum, sizeof(sum), "%d runs  -  tap to select", fileBrowserCount);
  tft.setFont(F_XS);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(selN ? getAccent() : UI_MUTE, TFT_BLACK);
  tft.drawString(sum, 14, 60);
  uiResetFont();
  filesPaintList();
  int gap = 6, dw = (w - 24 - 2 * gap) / 3, dy = h - 76, bh = 32;
  bool allOn = (fileBrowserCount > 0 && selN == fileBrowserCount);
  drawThemedButton(12, dy, dw, bh, allOn ? "NONE" : "ALL", getBtnFill(), TFT_WHITE);
  drawThemedButton(12 + dw + gap, dy, dw, bh, "WIGLE", selN ? C_GREEN : getBtnFill(), TFT_WHITE);
  drawThemedButton(12 + 2 * (dw + gap), dy, dw, bh, "WDGW", selN ? C_GREEN : getBtnFill(), TFT_WHITE);
  const char* delLab = (fileArmDelete == 1) ? "CONFIRM" : "DELETE";
  drawThemedButton(8 + 100, h - 38, w - 16 - 100, 32, delLab, fileArmDelete == 1 ? C_AMBER : getBtnFill(), TFT_WHITE);
  drawBackButton("BACK");
}

// ---------- Choose network (Wi-Fi scan) ----------
DragState wifiDrag = {};
int wifiScrollPx = 0;
void wifiListGeom(int &top, int &bot, int &rowH) { top = 54; bot = tft.height() - 48; rowH = 40; }

void drawRssiBarsOn(SkiGfx &g, int x, int y, int rssi, uint16_t bg) {
  int lvl = rssi >= -55 ? 4 : (rssi >= -67 ? 3 : (rssi >= -78 ? 2 : 1));
  for (int k = 0; k < 4; k++) {
    int bh = 3 + k * 3;
    g.fillRect(x + k * 4, y + 12 - bh, 3, bh, k < lvl ? getAccent() : blend565(bg, TFT_WHITE, 34));
  }
}

void wifiPaintList() {
  int top, bot, rowH; wifiListGeom(top, bot, rowH);
  if (wifiScanCount == 0) {
    paintRegion(0, top, tft.width(), bot - top, [&](SkiGfx &g, int bx, int by) {
      g.setFont(F_S);
      g.setTextDatum(MC_DATUM);
      g.setTextColor(UI_DIM, TFT_BLACK);
      if (wifiFailReason.length()) {
        g.setTextColor(C_BAD, TFT_BLACK);
        g.drawString(wifiFailReason.c_str(), bx + tft.width() / 2, by + (bot - top) / 2);
      } else g.drawString("No networks found - scan again", bx + tft.width() / 2, by + (bot - top) / 2);
    });
    return;
  }
  listPaint(top, bot, rowH, wifiScanCount, wifiScrollPx, [&](SkiGfx &g, int idx, int x, int y, int w, int h) {
    uint16_t fill = uiCardFill();
    int rh = h - 6;
    g.fillRoundRect(x, y + 3, w, rh, rh / 2, fill);
    int cy = y + 3 + rh / 2;
    drawRssiBarsOn(g, x + 14, cy - 7, wifiScanRSSI[idx], fill);
    String ss = wifiScanSSID[idx];
    bool hidden = ss.length() == 0;
    g.setFont(hidden ? F_S : F_DS);
    g.setTextDatum(ML_DATUM);
    g.setTextColor(hidden ? UI_DIM : UI_TEXT, fill);
    if (hidden) ss = "Hidden network";
    int maxW = w - 40 - 44;
    while (ss.length() > 1 && g.textWidth(ss.c_str()) > maxW) ss = ss.substring(0, ss.length() - 1);
    g.drawString(ss.c_str(), x + 38, cy + 1);
    char rb[12];
    snprintf(rb, sizeof(rb), "%d", wifiScanRSSI[idx]);
    g.setFont(F_XS);
    g.setTextDatum(MR_DATUM);
    g.setTextColor(UI_MUTE, fill);
    g.drawString(rb, x + w - 14, cy + 1);
  });
}

void drawWifiScanScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("SELECT WIFI");
  wifiPaintList();
  int w = tft.width(), h = tft.height();
  int navW = (w - 24) / 2;
  drawThemedButton(8, h - 40, navW, 34, "BACK", getBtnFill(), getTextAccent());
  drawThemedButton(16 + navW, h - 40, navW, 34, "RESCAN", getBtnFill(), getTextAccent());
}

// ---------- About & safety ----------
DragState discDrag = {};
int discScrollPx = 0;
static const char* DISC_LINES[] = {
  "Photosensitivity / epilepsy", "",
  "A very small percentage of", "people may experience seizures", "or blackouts when exposed to",
  "certain light patterns or", "flashing lights, including on", "screen displays.", "",
  "This device shows animated", "graphics, moving elements,", "status updates and colour", "changes that could trigger",
  "discomfort in sensitive users.", "",
  "If you or anyone in your family", "has an epileptic condition,", "consult a physician before use.", "",
  "Stop immediately if you feel", "dizziness, altered vision, eye", "or muscle twitches, loss of", "awareness, disorientation, any",
  "involuntary movement, or", "convulsions.", "",
  "Use in a well-lit area and take", "regular breaks. You assume all", "risk related to continued use.", "",
  "This firmware is for education", "and authorized testing only.", "Follow your local laws.",
};
static const int DISC_N = sizeof(DISC_LINES) / sizeof(DISC_LINES[0]);
void discGeom(int &top, int &bot, int &rowH) { top = 54; bot = tft.height() - 46; rowH = 16; }

void discPaintList() {
  int top, bot, rowH; discGeom(top, bot, rowH);
  listPaint(top, bot, rowH, DISC_N, discScrollPx, [&](SkiGfx &g, int i, int x, int y, int w, int h) {
    if (!DISC_LINES[i][0]) return;
    g.setFont(F_XS);
    g.setTextDatum(ML_DATUM);
    g.setTextColor(i == 0 ? C_WARN : UI_TEXT, TFT_BLACK);
    g.drawString(DISC_LINES[i], x + 4, y + h / 2);
    (void)w;
  });
}

void drawDisclaimerScreen() {
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("DISCLAIMER");
  discPaintList();
  drawBackButton("BACK");
  listHint("Drag to scroll");
}

// ---------- WDGWars stats ----------
DragState statsDrag = {};
StatLine statLines[12];
int statN = 0;

void statsBuild() {
  statN = 0;
  if (!wdgMeOk) {
    statLines[statN] = { "Couldn't load stats", "", C_BAD }; statN++;
    String s = wdgMeStatus;
    while (s.length() && statN < 12) {
      int take = min(26, (int)s.length());
      String bit = s.substring(0, take);
      int sp = bit.lastIndexOf(' ');
      if (sp > 8 && (int)s.length() > 26) { bit = s.substring(0, sp); s = s.substring(sp + 1); }
      else s = s.substring(bit.length());
      StatLine &L = statLines[statN++];
      L.lab = ""; strncpy(L.val, bit.c_str(), 27); L.val[27] = 0; L.col = UI_MUTE;
    }
    return;
  }
  StatLine &u = statLines[statN++];
  u.lab = nullptr; strncpy(u.val, wdgMeUser.c_str(), 27); u.val[27] = 0; u.col = getAccent();
  if (wdgMeGang.length()) {
    StatLine &gg = statLines[statN++];
    gg.lab = nullptr; strncpy(gg.val, wdgMeGang.c_str(), 27); gg.val[27] = 0; gg.col = UI_MUTE;
  }
  struct { const char* lab; long v; uint16_t c; } st[] = {
    {"Wi-Fi", wdgMeWifi, UI_TEXT}, {"Bluetooth", wdgMeBle, UI_TEXT}, {"Aircraft", wdgMeAircraft, UI_TEXT},
    {"Mesh", wdgMeMesh, UI_TEXT}, {"Total", wdgMeTotal, getAccent()}, {"Today", wdgMeToday, C_NEW}, {"Last 7 days", wdgMe7d, C_NEW},
  };
  for (auto &e : st) {
    StatLine &L = statLines[statN++];
    L.lab = e.lab;
    fmtNum((uint32_t)max(0L, e.v), L.val, sizeof(L.val));
    L.col = e.c;
  }
}

void statsGeom(int &top, int &bot, int &rowH) { top = 54; bot = tft.height() - 46; rowH = 38; }

void statsPaintList() {
  int top, bot, rowH; statsGeom(top, bot, rowH);
  listPaint(top, bot, rowH, statN, gameStatsScroll, [&](SkiGfx &g, int i, int x, int y, int w, int h) {
    StatLine &L = statLines[i];
    uint16_t bg = uiCardFill();
    int rh = h - 6;
    int cy = y + 3 + rh / 2;
    if (!wdgMeOk) {
      g.setFont(i == 0 ? F_M : F_XS);
      g.setTextDatum(ML_DATUM);
      g.setTextColor(i == 0 ? C_BAD : UI_MUTE, TFT_BLACK);
      g.drawString(i == 0 ? L.lab : L.val, x + 4, cy);
      return;
    }
    g.fillRoundRect(x, y + 3, w, rh, rh / 2, bg);
    if (!L.lab) {
      g.setFont(F_M);
      g.setTextDatum(MC_DATUM);
      g.setTextColor(L.col, bg);
      g.drawString(L.val, x + w / 2, cy + 1);
    } else {
      g.setFont(F_S);
      g.setTextDatum(ML_DATUM);
      g.setTextColor(UI_MUTE, bg);
      g.drawString(L.lab, x + 16, cy + 1);
      g.setFont(F_M);
      g.setTextDatum(MR_DATUM);
      g.setTextColor(L.col, bg);
      g.drawString(L.val, x + w - 16, cy + 1);
    }
  });
}

void drawGameStatsScreen(bool doFetch) {
  int w = tft.width(), h = tft.height();
  if (doFetch) {
    tft.fillScreen(TFT_BLACK);
    drawTitleBar("WDGW STATS");
    tft.setTextDatum(MC_DATUM);
    tft.setFont(F_M);
    tft.setTextColor(UI_TEXT, TFT_BLACK);
    tft.drawString("Loading WDGWars...", w / 2, h / 2 - 8);
    tft.setFont(F_XS);
    tft.setTextColor(UI_MUTE, TFT_BLACK);
    tft.drawString("Needs Wi-Fi and an API key", w / 2, h / 2 + 14);
    uiResetFont();
    String err;
    fetchWdgGameStats(err);
  }
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("WDGW STATS");
  statsBuild();
  statsPaintList();
  drawThemedButton(8 + 100, h - 38, w - 16 - 100, 32, "REFRESH", getBtnFill(), TFT_WHITE);
  drawBackButton("BACK");
}

// ---------- Pro console ----------
DragState proDrag = {};
void proGeom(int &top, int &bot, int &rowH) { top = 54; bot = tft.height() - 46; rowH = 40; }

void proRowText(int i, const char* &lab, char* val, size_t n) {
  static const char* labs[15] = {
    "Wi-Fi scan", "BLE scan", "BLE duty", "Sweep interval",
    "Wi-Fi RSSI min", "Wi-Fi RSSI max", "BLE RSSI min", "BLE RSSI max",
    "GPS gate", "GPS accuracy", "Skip open APs", "Dedupe BSSID",
    "Channels", "Live session", "Exit Pro mode"
  };
  lab = labs[i];
  switch (i) {
    case 0: snprintf(val, n, "%s", proWifiOn ? "On" : "Off"); break;
    case 1: snprintf(val, n, "%s", proBleOn ? "On" : "Off"); break;
    case 2: snprintf(val, n, "%s", proBleDuty == 0 ? "Low" : (proBleDuty == 2 ? "High" : "Bal")); break;
    case 3: snprintf(val, n, "%d s", proIntervalMs / 1000); break;
    case 4: snprintf(val, n, "%d", proWifiRssiMin); break;
    case 5: snprintf(val, n, "%d", proWifiRssiMax); break;
    case 6: snprintf(val, n, "%d", proBleRssiMin); break;
    case 7: snprintf(val, n, "%d", proBleRssiMax); break;
    case 8: snprintf(val, n, "%s", proGpsGate ? "Fix only" : "Always"); break;
    case 9: snprintf(val, n, "%s", proAccMode == 1 ? "HDOP 5" : (proAccMode == 2 ? "HDOP 2" : (proAccMode == 3 ? "6 sats" : "Off"))); break;
    case 10: snprintf(val, n, "%s", proSkipOpen ? "Yes" : "No"); break;
    case 11: snprintf(val, n, "%s", proDedupe ? "On" : "Off"); break;
    case 12: snprintf(val, n, "%s", proChanMode == 1 ? "2.4" : (proChanMode == 2 ? "5" : (proChanMode == 3 ? "1/6/11" : "All"))); break;
    case 13: snprintf(val, n, "Open"); break;
    default: snprintf(val, n, " "); break;
  }
}

void proPaintList() {
  int top, bot, rowH; proGeom(top, bot, rowH);
  listPaint(top, bot, rowH, proRowCount, proScroll, [&](SkiGfx &g, int i, int x, int y, int w, int h) {
    const char* lab; char val[16];
    proRowText(i, lab, val, sizeof(val));
    uint16_t bg = uiCardFill();
    int rh = h - 6, cy = y + 3 + rh / 2;
    g.fillRoundRect(x, y + 3, w, rh, rh / 2, bg);
    g.setFont(F_S);
    g.setTextDatum(ML_DATUM);
    g.setTextColor(i == 14 ? C_BAD : UI_TEXT, bg);
    g.drawString(lab, x + 16, cy + 1);
    g.setFont(F_M);
    g.setTextDatum(MR_DATUM);
    g.setTextColor(getAccent(), bg);
    g.drawString(val, x + w - 16, cy + 1);
  });
}

void drawProScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("PRO CONSOLE");
  proPaintList();
  drawBackButton("BACK");
  listHint("Tap a row to change it");
}

// ---------- Cluster role screens ----------
DragState unitDrag = {};
int unitScroll = 0;
static const int unitRowCount = 3;
static unsigned long clusterLastMs = 0;

static const char* unitRoleName(uint8_t r) { return r == UNIT_CORE ? "Core" : (r == UNIT_NODE ? "Node" : "Solo"); }

void unitRowText(int i, const char* &lab, char* val, size_t n) {
  static const char* labs[3] = { "Unit role", "Nodes scan", "Cluster status" };
  lab = labs[i];
  if (i == 0) snprintf(val, n, "%s", unitRoleName(unitRole));
  else if (i == 1) snprintf(val, n, "%s", unitRole == UNIT_CORE ? meshRoleName(meshDefRole) : "Core only");
  else snprintf(val, n, "Open");
}

void unitPaintList() {
  int top, bot, rowH; proGeom(top, bot, rowH);
  listPaint(top, bot, rowH, unitRowCount, unitScroll, [&](SkiGfx &g, int i, int x, int y, int w, int h) {
    const char* lab; char val[16];
    unitRowText(i, lab, val, sizeof(val));
    uint16_t bg = uiCardFill();
    int rh = h - 6, cy = y + 3 + rh / 2;
    g.fillRoundRect(x, y + 3, w, rh, rh / 2, bg);
    g.setFont(F_S);
    g.setTextDatum(ML_DATUM);
    g.setTextColor(UI_TEXT, bg);
    g.drawString(lab, x + 16, cy + 1);
    g.setFont(F_M);
    g.setTextDatum(MR_DATUM);
    g.setTextColor((i == 1 && unitRole != UNIT_CORE) ? UI_MUTE : getAccent(), bg);
    g.drawString(val, x + w - 16, cy + 1);
  });
}

void drawUnitScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("UNIT ROLE");
  unitPaintList();
  drawBackButton("BACK");
  listHint(wardriveActive ? "Stop the run to change the role" : "Core collects, Node scans, Solo is alone");
}

void activateUnitRow(int i) {
  beep(1, 25);
  if (i == 0) {
    if (wardriveActive) { drawUnitScreen(); return; }
    unitRole = (uint8_t)((unitRole + 1) % 3);
    meshSavePrefs();
  } else if (i == 1) {
    if (unitRole == UNIT_CORE && !wardriveActive) { meshDefRole = (uint8_t)((meshDefRole + 1) % 3); meshSavePrefs(); }
  } else if (i == 2) {
    currentScreen = CLUSTER_SCREEN;
    drawClusterScreen();
    return;
  }
  drawUnitScreen();
}

static void clusterLine(int &y, const char* s, uint16_t col, const lgfx::IFont* f, int step) {
  tft.setFont(f);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(col, TFT_BLACK);
  tft.drawString(s, 16, y);
  y += step;
}

void clusterPaint() {
  int w = tft.width(), h = tft.height();
  int top = 54, bot = h - 48;
  tft.fillRect(0, top, w, bot - top, TFT_BLACK);
  int y = top + 8;
  char b[64];
  clusterLine(y, unitRole == UNIT_CORE ? "CORE" : (unitRole == UNIT_NODE ? "NODE" : "SOLO"), getAccent(), F_M, 26);
  bool live = wardriveActive && meshOn;
  if (unitRole == UNIT_SOLO) {
    clusterLine(y, "This unit works on its own.", UI_MUTE, F_S, 20);
    clusterLine(y, "Set it to Core or Node in", UI_MUTE, F_S, 18);
    clusterLine(y, "Settings > Cluster role.", UI_MUTE, F_S, 18);
    return;
  }
  if (c5.linked()) snprintf(b, sizeof(b), "ESP-NOW ch 6 on the C5  %s", c5.mac());
  else snprintf(b, sizeof(b), "ESP-NOW needs the C5 on the link");
  clusterLine(y, b, c5.linked() ? UI_MUTE : C_WARN, F_XS, 18);
  if (unitRole == UNIT_CORE) {
    if (!live) {
      clusterLine(y, "Starts with the next run.", UI_TEXT, F_S, 22);
      snprintf(b, sizeof(b), "Nodes scan: %s", meshRoleName(meshDefRole));
      clusterLine(y, b, UI_MUTE, F_S, 22);
      for (int i = 0; i < meshRosterN && y < bot - 18; i++) {
        char m[18]; meshMacStr(meshRoster[i].mac, m);
        snprintf(b, sizeof(b), "%s  %s", m + 9, meshRoleName(meshRoster[i].role));
        clusterLine(y, b, UI_MUTE, F_XS, 17);
      }
      return;
    }
    snprintf(b, sizeof(b), "%d node%s joined", meshNodeCount(), meshNodeCount() == 1 ? "" : "s");
    clusterLine(y, b, meshNodeCount() ? C_OK : C_WARN, F_S, 22);
    if (meshNodeCount() <= 4) {
      for (int i = 0; i < MESH_MAX_NODES && y < bot - 34; i++) {
        if (!meshNodes[i].active) continue;
        char m[18]; meshMacStr(meshNodes[i].mac, m);
        snprintf(b, sizeof(b), "%s  %s", m + 9, meshRoleName(meshNodes[i].role));
        clusterLine(y, b, UI_TEXT, F_XS, 16);
        snprintf(b, sizeof(b), "  %lus ago  W%lu B%lu", (unsigned long)((millis() - meshNodes[i].lastMs) / 1000UL),
                 (unsigned long)meshNodes[i].wifiRx, (unsigned long)meshNodes[i].bleRx);
        clusterLine(y, b, UI_MUTE, F_XS, 18);
      }
    } else {   // many nodes: two columns, one short line each (green = heard in the last 15 s)
      tft.setFont(F_XS);
      tft.setTextDatum(TL_DATUM);
      int k = 0;
      for (int i = 0; i < MESH_MAX_NODES; i++) {
        if (!meshNodes[i].active) continue;
        char m[18]; meshMacStr(meshNodes[i].mac, m, false);
        snprintf(b, sizeof(b), "%s W%lu B%lu", m + 6, (unsigned long)meshNodes[i].wifiRx, (unsigned long)meshNodes[i].bleRx);
        tft.setTextColor((millis() - meshNodes[i].lastMs) < 15000UL ? C_OK : C_WARN, TFT_BLACK);
        tft.drawString(b, 10 + (k % 2) * (w / 2 - 4), y + (k / 2) * 15);
        k++;
      }
      y += ((k + 1) / 2) * 15 + 4;
    }
    y = bot - 34;
    snprintf(b, sizeof(b), "Logged %lu  GPS %s", (unsigned long)rowsLogged, gpsValid ? "fix" : "none");
    clusterLine(y, b, gpsValid ? C_OK : C_WARN, F_XS, 16);
    if (meshCoreDropNoGps || meshDropped) {
      snprintf(b, sizeof(b), "Dropped %lu (no fix) %lu (busy)", (unsigned long)meshCoreDropNoGps, (unsigned long)meshDropped);
      clusterLine(y, b, UI_MUTE, F_XS, 16);
    }
    return;
  }
  // Node
  if (!live) { clusterLine(y, "Starts with the next run.", UI_TEXT, F_S, 22); return; }
  if (!meshNodeLinked()) {
    clusterLine(y, "Searching for a Core...", C_WARN, F_S, 22);
    clusterLine(y, "Start the Core first.", UI_MUTE, F_XS, 18);
  } else {
    char m[18]; meshMacStr(meshCoreMac, m);
    clusterLine(y, "Linked to Core", C_OK, F_S, 22);
    clusterLine(y, m, UI_TEXT, F_XS, 18);
    snprintf(b, sizeof(b), "Scans: %s", meshRoleName(meshNodeRole()));
    clusterLine(y, b, UI_TEXT, F_S, 22);
    snprintf(b, sizeof(b), "Sent W%lu B%lu", (unsigned long)meshNodeSentWifi, (unsigned long)meshNodeSentBle);
    clusterLine(y, b, UI_TEXT, F_S, 22);
    snprintf(b, sizeof(b), "Queued %u  lost %lu", (unsigned)meshNodePending(), (unsigned long)meshNodeDropped);
    clusterLine(y, b, UI_MUTE, F_XS, 18);
  }
}

void drawClusterScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("CLUSTER");
  clusterPaint();
  drawBackButton("BACK");
  uiResetFont();
  clusterLastMs = millis();
}

void clusterScreenTick() {
  if (currentScreen != CLUSTER_SCREEN || millis() - clusterLastMs < 1000) return;
  clusterLastMs = millis();
  clusterPaint();
  uiResetFont();
}

// ---------- Dispatcher (called every loop) ----------
void scrollListsTouch(bool touching, int tx, int ty) {
  int top, bot, rowH, idx;
  switch (currentScreen) {
    case UI_COLOR_SCREEN:
      themeGeom(top, bot);
      idx = listDragTouch(themeDrag, touching, tx, ty, top, bot, 44, colorCount, colorScroll, themePaintList);
      if (idx >= 0) { beep(1, 25); themeTap(idx); touchIgnoreUntilUp = true; }
      break;
    case FILES_SCREEN:
      filesListGeom(top, bot, rowH);
      idx = listDragTouch(filesDrag, touching, tx, ty, top, bot, rowH, fileBrowserCount, filesScrollPx, filesPaintList);
      if (idx >= 0) { fileSelected[idx] = !fileSelected[idx]; fileArmDelete = 0; beep(1, 18); drawFilesScreen(); }
      break;
    case WIFI_SCAN_SCREEN:
      wifiListGeom(top, bot, rowH);
      idx = listDragTouch(wifiDrag, touching, tx, ty, top, bot, rowH, wifiScanCount, wifiScrollPx, wifiPaintList);
      if (idx >= 0) {
        pendingSSID = wifiScanSSID[idx];
        pendingPass = "";
        currentScreen = WIFI_PASS_SCREEN;
        drawWifiPassScreen();
        beep(1, 30);
        touchIgnoreUntilUp = true;
      }
      break;
    case DISCLAIMER_SCREEN:
      discGeom(top, bot, rowH);
      listDragTouch(discDrag, touching, tx, ty, top, bot, rowH, DISC_N, discScrollPx, discPaintList);
      break;
    case GAME_STATS_SCREEN:
      statsGeom(top, bot, rowH);
      listDragTouch(statsDrag, touching, tx, ty, top, bot, rowH, statN, gameStatsScroll, statsPaintList);
      break;
    case UNIT_SCREEN:
      proGeom(top, bot, rowH);
      idx = listDragTouch(unitDrag, touching, tx, ty, top, bot, rowH, unitRowCount, unitScroll, unitPaintList);
      if (idx >= 0) { activateUnitRow(idx); touchIgnoreUntilUp = true; }
      break;
    case PRO_SCREEN:
      proGeom(top, bot, rowH);
      idx = listDragTouch(proDrag, touching, tx, ty, top, bot, rowH, proRowCount, proScroll, proPaintList);
      if (idx >= 0) { activateProRow(idx); touchIgnoreUntilUp = true; }
      break;
    default: break;
  }
}

// ---------- Theme apply, file list, Wi-Fi scan ----------
void applyUIColor(uint16_t c) {
  accentColor = c;
  wdgwTheme = false;
  hudTheme = false;
  saveCalibration();
  beep(2, 60);
  drawUIColorScreen();
}

void applyWdgwTheme() {
  wdgwTheme = true;
  hudTheme = false;
  accentColor = wdgwChrome;
  saveCalibration();
  beep(2, 60);
  drawUIColorScreen();
}






void showWdgStatusScreen(const char* line1, const char* line2 = "", const char* line3 = "",
                          int progress = -1, int progressMax = 0, const char* title = "UPLOAD") {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar(title && title[0] ? title : "UPLOAD");
  int w = tft.width();
  int h = tft.height();
  bool land = w > h;
  int cw = min(280, w - 24), chh = land ? 150 : 176;
  int cx = (w - cw) / 2, cy = 52 + ((h - 52 - 8) - chh) / 2;
  uiCard(cx, cy, cw, chh, getAccent(), false);
  uint16_t fill = uiCardFill();
  int icon = iconForTitle(title && title[0] ? title : "UPLOAD");
  // icon in a tinted ring
  int ix = w / 2, iy = cy + (land ? 28 : 32);
  tft.fillCircle(ix, iy, 20, blend565(fill, getAccent(), 50));
  drawIcon(icon, 26, ix - 13, iy - 13, getAccent(), blend565(fill, getAccent(), 50));
  int ty = iy + 34;
  tft.setTextDatum(MC_DATUM);
  tft.setFont(F_M);
  if (tft.textWidth(line1) > cw - 16) tft.setFont(F_S);
  tft.setTextColor(UI_TEXT, fill);
  tft.drawString(line1, w / 2, ty);
  uiResetFont();
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_OK, fill);
  if (line2 && line2[0]) tft.drawString(line2, w / 2, ty + 20);
  tft.setTextColor(UI_MUTE, fill);
  if (line3 && line3[0]) {
    // word-wrap (error reasons can be long): up to 3 lines, fewer when a progress bar needs the room
    int maxLines = (progress >= 0 && progressMax > 0 && land) ? 2 : 3;
    String rest = line3;
    for (int ln = 0; ln < maxLines && rest.length(); ln++) {
      String cut = rest;
      if (tft.textWidth(cut) > cw - 16) {
        int fit = 0;
        for (int i = 1; i <= (int)rest.length(); i++) if (tft.textWidth(rest.substring(0, i)) <= cw - 16) fit = i; else break;
        int sp = rest.lastIndexOf(' ', fit);
        int brk = (sp > fit / 2) ? sp : fit;
        cut = rest.substring(0, brk);
        if (ln == maxLines - 1) cut = rest.substring(0, max(1, fit - 1)) + "~";
      }
      tft.drawString(cut, w / 2, ty + 34 + ln * 13);
      rest = rest.substring(min((int)rest.length(), (int)cut.length())); rest.trim();
    }
  }
  if (progress >= 0 && progressMax > 0) {
    int barW = cw - 32, barH = 10;
    int bx = cx + 16, by = cy + chh - 30;
    tft.fillRoundRect(bx, by, barW, barH, 5, C565(30, 33, 42));
    int fw = (int)((long)barW * progress / progressMax);
    fw = constrain(fw, 0, barW);
    if (fw > 6) tft.fillRoundRect(bx, by, fw, barH, 5, getAccent());
    char pct[24];
    snprintf(pct, sizeof(pct), "%d / %d", progress, progressMax);
    tft.setTextColor(UI_TEXT, fill);
    tft.drawString(pct, w / 2, by + barH + 9);
  }
  uiResetFont();
}

// On-device WDGWars upload (needs home WiFi + API key)

void freeLogNameLists() {
  String* s = logNameScratch();
  for (int i = 0; i < MAX_LOG_FILES; i++) { fileNames[i] = String(); s[i] = String(); upJobFiles[i] = String(); }
  fileBrowserCount = 0;
}

void loadCsvFileList() {
  openLogFS();                         // remounts the card if needed; copies flash logs onto it
  for (int i = 0; i < MAX_LOG_FILES; i++) { fileSelected[i] = false; fileNames[i] = ""; fileWhere[i] = 0; }
  fileBrowserCount = listAllLogs(fileNames, MAX_LOG_FILES, nullptr, fileWhere);
  fileBrowserScroll = 0; filesScrollPx = 0;
}



void doWifiScan() {
  wifiScanCount = 0;
  wifiScanScroll = 0; wifiScrollPx = 0;
  showWdgStatusScreen("Scanning WiFi...", "Please wait", "", -1, 0, "WIFI");
  wifiFailReason = "";
  if (wifiStaUp()) {
    WiFi.disconnect(false);
    delay(80);
  }
  int n = WiFi.scanNetworks(false, true);
  if (n < 0) {
    if (!wifiFailReason.length()) wifiFailReason = "Scan failed (code " + String(n) + ")";
    Serial.printf("Wi-Fi scan failed: %d, heap %u\n", n, (unsigned)ESP.getFreeHeap());
    n = 0;
  }
  if (n > 20) n = 20;
  for (int i = 0; i < n; i++) {
    wifiScanSSID[i] = WiFi.SSID(i);
    wifiScanRSSI[i] = WiFi.RSSI(i);
  }
  wifiScanCount = n;
  WiFi.scanDelete();
}

void drawRssiBars(int x, int y, int rssi, uint16_t bg) {
  int lvl = rssi >= -55 ? 4 : (rssi >= -67 ? 3 : (rssi >= -78 ? 2 : 1));
  uint16_t on = lvl >= 3 ? C_OK : (lvl == 2 ? C_WARN : C_BAD);
  for (int k = 0; k < 4; k++) {
    int bh = 3 + k * 3;
    tft.fillRect(x + k * 4, y + 12 - bh, 3, bh, k < lvl ? on : blend565(bg, UI_LINE, 220));
  }
}


// Keyboard layers: 0=lower, 1=UPPER, 2=symbols
// ---------- Big-key password keyboard (resistive-friendly) ----------
// Modes: 0=letters, 1=numbers, 2=symbols
// Letter pages: 0=A-M, 1=N-Z (lower/upper via kbUpperCase)
int kbMode = 0;
int kbPage = 0;
bool kbUpperCase = false;

static const char* kbLettersLo[2] = {
  "abcdefghijklm",
  "nopqrstuvwxyz"
};
static const char* kbLettersUp[2] = {
  "ABCDEFGHIJKLM",
  "NOPQRSTUVWXYZ"
};
static const char* kbNumbers = "1234567890";
static const char* kbSymbols = "!@#$%&*()-_=+.?";

// Fills geometry for current screen size
void wifiPassKbGeom(int &fieldY, int &fieldH, int &gridY, int &keyH, int &keyGap,
                    int &actY, int &actH, int &joinY, int &joinH, int &cols) {
  int w = tft.width();
  int h = tft.height();
  bool land = (w > h);
  cols = land ? 7 : 7;
  if (land) {
    fieldY = 40;
    fieldH = 22;
    gridY = 64;
    keyGap = 3;
    actH = 28;
    joinH = 30;
    joinY = h - joinH - 2;
    actY = joinY - actH - 3;
    // 2 key rows between gridY and actY
    int gridH = actY - gridY - 2;
    keyH = (gridH - keyGap) / 2;
    if (keyH < 28) keyH = 28;
    if (keyH > 40) keyH = 40;
  } else {
    fieldY = 66;
    fieldH = 28;
    gridY = 100;
    keyGap = 4;
    actH = 32;
    joinH = 36;
    joinY = h - joinH - 6;
    actY = joinY - actH - 6;
    int gridH = actY - gridY - 4;
    keyH = (gridH - keyGap) / 2;
    if (keyH < 34) keyH = 34;
    if (keyH > 48) keyH = 48;
  }
}

const char* wifiPassActiveKeys() {
  if (kbMode == 1) return kbNumbers;
  if (kbMode == 2) return kbSymbols;
  return kbUpperCase ? kbLettersUp[kbPage & 1] : kbLettersLo[kbPage & 1];
}

void drawWifiPassScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("PASSWORD");
  int w = tft.width();
  int h = tft.height();
  bool land = (w > h);

  int fieldY, fieldH, gridY, keyH, keyGap, actY, actH, joinY, joinH, cols;
  wifiPassKbGeom(fieldY, fieldH, gridY, keyH, keyGap, actY, actH, joinY, joinH, cols);

  // SSID caption (portrait has room above the field)
  if (!land) {
    tft.setTextDatum(ML_DATUM);
    tft.setFont(F_XS);
    tft.setTextColor(UI_MUTE, TFT_BLACK);
    String title = pendingSSID.length() ? pendingSSID : "SSID";
    if ((int)title.length() > 30) title = title.substring(0, 30);
    drawIcon(ICON_WIFI, 14, 8, fieldY - 16, getAccent(), TFT_BLACK);
    tft.drawString(title, 26, fieldY - 9);
  }
  // Password field
  uint16_t ff = uiCardFill();
  tft.fillRoundRect(6, fieldY, w - 12, fieldH, fieldH / 2, ff);
  tft.setFont(F_DS);
  tft.setTextDatum(ML_DATUM);
  String shown = pendingPass;
  int maxShow = land ? 36 : 24;
  if ((int)shown.length() > maxShow) shown = shown.substring(shown.length() - maxShow);
  if (shown.length()) {
    tft.setTextColor(UI_TEXT, ff);
    tft.drawString(shown, 13, fieldY + fieldH / 2 + 1);
    int cx = 13 + tft.textWidth(shown) + 2;
    tft.fillRect(cx, fieldY + 6, 2, fieldH - 12, getAccent());
  } else {
    tft.setTextColor(UI_DIM, ff);
    tft.setFont(F_XS);
    tft.drawString("Type the Wi-Fi password", 13, fieldY + fieldH / 2 + 1);
  }
  uiResetFont();

  // Key grid: 2 rows x cols large keys
  const char* keys = wifiPassActiveKeys();
  int nkeys = strlen(keys);
  int keyW = (w - 8) / cols;
  int startX = (w - keyW * cols) / 2;
  for (int i = 0; i < nkeys && i < cols * 2; i++) {
    int r = i / cols;
    int c = i % cols;
    int x = startX + c * keyW;
    int y = gridY + r * (keyH + keyGap);
    uint16_t kf = blend565(uiCardFill(), TFT_WHITE, 10);
    tft.fillRoundRect(x + 2, y, keyW - 4, keyH, 8, kf);
    tapZone(x + 2, y, keyW - 4, keyH);
    char ch[2] = { keys[i], 0 };
    tft.setTextDatum(MC_DATUM);
    tft.setFont(F_DK);
    tft.setTextColor(UI_TEXT, kf);
    tft.drawString(ch, x + keyW / 2, y + keyH / 2);
  }
  uiResetFont();

  // Mode / edit row: SPC | ABC | 123 | # | < | > | BKSP
  const char* labs[7] = { "SPC", "ABC", "123", "#+=", "<", ">", "DEL" };
  if (kbMode == 0) labs[1] = kbUpperCase ? "abc" : "ABC";
  int nAct = 7;
  int aw = (w - 10) / nAct;
  for (int i = 0; i < nAct; i++) {
    int x = 5 + i * aw;
    bool on = (i == 1 && kbMode == 0 && kbUpperCase) || (i == 2 && kbMode == 1) || (i == 3 && kbMode == 2) ||
              (i == 4 && kbMode == 0 && kbPage == 0) || (i == 5 && kbMode == 0 && kbPage == 1);
    uint16_t af = on ? blend565(uiCardFill(), getAccent(), 70) : uiCardFill();
    tft.fillRoundRect(x, actY, aw - 2, actH, actH / 2, af);
    tft.setTextDatum(MC_DATUM);
    tft.setFont(F_XS);
    tft.setTextColor(on ? UI_TEXT : UI_MUTE, af);
    tft.drawString(labs[i], x + (aw - 2) / 2, actY + actH / 2);
  }

  int jw = (w - 18) / 2;
  drawThemedButton(6, joinY, jw, joinH, "JOIN", C_GREEN, TFT_BLACK);
  drawThemedButton(12 + jw, joinY, jw, joinH, "BACK", getBtnFill(), getTextAccent());
}






// ---------- Wi-Fi screen ----------
void drawWifiScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("WIFI");
  int w = tft.width();
  int h = tft.height();
  bool landscape = (w > h);

  bool connected = (WiFi.status() == WL_CONNECTED);
  homeWifiConnected = connected;
  if (connected) homeWifiIP = WiFi.localIP().toString();

  int navH = landscape ? 36 : 34;
  int navY = h - navH - 6;
  int btnH = landscape ? 40 : 44;
  int btnY = navY - btnH - 8;
  int btnW = (w - 24) / 2;
  int gap = 8;
  int x0 = 8;
  int x1 = x0 + btnW + gap;

  // Saved-network card
  int cy = 54, ch = btnY - 8 - cy;
  if (ch > 110) ch = 110;
  uint16_t fill = uiCardFill();
  uiCard(8, cy, w - 16, ch, connected ? C_OK : uiBorder(), false);
  int icx = 8 + 30, icy = cy + (landscape ? ch / 2 : 34);
  uint16_t ic = connected ? C_OK : UI_MUTE;
  tft.fillCircle(icx, icy, 20, blend565(fill, ic, 45));
  drawIcon(ICON_WIFI, 26, icx - 13, icy - 13, ic, blend565(fill, ic, 45));
  tft.setFont(F_XS);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(UI_MUTE, fill);
  tft.setFont(F_XS);
  tft.drawString("Saved network", 62, cy + 12);
  uiResetFont();
  String ssidShow = homeSSID.length() ? homeSSID : "(none saved)";
  tft.setFont(homeSSID.length() ? F_DK : F_M);
  while (ssidShow.length() > 1 && tft.textWidth(ssidShow) > w - 80) ssidShow = ssidShow.substring(0, ssidShow.length() - 1);
  tft.setTextColor(homeSSID.length() ? UI_TEXT : UI_DIM, fill);
  tft.drawString(ssidShow, 62, cy + 25);
  uiResetFont();
  const char* st = connected ? "Connected" : "Offline";
  uint16_t sc = connected ? C_OK : C_BAD;
  tft.setFont(F_XS);
  tft.setTextDatum(TL_DATUM);
  tft.fillCircle(66, cy + 62, 3, sc);
  tft.setTextColor(sc, fill);
  tft.drawString(st, 74, cy + 58);
  if (connected) {
    tft.setTextColor(UI_TEXT, fill);
    tft.drawString(homeWifiIP, 74 + tft.textWidth(st) + 10, cy + 58);
  }
  if (!landscape && ch >= 90) {
    tft.setTextColor(UI_DIM, fill);
    tft.drawString(connected ? ("Portal: http://" + homeWifiIP).c_str() : "Connect to upload logs", 20, cy + ch - 18);
  }
  uiResetFont();

  uint16_t connCol = connected ? getBtnFill() : C_OK;
  uint16_t discCol = connected ? C_BAD : getBtnFill();
  drawThemedButton(x0, btnY, btnW, btnH, "CONNECT", connCol, TFT_WHITE);
  drawThemedButton(x1, btnY, btnW, btnH, "OFFLINE", discCol, TFT_WHITE);

  int navW = (w - 24) / 2;
  drawThemedButton(8, navY, navW, navH, "BACK", getBtnFill(), getTextAccent());
  drawThemedButton(16 + navW, navY, navW, navH, "FIND NET", getBtnFill(), getTextAccent());
}

// ---------- Logs: select, delete, upload from the board ----------
int filesSelectedCount() {
  int n = 0;
  for (int i = 0; i < fileBrowserCount; i++) if (fileSelected[i]) n++;
  return n;
}

void filesGeom(int &listTop, int &listBottom, int &rowH, int &rowX, int &rowW,
               int &ax, int &dockY, int &viewRows) {
  int w = tft.width();
  int h = tft.height();
  listTop = 70;
  listBottom = h - 82;
  rowH = 36;
  rowX = 10;
  rowW = w - 26;
  ax = w;
  dockY = h - 76;
  viewRows = max(1, (listBottom - listTop - 6) / rowH);
}


void filesShowMsg(const char* a, const char* b) {
  showWdgStatusScreen(a, b, "Returning...", -1, 0, "FILES");
  delay(2500);
  loadCsvFileList();
  drawFilesScreen();
}

void filesDeleteSelected() {
  int n = 0;
  for (int i = 0; i < fileBrowserCount; i++) {
    if (!fileSelected[i]) continue;
    String path = "/" + fileNames[i];
    if (logRemoveAny(path)) n++;
  }
  char buf[32];
  snprintf(buf, sizeof(buf), "Removed %d file(s)", n);
  filesShowMsg("Delete selected", buf);
}

void filesDeleteAll() {
  int n = 0;
  for (int i = 0; i < fileBrowserCount; i++) {
    String path = "/" + fileNames[i];
    if (logRemoveAny(path)) n++;
  }
  char buf[32];
  snprintf(buf, sizeof(buf), "Removed %d file(s)", n);
  filesShowMsg("Delete all CSV", buf);
}

void filesUploadSelected(bool doWigle, bool doWdg) {
  if (WiFi.status() != WL_CONNECTED) {
    if (homeSSID.length() == 0 || !tryConnectHomeWifi(15000)) {
      filesShowMsg("No internet WiFi", "Set home WiFi first");
      return;
    }
  }
  int ok = 0, fail = 0, skip = 0, done = 0;
  String firstErr = "";
  for (int i = 0; i < fileBrowserCount; i++) {
    if (!fileSelected[i]) continue;
    done++;
    String path = "/" + fileNames[i];
    showWdgStatusScreen("Uploading...", fileNames[i].c_str(), "", done - 1, max(1, fileBrowserCount), "FILES");
    if (doWigle) {
      if (wigleApiName.length() < 1) { fail++; if (!firstErr.length()) firstErr = "WiGLE: no API name saved"; }
      else if (uploadOneCsvToWigle(path) == 1) ok++;
      else { fail++; if (!firstErr.length()) firstErr = "WiGLE: " + lastWigleError; }
    }
    if (doWdg) {
      if (wdgApiKey.length() < 8) { fail++; if (!firstErr.length()) firstErr = "WDG: no API key saved"; }
      else {
        int r = uploadOneCsvToWdg(path);
        if (r == 1) ok++; else if (r == 2) skip++;
        else { fail++; if (!firstErr.length()) firstErr = "WDG: " + lastWdgError; }
      }
    }
  }
  if (done == 0) { filesShowMsg("Nothing selected", "Tap files to select"); return; }
  char res[48];
  snprintf(res, sizeof(res), "OK:%d Skip:%d Fail:%d", ok, skip, fail);
  showWdgStatusScreen("Upload done", res, firstErr.length() ? firstErr.c_str() : "Returning...", done, done, "FILES");
  if (firstErr.length()) Serial.println("First upload error: " + firstErr);
  delay(firstErr.length() ? 9000 : 5000);
  loadCsvFileList();
  drawFilesScreen();
}

void doWdgUploadFromDevice() {
  if (wdgApiKey.length() < 8) {
    showWdgStatusScreen("No API key", "Set key in web portal", "Settings > OPEN PORTAL");
    delay(2500);
    drawSettingsScreen();
    return;
  }

  // Ensure WiFi
  if (WiFi.status() != WL_CONNECTED) {
    showWdgStatusScreen("Connecting WiFi...", homeSSID.c_str(), "Please wait");
    if (homeSSID.length() == 0 || !tryConnectHomeWifi(15000)) {
      showWdgStatusScreen("No internet WiFi", "Set home WiFi in portal", "or move in range");
      delay(2500);
      drawSettingsScreen();
      return;
    }
  }

  showWdgStatusScreen("Uploading CSVs...", WiFi.localIP().toString().c_str(), "Do not power off");

  String* names = logNameScratch();
  int n = 0;
  n = listAllLogs(names, MAX_LOG_FILES);

  if (n == 0) {
    showWdgStatusScreen("No CSV files", "Run a wardrive first", "");
    delay(2000);
    drawSettingsScreen();
    return;
  }

  int ok = 0, skip = 0, fail = 0;
  String wdgFirstErr = "";
  for (int i = 0; i < n; i++) {
    char line2[40];
    snprintf(line2, sizeof(line2), "File %d of %d", i + 1, n);
    showWdgStatusScreen("WDGWars upload", line2, names[i].c_str(), i, n);
    int r = uploadOneCsvToWdg("/" + names[i]);
    if (r == 1) ok++;
    else if (r == 2) skip++;
    else { fail++; if (!wdgFirstErr.length()) wdgFirstErr = lastWdgError; }
    // show progress after file completes
    showWdgStatusScreen("WDGWars upload", line2, names[i].c_str(), i + 1, n);
  }

  char result[64];
  snprintf(result, sizeof(result), "OK:%d  Skip:%d  Fail:%d", ok, skip, fail);
  showWdgStatusScreen("Upload finished", result, wdgFirstErr.length() ? wdgFirstErr.c_str() : "Returning soon", n, n);
  beep(ok > 0 ? 2 : 1, 60);
  delay(7000);
  drawSettingsScreen();
}



// ---------- WDGWars WDGW Stats (GET /api/me) ----------
bool fetchWdgGameStats(String &errOut) {
  errOut = "";
  wdgMeOk = false;
  if (wdgApiKey.length() < 8) {
    errOut = "No WDG API key — set in web portal";
    wdgMeStatus = errOut;
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    if (homeSSID.length() == 0) {
      errOut = "No home WiFi — set in portal";
      wdgMeStatus = errOut;
      return false;
    }
    if (!tryConnectHomeWifi(15000)) {
      errOut = "WiFi connect failed";
      wdgMeStatus = errOut;
      return false;
    }
  }

  SKIRF_SECURE_CLIENT client;
  if (!tlsOpen(client, "wdgwars.pl", errOut)) {
    wdgMeStatus = errOut;
    return false;
  }

  client.print("GET /api/me HTTP/1.1\r\n");
  client.print("Host: wdgwars.pl\r\n");
  client.print("User-Agent: SKIrf-Wardriver/1.0\r\n");
  client.print("Accept: application/json\r\n");
  client.print("X-API-Key: " + wdgApiKey + "\r\n");
  client.print("Connection: close\r\n\r\n");
  client.flush();

  unsigned long t0 = millis();
  while (client.connected() && !client.available() && millis() - t0 < 20000) {
    delay(10);
    yield();
  }
  if (!client.available()) {
    client.stop();
    errOut = "No response from server";
    wdgMeStatus = errOut;
    return false;
  }

  String statusLine = client.readStringUntil('\n');
  statusLine.trim();
  Serial.println(statusLine);

  int contentLen = -1;
  bool chunked = false;
  t0 = millis();
  while (millis() - t0 < 10000) {
    if (!client.available()) {
      if (!client.connected()) break;
      delay(5);
      continue;
    }
    String line = client.readStringUntil('\n');
    line.trim();
    if (line.length() == 0) break;
    String low = line;
    low.toLowerCase();
    if (low.startsWith("content-length:")) {
      contentLen = low.substring(15).toInt();
    } else if (low.indexOf("chunked") >= 0) {
      chunked = true;
    }
  }

  String body;
  body.reserve(contentLen > 0 ? (size_t)contentLen + 16 : 1024);
  t0 = millis();

  if (chunked) {
    while (millis() - t0 < 15000) {
      while (!client.available() && client.connected() && millis() - t0 < 15000) {
        delay(5);
        yield();
      }
      if (!client.available()) break;
      String hexLen = client.readStringUntil('\n');
      hexLen.trim();
      int cl = (int)strtol(hexLen.c_str(), nullptr, 16);
      if (cl <= 0) break;
      int got = 0;
      while (got < cl && millis() - t0 < 15000) {
        if (!client.available()) { delay(2); yield(); continue; }
        char c = (char)client.read();
        if (body.length() < 8192) body += c;
        got++;
      }
      client.readStringUntil('\n');
    }
  } else {
    while (millis() - t0 < 15000) {
      while (client.available()) {
        char c = (char)client.read();
        if (body.length() < 8192) body += c;
        if (contentLen > 0 && (int)body.length() >= contentLen) goto body_done;
      }
      if (!client.connected() && !client.available()) break;
      delay(5);
      yield();
    }
  }
body_done:
  client.stop();

  Serial.printf("WDG /api/me body len=%u contentLen=%d chunked=%d\n",
                (unsigned)body.length(), contentLen, (int)chunked);

  int brace = body.indexOf('{');
  if (brace < 0) {
    errOut = statusLine.length() ? statusLine : "No JSON in response";
    wdgMeStatus = errOut;
    return false;
  }
  body = body.substring(brace);
  int last = body.lastIndexOf('}');
  if (last > 0) body = body.substring(0, last + 1);

  DynamicJsonDocument doc(4096);
  DeserializationError e = deserializeJson(doc, body);
  if (e) {
    errOut = String("JSON: ") + e.c_str();
    Serial.printf("JSON fail tail: %s\n",
                  body.substring(body.length() > 100 ? body.length() - 100 : 0).c_str());
    wdgMeStatus = errOut;
    return false;
  }

  // Success is {"ok": true, "username": ...} (as WDGWars' own client reads it). The old test
  // here was inverted and reported every good reply as a rejected key.
  bool apiOk = doc["ok"] | false;
  if (!apiOk && !doc["username"].is<const char*>()) {
    String er = doc["error"] | "";
    if (!er.length()) er = httpReason(statusLine, "");
    errOut = er;
    wdgMeStatus = errOut;
    return false;
  }

  wdgMeUser = doc["username"] | "?";
  wdgMeGang = doc["gang"] | "";
  wdgMeWifi = doc["wifi"] | 0;
  wdgMeBle = doc["ble"] | 0;
  wdgMeAircraft = doc["aircraft"] | 0;
  wdgMeMesh = doc["mesh"] | 0;
  wdgMeTotal = doc["total"] | 0;
  wdgMeToday = doc["recent_today"] | 0;
  wdgMe7d = doc["recent_7d"] | 0;
  wdgMeOk = true;
  wdgMeStatus = "OK";
  errOut = "";
  return true;
}



// ---------- Settings actions, Pro session, brightness ----------
void activateSettingsItem(int i) {
  if (i >= 20 && i <= 23) { runPowerAction(i); return; }
#if SKIRF_TAB5_5GHZ
  if (i == 24) { runC5StatusScreen(); currentScreen = SETTINGS_SCREEN; drawSettingsScreen(); return; }
#endif
  if (i < 0 || i >= settingsCount) return;
  beep(1, 35);
  touchIgnoreUntilUp = true;
  if (i == 0) { currentScreen = BRIGHTNESS_SCREEN; drawBrightnessScreen(); }
  else if (i == 1) { currentScreen = UI_COLOR_SCREEN; colorScroll = 0; drawUIColorScreen(); }
  else if (i == 2) { currentScreen = ORIENTATION_SCREEN; drawOrientationScreen(); }
  else if (i == 3) {
    startPortalAP();
    runPortalCountdown();  // non-blocking; loop ticks until done
    touchIgnoreUntilUp = true;
  }
  else if (i == 4) {
    loadCsvFileList();
    currentScreen = FILES_SCREEN;
    drawFilesScreen();
  }
  else if (i == 5) {
    currentScreen = WIFI_SCREEN;
    drawWifiScreen();
  }
  else if (i == 6) {
    disclaimerScroll = 0; discScrollPx = 0;
    currentScreen = DISCLAIMER_SCREEN;
    drawDisclaimerScreen();
  }
  else if (i == 7) {
    gpsPinEditRx = gpsRxPin;
    gpsPinEditTx = gpsTxPin;
    gpsEditFocusRx = true;
    gpsPinsScroll = 0;
    currentScreen = GPS_PINS_SCREEN;
    drawGpsPinsScreen();
  }
  else if (i == 8) { runC6FirmwareScreen(); currentScreen = SETTINGS_SCREEN; drawSettingsScreen(); }
  else if (i == 11) { currentScreen = STORAGE_SCREEN; drawStorageScreen(); }
  else if (i == 12) { unitScroll = 0; currentScreen = UNIT_SCREEN; drawUnitScreen(); }
  else if (i == 9) {
    currentScreen = GAME_STATS_SCREEN;
    gameStatsScroll = 0;
    drawGameStatsScreen(true);  // fetch on open
  }
  else if (i == 10) {
    if (!proMode) {
      proMode = true;
      saveCalibration();
    }
    proScroll = 0;
    currentScreen = PRO_SCREEN;
    drawProScreen();
  }
}



void drawProSessionScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("SESSION");
  int w = tft.width();
  int h = tft.height();
  const int top = 52, bot = h - 44;
  tft.fillRoundRect(4, top, w - 8, bot - top, 6, C565(4, 14, 4));
  const int lines = 13;
  int rowH = (bot - top - 8) / lines;
  if (rowH > 22) rowH = 22;
  bool big = rowH >= 17;
  int y = top + 4 + rowH / 2;
  uint16_t bg = C565(4, 14, 4);
  auto line = [&](const char* k, const char* v, uint16_t vc) {
    if (big) tft.setFont(F_S); else tft.setFont(F_XS);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(proText, bg);
    tft.drawString(k, 12, y);
    tft.setTextDatum(MR_DATUM);
    tft.setTextColor(vc ? vc : proCyan, bg);
    tft.drawString(v, w - 12, y);
    y += rowH;
  };
  char b[40];
  snprintf(b, sizeof(b), "%d", proSweepCount);
  line("SWEEPS", b, proCyan);
  if (proLastSweepMs) snprintf(b, sizeof(b), "%lus ago  (%.1fs)", (millis() - proLastSweepMs) / 1000, wdLastSweepMs / 1000.0f);
  else snprintf(b, sizeof(b), "--");
  line("LAST SWEEP", b, TFT_WHITE);
  snprintf(b, sizeof(b), "%d", sessionWifi24Total);
  line("UNIQUE 2.4", b, C_W24);
  if (SKIRF_TAB5_5GHZ) {
    snprintf(b, sizeof(b), "%d", sessionWifi5Total);
    line("UNIQUE 5", b, C_W5);
  }
  snprintf(b, sizeof(b), "%d", sessionBleTotal);
  line("UNIQUE BLE", b, C_BLE);
  snprintf(b, sizeof(b), "%lu", (unsigned long)rowsLogged);
  line("CSV ROWS", b, proCyan);
  snprintf(b, sizeof(b), "%d / %d / %d", wardriveWifi24Count, wardriveWifi5Count, wardriveBleCount);
  line("LAST 2.4/5/BLE", b, TFT_WHITE);
  if (proRssiSeenMax > -127) snprintf(b, sizeof(b), "%d .. %d", proRssiSeenMin, proRssiSeenMax);
  else snprintf(b, sizeof(b), "--");
  line("RSSI SEEN", b, proAmber);
  line("GPS", gpsValid ? "LOCK" : "SEARCH", gpsValid ? C_OK : C_BAD);
  snprintf(b, sizeof(b), "%d", gpsSats);
  line("SATS", b, gpsSats >= 4 ? C_OK : C_WARN);
  line("WIFI RADIO", proWifiOn ? "ARM" : "SAFE", proWifiOn ? C_OK : C_BAD);
  line("BLE RADIO", proBleOn ? "ARM" : "SAFE", proBleOn ? C_OK : C_BAD);
  String fn = wardriveFile.length() ? wardriveFile : String("--");
  if (fn.startsWith("/")) fn = fn.substring(1);
  if (fn.length() > 24) fn = fn.substring(fn.length() - 24);
  line("LOG", fn.c_str(), UI_MUTE);
  uiResetFont();
  drawBackButton("BACK");
}

void proCycleRssi(int &v, bool isMin) {
  static const int steps[] = { -100, -95, -90, -85, -80, -70, -60, -50, -40, -30, -20, -10 };
  int n = 12;
  int idx = 0;
  for (int i = 0; i < n; i++) if (steps[i] == v) { idx = i; break; }
  idx = (idx + 1) % n;
  v = steps[idx];
  if (isMin && proWifiRssiMin > proWifiRssiMax) { /* allow, filter swaps */ }
  (void)isMin;
}

void activateProRow(int i) {
  beep(1, 25);
  if (i == 0) proWifiOn = !proWifiOn;
  else if (i == 1) proBleOn = !proBleOn;
  else if (i == 2) { proBleDuty = (proBleDuty + 1) % 3; }
  else if (i == 3) {
    if (proIntervalMs <= 3000) proIntervalMs = 5000;
    else if (proIntervalMs <= 5000) proIntervalMs = 8000;
    else if (proIntervalMs <= 8000) proIntervalMs = 12000;
    else proIntervalMs = 3000;
  }
  else if (i == 4) proCycleRssi(proWifiRssiMin, true);
  else if (i == 5) proCycleRssi(proWifiRssiMax, false);
  else if (i == 6) proCycleRssi(proBleRssiMin, true);
  else if (i == 7) proCycleRssi(proBleRssiMax, false);
  else if (i == 8) proGpsGate = !proGpsGate;
  else if (i == 9) proAccMode = (proAccMode + 1) % 4;
  else if (i == 10) proSkipOpen = !proSkipOpen;
  else if (i == 11) proDedupe = !proDedupe;
  else if (i == 12) { proChanMode = (proChanMode + 1) % 4; if (!SKIRF_TAB5_5GHZ && proChanMode == 2) proChanMode = 3; }
  else if (i == 13) {
    currentScreen = PRO_SESSION_SCREEN;
    drawProSessionScreen();
    return;
  }
  else if (i == 14) {
    proMode = false;
    saveCalibration();
    currentScreen = SETTINGS_SCREEN;
    drawSettingsScreen();
    return;
  }
  saveCalibration();
  drawProScreen();
}




void brightGeom(int &cardY, int &cardH, int &sliderY, int &presetY, int &presetH) {
  bool land = tft.width() > tft.height();
  if (land) { cardY = 54; cardH = 50; sliderY = 124; presetY = 156; presetH = 32; }
  else { cardY = 58; cardH = 62; sliderY = 150; presetY = 196; presetH = 36; }
}
static const int brightPresets[3] = { 30, 140, 255 };

void drawBrightnessValue() {
  int w = tft.width();
  int cardY, cardH, sliderY, presetY, presetH;
  brightGeom(cardY, cardH, sliderY, presetY, presetH);
  int cw = min(200, w - 40);
  int cx = (w - cw) / 2;
  uiCard(cx, cardY, cw, cardH, getAccent(), false);
  uint16_t fill = uiCardFill();
  drawIcon(ICON_BRIGHTNESS, 26, cx + 14, cardY + (cardH - 26) / 2, getAccent(), fill);
  char buf[16];
  snprintf(buf, sizeof(buf), "%d%%", (brightness * 100 + 127) / 255);
  tft.setTextDatum(MC_DATUM);
  tft.setFont(F_XL);
  if (cardH < 56) tft.setFont(F_L);
  tft.setTextColor(UI_TEXT, fill);
  tft.drawString(buf, cx + cw / 2 + 16, cardY + cardH / 2 + 1);
  uiResetFont();
}

// ================= STORAGE: card status, card test, where logs go =================
String sdTestText = "Not tested - tap TEST CARD";
uint16_t sdTestCol = 0;

static int countFlashLogs(uint32_t &bytes) {
  bytes = 0; int n = 0;
  if (!flashUp()) return 0;
  File root = LittleFS.open("/");
  if (!root) return 0;
  File f = root.openNextFile();
  while (f) {
    String name = f.name(); if (name.startsWith("/")) name = name.substring(1);
    if (!f.isDirectory() && isCsvName(name)) { n++; bytes += f.size(); }
    f = root.openNextFile();
  }
  root.close();
  return n;
}

static void fmtBytes(uint64_t b, char* out, size_t n) {
  if (b >= 1073741824ULL) snprintf(out, n, "%.1f GB", b / 1073741824.0);
  else if (b >= 1048576ULL) snprintf(out, n, "%.1f MB", b / 1048576.0);
  else snprintf(out, n, "%lu KB", (unsigned long)((b + 1023) / 1024));
}

// Fresh mount, then write 64 KB, read it back, compare, delete. Times both directions.
void sdSelfTest() {
  tft.waitDMA(); tft.endWrite();
  showWdgStatusScreen("Testing card...", "Mounting", "", -1, 0, "STORAGE");
  SD.end(); sdReady = false; sdMaxHz = 16000000;
  if (!tryMountSd()) { sdTestText = "FAIL: no card (FAT32, 32 GB max)"; sdTestCol = C_BAD; return; }
  const char* path = "/skirf_cardtest.bin";
  const int CH = 512, N = 128;                      // 64 KB
  static uint8_t buf[512];
  showWdgStatusScreen("Testing card...", "Writing 64 KB", "", 1, 3, "STORAGE");
  tft.waitDMA(); tft.endWrite();
  unsigned long t0 = millis();
  File f = SD.open(path, FILE_WRITE);
  bool ok = (bool)f;
  for (int i = 0; ok && i < N; i++) {
    for (int k = 0; k < CH; k++) buf[k] = (uint8_t)(i * 31 + k * 7);
    ok = f.write(buf, CH) == (size_t)CH;
  }
  if (f) f.close();
  unsigned long tw = millis() - t0;
  if (!ok) { SD.remove(path); sdTestText = "FAIL: write error"; sdTestCol = C_BAD; return; }
  showWdgStatusScreen("Testing card...", "Reading back", "", 2, 3, "STORAGE");
  tft.waitDMA(); tft.endWrite();
  t0 = millis();
  f = SD.open(path, FILE_READ);
  ok = (bool)f && f.size() == (size_t)(CH * N);
  for (int i = 0; ok && i < N; i++) {
    if (f.read(buf, CH) != CH) { ok = false; break; }
    for (int k = 0; k < CH; k++) if (buf[k] != (uint8_t)(i * 31 + k * 7)) { ok = false; break; }
  }
  if (f) f.close();
  unsigned long tr = millis() - t0;
  SD.remove(path);
  if (!ok) { sdTestText = "FAIL: read-back mismatch"; sdTestCol = C_BAD; return; }
  // Phase 2: the way a run writes - Wi-Fi and Bluetooth on, file kept open, rows from the
  // PSRAM buffer through the on-chip bounce buffer, flushed after each batch.
  showWdgStatusScreen("Testing card...", "With Wi-Fi + Bluetooth on", "", 3, 4, "STORAGE");
  WiFi.mode(WIFI_STA);
  if (huntC6.present()) huntC6.setBle(true, false);
  else if (pBLEScan == nullptr) { BLEDevice::init(""); pBLEScan = BLEDevice::getScan(); }
  delay(300);
  unsigned ramRun = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
  wdLogBufInit();
  String keepName = wardriveFile;
  wardriveFile = "/skirf_runtest.csv";
  bool ok2 = wdLogOpenFile(FILE_WRITE);
  const char* row = "AA:BB:CC:DD:EE:FF,TestNetwork,[WPA2-PSK-CCMP][ESS],2026-10-20 12:00:00,6,2437,-70,30.000000,-97.000000,150.0,4.0,,,WIFI\n";
  size_t rl = strlen(row);
  for (int batch = 0; ok2 && batch < 8; batch++) {
    size_t n = 0;
    while (n + rl < 8192) { memcpy(wdLogBuf + n, row, rl); n += rl; }
    tft.waitDMA(); tft.endWrite();
    ok2 = wdLogWriteChunked((const uint8_t*)wdLogBuf, n) == n;
    wdLogFile.flush();
  }
  if (wdLogOpen) { wdLogFile.close(); wdLogOpen = false; }
  SD.remove(wardriveFile.c_str());
  wardriveFile = keepName;
  WiFi.mode(WIFI_OFF);
  bleShutdown();
  char s[72];
  if (!ok2) {
    snprintf(s, sizeof(s), "FAIL with radios on (errno %d, %u KB RAM)", wdLogLastErrno, ramRun);
    sdTestText = s; sdTestCol = C_BAD; openLogFS(); return;
  }
  snprintf(s, sizeof(s), "PASS %lu/%lu KB/s, radios-on OK", 64000UL / max(1UL, tw), 64000UL / max(1UL, tr));
  sdTestText = s; sdTestCol = C_OK;
  openLogFS();
}

void saveLogStoreMode() {
  Preferences p;
  if (p.begin("skirfst", false)) { p.putUChar("mode", logStoreMode); p.end(); }
}
// No saved choice (first start, or after flashing, which clears it): with a card fitted the
// default is Card only, so logs never end up in the board's flash without being asked to.
void loadLogStoreMode() {
  Preferences p;
  bool have = false;
  if (p.begin("skirfst", true)) { have = p.isKey("mode"); logStoreMode = p.getUChar("mode", 0); p.end(); }
  if (!have) logStoreMode = tryMountSd() ? 1 : 0;
  if (logStoreMode > 2) logStoreMode = 0;
}

void storageGeom(StorageGeom &G) {
  int W = tft.width(), H = tft.height();
  if (W > H) {   // landscape: status on the left, choices and actions on the right
    int lw = 150, rx = 8 + lw + 8, rw = W - rx - 8;
    G.card = { 8, 52, lw, 62 };
    G.flash = { 8, 120, lw, 44 };
    G.hintCx = 8 + lw / 2; G.hintY = 172;
    G.modeLabelX = rx + 4; G.modeLabelY = 50;
    for (int i = 0; i < 3; i++) G.mode[i] = { rx, 66 + i * 30, rw, 26 };
    G.test = { rx, 162, rw, 28 };
    G.move = { rx, 196, rw, 28 };
    return;
  }
  int cw = W - 16, gap = 6, bh = 32;
  G.card = { 8, 52, cw, 58 };
  G.flash = { 8, 116, cw, 44 };
  G.modeLabelX = 12; G.modeLabelY = 168;
  int bw = (cw - 2 * gap) / 3;
  for (int i = 0; i < 3; i++) G.mode[i] = { 8 + i * (bw + gap), 184, bw, bh };
  G.hintCx = W / 2; G.hintY = 220;
  int hw = (cw - gap) / 2;
  G.test = { 8, 238, hw, bh }; G.move = { 8 + hw + gap, 238, hw, bh };
}

void drawStorageScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("STORAGE");
  StorageGeom G; storageGeom(G);
  uint16_t f = uiCardFill();
  char a[16], b[16], line[64];
  // microSD card
  tft.fillRoundRect(G.card.x, G.card.y, G.card.w, G.card.h, 10, f);
  tft.waitDMA(); tft.endWrite();
  bool sdOk = (logStoreMode == 2) ? (sdReady || tryMountSd()) : sdReady;
  tft.fillCircle(G.card.x + 14, G.card.y + 14, 5, sdOk ? C_OK : C_BAD);
  tft.setFont(F_M); tft.setTextDatum(ML_DATUM); tft.setTextColor(UI_TEXT, f);
  tft.drawString("microSD card", G.card.x + 26, G.card.y + 14);
  tft.setFont(F_XS); tft.setTextColor(UI_MUTE, f);
  if (sdOk) {
    fmtBytes(SD.usedBytes(), a, sizeof(a)); fmtBytes(SD.totalBytes(), b, sizeof(b));
    if (G.card.w < 200) snprintf(line, sizeof(line), "%s of %s", a, b);
    else snprintf(line, sizeof(line), "%s of %s - %.0f MHz", a, b, sdHzNow / 1000000.0);
  } else snprintf(line, sizeof(line), "Not found or not working");
  tft.drawString(line, G.card.x + 12, G.card.y + 32);
  {
    tft.setTextColor(sdTestCol ? sdTestCol : UI_DIM, f);
    String tt = sdTestText; while (tt.length() > 4 && tft.textWidth(tt) > G.card.w - 20) tt.remove(tt.length() - 1);
    tft.drawString(tt.c_str(), G.card.x + 12, G.card.y + 47);
  }
  // board flash
  uint32_t fb = 0; int fn = countFlashLogs(fb);
  tft.fillRoundRect(G.flash.x, G.flash.y, G.flash.w, G.flash.h, 10, f);
  tft.setFont(F_M); tft.setTextDatum(ML_DATUM); tft.setTextColor(UI_TEXT, f);
  tft.drawString("Board flash", G.flash.x + 12, G.flash.y + 14);
  fmtBytes(LittleFS.usedBytes(), a, sizeof(a)); fmtBytes(LittleFS.totalBytes(), b, sizeof(b));
  if (G.flash.w < 200) snprintf(line, sizeof(line), "%d log%s - %s used", fn, fn == 1 ? "" : "s", a);
  else snprintf(line, sizeof(line), "%d log%s - %s of %s", fn, fn == 1 ? "" : "s", a, b);
  tft.setFont(F_XS); tft.setTextColor(fn ? C_WARN : UI_MUTE, f);
  tft.drawString(line, G.flash.x + 12, G.flash.y + 32);
  // save logs to
  tft.setTextDatum(BL_DATUM); tft.setTextColor(UI_DIM, TFT_BLACK);
  tft.drawString("SAVE LOGS TO", G.modeLabelX, G.modeLabelY + 12);
  static const char* labs[3] = { "AUTO", "CARD", "FLASH" };
  for (int i = 0; i < 3; i++) drawThemedButton(G.mode[i].x, G.mode[i].y, G.mode[i].w, G.mode[i].h, labs[i], logStoreMode == i ? C_GREEN : getBtnFill(), TFT_WHITE);
  static const char* hints[3] = { "Card, flash if it fails", "Card only - never flash", "Board flash only" };
  tft.setFont(F_XS); tft.setTextDatum(TC_DATUM); tft.setTextColor(UI_MUTE, TFT_BLACK);
  if (wdLogSummary.length()) {   // after a run: its result replaces the mode hint
    String s = "Last run: " + wdLogSummary;
    s.replace(" saved to ", " on "); s.replace("Log NOT saved - check the card", "NOT saved");
    if (wdLogWriteFails) s += " - " + wdLogLastErr;
    int lw = tft.width() > tft.height() ? 150 : tft.width() - 16;
    while (s.length() > 4 && tft.textWidth(s) > lw) s.remove(s.length() - 1);
    tft.setTextColor(wdLogSummaryCol, TFT_BLACK);
    tft.drawString(s.c_str(), G.hintCx, G.hintY);
  } else tft.drawString(hints[logStoreMode], G.hintCx, G.hintY);
  drawThemedButton(G.test.x, G.test.y, G.test.w, G.test.h, "TEST CARD", getBtnFill(), TFT_WHITE);
  drawThemedButton(G.move.x, G.move.y, G.move.w, G.move.h, "MOVE TO CARD", getBtnFill(), fn ? TFT_WHITE : UI_DIM);
  uiResetFont();
  drawBackButton("BACK");
}

// Compare one flash log with its card copy byte for byte.
bool sameOnCard(const String &name) {
  String path = "/" + name;
  File a = LittleFS.open(path, FILE_READ);
  File b = SD.open(path, FILE_READ);
  if (!b) {
    String alt = "/" + name.substring(0, name.length() - 4) + "_flash.csv";
    b = SD.open(alt, FILE_READ);
  }
  bool same = a && b && a.size() == b.size();
  static uint8_t bufA[256];
  static uint8_t bufB[256];
  while (same && a.available()) {
    int r1 = a.read(bufA, sizeof(bufA));
    if (r1 <= 0) { same = false; break; }
    int r2 = b.read(bufB, r1);
    if (r2 != r1 || memcmp(bufA, bufB, r1) != 0) same = false;
  }
  if (a) a.close();
  if (b) b.close();
  return same;
}

// After a fresh card mount: delete each flash log whose card copy is identical.
void verifyAndRemoveFlashCopies(int &moved, int &bad, String &why) {
  static String nm[16];
  int k = 0;
  File root = LittleFS.open("/");
  if (root) {
    File f = root.openNextFile();
    while (f && k < 16) {
      String s = f.name();
      if (s.startsWith("/")) s = s.substring(1);
      if (!f.isDirectory() && isCsvName(s)) nm[k++] = s;
      f = root.openNextFile();
    }
    root.close();
  }
  for (int i = 0; i < k; i++) {
    if (sameOnCard(nm[i])) {
      LittleFS.remove("/" + nm[i]);
      moved++;
    } else {
      bad++;
      if (!why.length()) why = "card copy missing or different";
    }
  }
}

static bool inRect(const Rect &r, int x, int y) { return x >= r.x - 3 && x <= r.x + r.w + 3 && y >= r.y - 3 && y <= r.y + r.h + 3; }

void storageTouch(int tx, int ty) {
  int h = tft.height();
  StorageGeom G; storageGeom(G);
  if (tx >= 5 && tx <= 95 && ty >= h - 40 && ty <= h - 5) {
    currentScreen = SETTINGS_SCREEN; drawSettingsScreen(); beep(1, 60); return;
  }
  for (int i = 0; i < 3; i++) if (inRect(G.mode[i], tx, ty)) {
    if (logStoreMode != i) { logStoreMode = i; saveLogStoreMode(); openLogFS(); }
    beep(1, 25); drawStorageScreen(); return;
  }
  if (inRect(G.test, tx, ty)) { beep(1, 25); sdSelfTest(); beep(sdTestCol == C_OK ? 2 : 1, 60); drawStorageScreen(); return; }
  if (inRect(G.move, tx, ty)) {
    uint32_t fb; int fn = countFlashLogs(fb);
    if (!fn) { showWdgStatusScreen("Nothing to move", "No logs in the board's flash", "", -1, 0, "STORAGE"); delay(1500); drawStorageScreen(); return; }
    beep(1, 25);
    showWdgStatusScreen("Moving logs...", "Copying to the card", "", -1, 0, "STORAGE");
    SD.end(); sdReady = false; sdMaxHz = 16000000;
    if (!tryMountSd()) { showWdgStatusScreen("No card", "The card did not mount", "Logs stay in flash", -1, 0, "STORAGE"); delay(2200); drawStorageScreen(); return; }
    migrateFlashLogs(true);                                    // copy (keeps flash copies)
    // fresh mount, then compare every byte before deleting a flash copy
    showWdgStatusScreen("Moving logs...", "Checking the copies", "", -1, 0, "STORAGE");
    SD.end(); sdReady = false; delay(50);
    int moved = 0, bad = 0; String why = "";
    if (!tryMountSd()) { bad = fn; why = "card did not re-mount"; }
    else verifyAndRemoveFlashCopies(moved, bad, why);
    if (logStoreMode != 2) openLogFS();
    char r1[40]; snprintf(r1, sizeof(r1), "%d moved, %d kept in flash", moved, bad);
    showWdgStatusScreen(bad ? "Some logs stayed" : "Done", r1, bad ? why.c_str() : "All logs are on the card", -1, 0, "STORAGE");
    Serial.printf("Move to card: %s %s\n", r1, why.c_str());
    delay(bad ? 4000 : 1800);
    drawStorageScreen();
  }
}

// ================= Tab5: the C6 radio's ESP-Hosted firmware =================
// The P4 talks to the C6 through ESP-Hosted. This build's host side is ESP-Hosted 2.12.13
// (esp32 3.3.12); M5Stack ships the C6 with an older version. A mismatch is a known cause of
// flaky Wi-Fi, such as the portal hotspot dropping phones. Espressif publishes the matching
// C6 image, so the Tab5 can update its C6 over the home Wi-Fi (Settings > C6 radio).
#include "esp32-hal-hosted.h"
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
uint32_t c6Host[3] = {0, 0, 0}, c6Slave[3] = {0, 0, 0};
int c6FwState = -1;           // -1 unknown, 0 matches, 1 C6 older (update), 2 C6 newer

void c6FwRefresh() {
  if (!hostedIsInitialized()) return;
  hostedGetHostVersion(&c6Host[0], &c6Host[1], &c6Host[2]);
  bool upd = hostedHasUpdate();            // also reads the C6's version
  hostedGetSlaveVersion(&c6Slave[0], &c6Slave[1], &c6Slave[2]);
  uint32_t h = (c6Host[0] << 16) | (c6Host[1] << 8) | c6Host[2];
  uint32_t sv = (c6Slave[0] << 16) | (c6Slave[1] << 8) | c6Slave[2];
  c6FwState = sv == 0 ? -1 : (upd ? 1 : (sv > h ? 2 : 0));
  Serial.printf("C6 radio firmware %lu.%lu.%lu, host %lu.%lu.%lu: %s\n",
                (unsigned long)c6Slave[0], (unsigned long)c6Slave[1], (unsigned long)c6Slave[2],
                (unsigned long)c6Host[0], (unsigned long)c6Host[1], (unsigned long)c6Host[2],
                c6FwState == 0 ? "match" : (c6FwState == 1 ? "C6 is OLDER: update it in Settings > C6 radio" : (c6FwState == 2 ? "C6 is newer" : "unknown")));
}
void c6FwLabel(char* out, size_t n) {
  if (huntC6.present()) { snprintf(out, n, "HUNTR fw%u", (unsigned)huntC6.fw()); return; }
  if (c6FwState < 0) snprintf(out, n, "Check");
  else if (c6FwState == 1) snprintf(out, n, "Update");
  else snprintf(out, n, "%lu.%lu.%lu", (unsigned long)c6Slave[0], (unsigned long)c6Slave[1], (unsigned long)c6Slave[2]);
}

// A tap (or the timeout) closes the message; waits for the finger to lift.
void c6WaitTap(unsigned long ms) {
  int x, y;
  unsigned long t = millis();
  while (getTouchMapped(x, y) && millis() - t < 1500) delay(20);
  t = millis();
  while (!getTouchMapped(x, y) && millis() - t < ms) delay(20);
  t = millis();
  while (getTouchMapped(x, y) && millis() - t < 1500) delay(20);
  touchIgnoreUntilUp = true;
}

// An ESP-Hosted C6 image on the SD card: /esp32c6-vX.Y.Z.bin (the version this build wants
// first), /esp32c6.bin, or any /esp32c6*.bin in the root folder.
String c6FindSdImage() {
  if (!sdReady) return "";
  char want[40];
  snprintf(want, sizeof(want), "/esp32c6-v%lu.%lu.%lu.bin", (unsigned long)c6Host[0], (unsigned long)c6Host[1], (unsigned long)c6Host[2]);
  if (SD.exists(want)) return String(want);
  if (SD.exists("/esp32c6.bin")) return String("/esp32c6.bin");
  File root = SD.open("/");
  if (!root) return "";
  String found = "";
  for (File f = root.openNextFile(); f && !found.length(); f = root.openNextFile()) {
    String n = f.name();
    if (n.startsWith("/")) n = n.substring(1);
    String l = n; l.toLowerCase();
    if (!f.isDirectory() && l.startsWith("esp32c6") && l.endsWith(".bin")) found = "/" + n;
    f.close();
  }
  root.close();
  return found;
}

// Flash the C6 from a file on the SD card. Returns false (with err set) if it did not finish.
bool c6UpdateFromSd(const String& path, const char* verLine, const char*& err) {
  File f = SD.open(path.c_str(), FILE_READ);
  if (!f) { err = "cannot open the file"; return false; }
  int total = (int)f.size();
  uint8_t hdr[16];
  if (total < 65536 || f.read(hdr, sizeof(hdr)) != (int)sizeof(hdr) || hdr[0] != 0xE9 || (hdr[12] | (hdr[13] << 8)) != 13) {
    f.close(); err = "not an ESP32-C6 image"; return false;   // chip id 13 = ESP32-C6
  }
  f.seek(0);
  if (!hostedBeginUpdate()) { f.close(); err = "C6 would not start the update"; return false; }
  uint8_t* buf = (uint8_t*)malloc(2048);
  if (!buf) { f.close(); err = "out of memory"; return false; }
  int left = total, lastPct = -1;
  err = "write failed";
  while (left > 0) {
    int rd = f.read(buf, min(2048, left));
    if (rd <= 0) { err = "read failed"; break; }
    if (!hostedWriteUpdate(buf, rd)) break;
    left -= rd;
    int pct = (int)((int64_t)(total - left) * 100 / total);
    if (pct != lastPct && pct % 5 == 0) { lastPct = pct; showWdgStatusScreen("Updating the C6 from SD", verLine, "Do not power off", pct, 100, "C6 RADIO"); }
  }
  free(buf);
  f.close();
  if (left != 0) return false;
  err = "finish failed";
  return hostedEndUpdate() && hostedActivateUpdate();
}

void runC6FirmwareScreen() {
  char a[48], b[48];
  if (huntC6.present()) {
    // HUNTR/SEEKR's radio firmware: the wardriver works with it (Bluetooth via its engine).
    // Updating to the stock image would remove HUNTR/SEEKR's RING button, so don't offer it here.
    snprintf(a, sizeof(a), "HUNTR/SEEKR radio fw %u, BLE %s", (unsigned)huntC6.fw(), huntC6.bleRunning() ? "on" : "idle");
    snprintf(b, sizeof(b), "%lu adverts, %lu dropped", (unsigned long)huntC6.records(), (unsigned long)huntC6.dropped());
    showWdgStatusScreen("C6: HUNTR/SEEKR firmware", a, b, -1, 0, "C6 RADIO");
    beep(1, 40);
    c6WaitTap(10000);
    return;
  }
  showWdgStatusScreen("Checking the C6 radio...", "", "", -1, 0, "C6 RADIO");
  if (!hostedIsInitialized()) { WiFi.mode(WIFI_STA); delay(300); }
  c6FwRefresh();
  snprintf(a, sizeof(a), "C6 %lu.%lu.%lu   needs %lu.%lu.%lu", (unsigned long)c6Slave[0], (unsigned long)c6Slave[1], (unsigned long)c6Slave[2],
           (unsigned long)c6Host[0], (unsigned long)c6Host[1], (unsigned long)c6Host[2]);
  if (c6FwState != 1) {
    showWdgStatusScreen(c6FwState == 0 ? "C6 firmware is up to date" : (c6FwState == 2 ? "C6 firmware is newer" : "Could not read the C6"),
                        a, c6FwState < 0 ? "Try again after a Wi-Fi scan" : "", -1, 0, "C6 RADIO");
    beep(1, 40);
    c6WaitTap(10000);
    return;
  }
  // An image on the SD card is used first: no internet needed
  String sdImg = c6FindSdImage();
  if (sdImg.length()) {
    Serial.printf("C6 radio: updating from SD %s\n", sdImg.c_str());
    showWdgStatusScreen("Updating the C6 from SD", a, sdImg.c_str(), 0, 100, "C6 RADIO");
    const char* e = "";
    if (c6UpdateFromSd(sdImg, a, e)) {
      showWdgStatusScreen("C6 radio updated", a, "Restarting...", 100, 100, "C6 RADIO");
      Serial.println("C6 radio updated from SD, restarting");
      beep(2, 60);
      delay(1500);
      ESP.restart();
    }
    snprintf(b, sizeof(b), "SD update failed: %s", e);
    Serial.printf("C6 radio %s\n", b);
    showWdgStatusScreen(b, a, sdImg.c_str(), -1, 0, "C6 RADIO");
    beep(1, 120);
    c6WaitTap(10000);
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    showWdgStatusScreen("Update needs the internet", a, "or esp32c6 .bin on the SD card", -1, 0, "C6 RADIO");
    delay(1500);
    showWdgStatusScreen("Update needs the internet", a, "Joining home Wi-Fi...", -1, 0, "C6 RADIO");
    if (homeSSID.length() == 0 || !tryConnectHomeWifi(15000)) {
      showWdgStatusScreen("No internet Wi-Fi", a, "Set home Wi-Fi, or put the C6 .bin on SD", -1, 0, "C6 RADIO");
      beep(1, 80);
      c6WaitTap(10000);
      return;
    }
  }
  showWdgStatusScreen("Downloading C6 firmware", a, "Do not power off", 0, 100, "C6 RADIO");
  bool ok = false;
  const char* err = "download failed";
  NetworkClientSecure* cl = new NetworkClientSecure();
  if (cl) {
    cl->setInsecure();
    HTTPClient http;
    if (http.begin(*cl, hostedGetUpdateURL())) {
      int code = http.GET();
      int total = http.getSize();
      if (code == HTTP_CODE_OK && total > 0 && hostedBeginUpdate()) {
        uint8_t* buf = (uint8_t*)malloc(2048);
        NetworkClient* st = http.getStreamPtr();
        int left = total, lastPct = -1;
        unsigned long lastData = millis();
        err = "write failed";
        while (buf && left > 0 && http.connected() && millis() - lastData < 15000) {
          size_t avail = st->available();
          if (!avail) { delay(2); continue; }
          int rd = st->readBytes(buf, min((int)avail, min(2048, left)));
          if (rd <= 0) continue;
          lastData = millis();
          if (!hostedWriteUpdate(buf, rd)) break;
          left -= rd;
          int pct = (int)((int64_t)(total - left) * 100 / total);
          if (pct != lastPct && pct % 5 == 0) { lastPct = pct; showWdgStatusScreen("Updating the C6 radio", a, "Do not power off", pct, 100, "C6 RADIO"); }
        }
        if (buf) free(buf);
        if (left == 0) {
          err = "finish failed";
          ok = hostedEndUpdate() && hostedActivateUpdate();
        } else if (left > 0) err = "download stopped";
      } else if (code != HTTP_CODE_OK) {
        static char e[24]; snprintf(e, sizeof(e), "HTTP %d", code); err = e;
      }
      http.end();
    }
    delete cl;
  }
  if (ok) {
    showWdgStatusScreen("C6 radio updated", a, "Restarting...", 100, 100, "C6 RADIO");
    Serial.println("C6 radio updated, restarting");
    beep(2, 60);
    delay(1500);
    ESP.restart();
  }
  snprintf(b, sizeof(b), "Update failed: %s", err);
  Serial.printf("C6 radio %s\n", b);
  showWdgStatusScreen(b, a, "The C6 keeps its old firmware", -1, 0, "C6 RADIO");
  beep(1, 120);
  c6WaitTap(10000);
}

// ================= Tab5: Power (Settings > Power) =================
// 20 Reboot: a plain reset (under Launcher, the bootloader then starts whatever Launcher chose)
// 21 Restart app: reset straight back into this wardriver, even under Launcher
// 22 Return to Launcher: bmorcelli's Launcher, if it is installed (its factory slot)
// 23 Power off: the Tab5's power-off pulse; the power button turns it on again (on USB power
//    the board may stay on)
#include <esp_ota_ops.h>
const esp_partition_t* launcherPartition() {
  const esp_partition_t* t = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_TEST, nullptr);
  if (t) return t;
  const esp_partition_t* run = esp_ota_get_running_partition();
  const esp_partition_t* f = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
  if (f && run && run != f && run->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN && run->subtype <= ESP_PARTITION_SUBTYPE_APP_OTA_MAX) {
    esp_app_desc_t d;
    if (esp_ota_get_partition_description(f, &d) == ESP_OK) return f;
  }
  return nullptr;
}

// Two big buttons: CANCEL and the action. Returns true only for a tap on the action.
bool powerConfirm(const char* action, const char* line1, const char* line2) {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("POWER");
  int w = tft.width(), h = tft.height();
  tft.setTextDatum(MC_DATUM);
  tft.setFont(F_L);
  tft.setTextColor(UI_TEXT, TFT_BLACK);
  tft.drawString(action, w / 2, h / 2 - 34);
  tft.setFont(F_S);
  tft.setTextColor(UI_MUTE, TFT_BLACK);
  tft.drawString(line1, w / 2, h / 2 - 8);
  tft.drawString(line2, w / 2, h / 2 + 10);
  int bw = (w - 36) / 2, bh = 44, by = h - bh - 10;
  Rect cancel = { 12, by, bw, bh }, go = { 24 + bw, by, bw, bh };
  drawThemedButton(cancel.x, cancel.y, cancel.w, cancel.h, "CANCEL", getBtnFill(), TFT_WHITE);
  drawThemedButton(go.x, go.y, go.w, go.h, action, C_RED, TFT_WHITE);
  int x, y;
  unsigned long t = millis();
  while (getTouchMapped(x, y) && millis() - t < 1500) delay(20);   // finger still down from Settings
  t = millis();
  while (millis() - t < 15000) {
    if (getTouchMapped(x, y)) {
      bool yes = inRect(go, x, y), no = inRect(cancel, x, y);
      if (yes || no) {
        while (getTouchMapped(x, y)) delay(20);
        touchIgnoreUntilUp = true;
        beep(1, 30);
        return yes;
      }
    }
    delay(20);
  }
  touchIgnoreUntilUp = true;
  return false;
}

// Close the run's log, the hotspot and the radios before going down.
void powerPrepare(const char* msg) {
  if (wardriveActive) stopWardriving();
  if (apActive) stopPortalAP();
  showWdgStatusScreen(msg, wardriveFile.length() ? "Log saved" : "", "", -1, 0, "POWER");
  Serial.printf("Power: %s\n", msg);
  Serial.flush();
  delay(400);
}

#if SKIRF_TAB5_5GHZ
// ================= Tab5: Settings > C5 radio =================
// Live link status for the ESP32-C5 on M5-Bus G47/G48, refreshed twice a second.
// A tap anywhere closes it.
static void c5Row(int& y, const char* label, const char* value, uint16_t col) {
  tft.setFont(F_S);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(UI_MUTE, TFT_BLACK);
  tft.drawString(label, 14, y);
  tft.fillRect(tft.width() / 2 - 10, y - 9, tft.width() / 2, 18, TFT_BLACK);
  tft.setTextDatum(MR_DATUM);
  tft.setTextColor(col, TFT_BLACK);
  tft.drawString(value, tft.width() - 14, y);
  y += 18;
}

static void c5StatusPaint(bool full) {
  int w = tft.width(), h = tft.height();
  if (full) {
    lanesStop();
    tft.fillScreen(TFT_BLACK);
    drawTitleBar("C5 RADIO");
    tft.setFont(F_XS);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(UI_DIM, TFT_BLACK);
    tft.drawString("TAP TO CLOSE", w / 2, h - 10);
  }
  char b[48];
  int y = 46;
  bool up = c5.linked();
  const char* st = up ? "LINKED" : (c5.everLinked() ? "LOST" : "NOT FOUND");
  c5Row(y, "Status", st, up ? C_OK : C_BAD);
  snprintf(b, sizeof(b), "%s", up || c5.everLinked() ? c5.fw() : "--");
  c5Row(y, "C5 firmware", b, UI_TEXT);
  snprintf(b, sizeof(b), "%s", c5.mac()[0] ? c5.mac() : "--");
  c5Row(y, "C5 MAC", b, UI_TEXT);
  snprintf(b, sizeof(b), "RX G%d  TX G%d", c5.rxPin(), c5.txPin());
  c5Row(y, "Tab5 pins now", b, UI_TEXT);
  snprintf(b, sizeof(b), "%lu", (unsigned long)c5.rxBytes());
  c5Row(y, "Bytes from C5", b, c5.rxBytes() ? UI_TEXT : C_BAD);
  snprintf(b, sizeof(b), "%lu", (unsigned long)c5.badLines());
  c5Row(y, "Garbled lines", b, c5.badLines() ? C_WARN : UI_TEXT);
  snprintf(b, sizeof(b), "%lu  (last %lu APs)", (unsigned long)c5.sweeps(), (unsigned long)c5.lastCount());
  c5Row(y, "Sweeps", b, UI_TEXT);
  snprintf(b, sizeof(b), "%lu", (unsigned long)c5.brownouts());
  c5Row(y, "Brownouts", b, c5.brownouts() ? C_WARN : UI_TEXT);
  snprintf(b, sizeof(b), "%s", c5.lastErr()[0] ? c5.lastErr() : "--");
  c5Row(y, "Last error", b, c5.lastErr()[0] ? C_WARN : UI_TEXT);

  // one-line diagnosis
  const char* hint;
  if (up) hint = c5.brownouts() ? "Linked, but it browned out: check power" : "All good";
  else if (c5.rxBytes() == 0) hint = "Nothing arriving: GND, power, C5 firmware, G48 wire";
  else if (c5.everLinked()) hint = "Was linked, now silent: power dip or G47 wire";
  else hint = "Data but no answer: wrong C5 firmware or loose wire";
  tft.fillRect(0, y + 2, w, 18, TFT_BLACK);
  tft.setFont(F_XS);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(up && !c5.brownouts() ? C_OK : C_WARN, TFT_BLACK);
  tft.drawString(hint, w / 2, y + 10);
}

void runC5StatusScreen() {
  c5StatusPaint(true);
  int x, y;
  unsigned long t = millis();
  while (getTouchMapped(x, y) && millis() - t < 1500) delay(20);   // finger still down from Settings
  unsigned long last = millis();
  while (true) {
    if (getTouchMapped(x, y)) break;
    if (millis() - last > 500) { last = millis(); c5StatusPaint(false); }
    delay(20);
  }
  while (getTouchMapped(x, y)) delay(20);
  touchIgnoreUntilUp = true;
}
#endif

void runPowerAction(int i) {
  touchIgnoreUntilUp = true;
  if (i == 22 && !launcherPartition()) {
    showWdgStatusScreen("Launcher is not installed", "This wardriver was flashed on its own,", "so there is nothing to return to", -1, 0, "POWER");
    beep(1, 80);
    c6WaitTap(6000);
    drawSettingsScreen();
    return;
  }
  const char* rec = wardriveActive ? "The run stops and its log is saved" : "";
  bool ok = false;
  if (i == 20) ok = powerConfirm("REBOOT", "Restart the Tab5", rec);
  else if (i == 21) ok = powerConfirm("RESTART APP", "Start the wardriver again", rec);
  else if (i == 22) ok = powerConfirm("LAUNCHER", "Leave the wardriver for Launcher", rec);
  else if (i == 23) ok = powerConfirm("POWER OFF", "Press the power button to turn it on", wardriveActive ? rec : "On USB power it may stay on");
  if (!ok) { currentScreen = SETTINGS_SCREEN; drawSettingsScreen(); return; }

  if (i == 20) {
    powerPrepare("Rebooting...");
    esp_restart();
  } else if (i == 21) {
    powerPrepare("Restarting the wardriver...");
    const esp_partition_t* p = esp_ota_get_running_partition();
    if (p && p->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN && p->subtype <= ESP_PARTITION_SUBTYPE_APP_OTA_MAX)
      esp_ota_set_boot_partition(p);   // under Launcher: come back here, not to Launcher
    esp_restart();
  } else if (i == 22) {
    powerPrepare("Returning to Launcher...");
    const esp_partition_t* l = launcherPartition();
    if (l && l->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) {
      esp_ota_set_boot_partition(l);
      esp_restart();
    }
    esp_sleep_enable_timer_wakeup(150000);   // test-slot Launcher takes over on the wake
    esp_deep_sleep_start();
  } else if (i == 23) {
    powerPrepare("Powering off...");
    tft.setBrightness(0);
    delay(50);
    M5.Power.powerOff();
    // Still running: on USB power the Tab5 cannot switch itself off
    tft.setBrightness(brightness);
    showWdgStatusScreen("Still on: USB power", "Unplug USB and hold the power button,", "or use Reboot", -1, 0, "POWER");
    c6WaitTap(8000);
    currentScreen = SETTINGS_SCREEN;
    drawSettingsScreen();
  }
}

// ================= SETTINGS: grouped list, drag to scroll =================
// Each row maps to an action index understood by activateSettingsItem():
// 0 bright 1 theme 2 orientation 3 portal 4 logs 5 wifi 6 about 7 gps pins 8 C6 radio (Tab5) 9 stats 10 pro
static const SetRow SET_ROWS[] = {
  { "Display", -1, -1 },
  { "Brightness", 0, ICON_BRIGHTNESS }, { "Theme", 1, ICON_PALETTE }, { "Orientation", 2, ICON_ROTATE },
  { "Connections", -1, -1 },
  { "Wi-Fi", 5, ICON_WIFI }, { "Web portal", 3, ICON_PORTAL }, { "Cluster role", 12, ICON_RADAR }, { "GPS pins", 7, ICON_PIN }, { "C6 radio", 8, ICON_CHIP },
#if SKIRF_TAB5_5GHZ
  { "C5 radio (5 GHz)", 24, ICON_WIFI },
#endif
  { "Your data", -1, -1 },
  { "Logs", 4, ICON_FOLDER }, { "Storage", 11, ICON_FOLDER }, { "WDGWars stats", 9, ICON_TROPHY },
  { "Advanced", -1, -1 },
  { "Pro mode", 10, ICON_SHIELD }, { "About & safety", 6, ICON_ALERT },
  { "Power", -1, -1 },
  { "Reboot", 20, ICON_REFRESH }, { "Restart app", 21, ICON_PLAY }, { "Return to Launcher", 22, ICON_BACK }, { "Power off", 23, ICON_STOP },
};
static const int SET_ROW_N = sizeof(SET_ROWS) / sizeof(SET_ROWS[0]);
static const int SET_HDR_H = 24, SET_ITEM_H = 40;

int setRowH(int i) { return SET_ROWS[i].action < 0 ? SET_HDR_H : SET_ITEM_H; }
void settingsViewport(int &top, int &bot) { top = 50; bot = tft.height() - 46; }
int settingsContentH() { int t = 0; for (int i = 0; i < SET_ROW_N; i++) t += setRowH(i); return t + 6; }
int settingsMaxScroll() { int top, bot; settingsViewport(top, bot); return max(0, settingsContentH() - (bot - top)); }

void settingsValue(int action, char* out, size_t n) {
  out[0] = 0;
  switch (action) {
    case 0: snprintf(out, n, "%d%%", (brightness * 100 + 127) / 255); break;
    case 1: {
      const char* nm = wdgwTheme ? "WDGW" : "Solid";
      if (!wdgwTheme) {
        for (int i = 0; i < 8; i++) if (colorOptions[i] == accentColor) nm = colorNames[i];
      }
      if (hudTheme) nm = studioName();
      snprintf(out, n, "%s", nm);
      break;
    }
    case 2: { const char* o[4] = { "Portrait", "Landscape", "Portrait 180", "Landscape 270" }; snprintf(out, n, "%s", o[preferredRotation & 3]); break; }
    case 3: snprintf(out, n, "192.168.4.1"); break;
    case 4: snprintf(out, n, "%s", sdReady ? "SD card" : "Flash"); break;
    case 5: snprintf(out, n, "%s", WiFi.status() == WL_CONNECTED ? "Connected" : (homeSSID.length() ? homeSSID.c_str() : "Not set")); break;
    case 7: snprintf(out, n, "%d / %d", gpsRxPin, gpsTxPin); break;
    case 8: c6FwLabel(out, n); break;
#if SKIRF_TAB5_5GHZ
    case 24: snprintf(out, n, "%s", c5.linked() ? "Linked" : (c5.everLinked() ? "Lost" : "No C5")); break;
#endif
    case 22: snprintf(out, n, "%s", launcherPartition() ? "" : "Not installed"); break;
    case 11: snprintf(out, n, "%s", logStoreMode == 1 ? "Card" : (logStoreMode == 2 ? "Flash" : "Auto")); break;
    case 10: snprintf(out, n, "%s", proMode ? "On" : "Off"); break;
    default: break;
  }
}

void settingsDrawList() {
  if (tft.isWide()) { settingsDrawGrid(); return; }
  int top, bot;
  settingsViewport(top, bot);
  int w = tft.width();
  int maxS = settingsMaxScroll();
  settingsScroll = constrain(settingsScroll, 0, maxS);
  tapZone(0, top, w, bot - top);
  paintRegion(0, top, w, bot - top, [&](SkiGfx &g, int bx, int by) {
    int y = by - settingsScroll + 2;
    uint16_t acc = getAccent();
    for (int i = 0; i < SET_ROW_N; i++) {
      const SetRow &r = SET_ROWS[i];
      int rh = setRowH(i);
      if (y + rh < by || y > by + (bot - top)) { y += rh; continue; }
      if (r.action < 0) {
        g.setFont(F_XS);
        g.setTextDatum(BL_DATUM);
        g.setTextColor(UI_DIM, TFT_BLACK);
        g.drawString(r.label, bx + 16, y + rh - 5);
      } else {
        uint16_t f = uiCardFill();
        // rows in a section share one rounded surface
        bool first = (i == 0) || SET_ROWS[i - 1].action < 0;
        bool last = (i == SET_ROW_N - 1) || SET_ROWS[i + 1].action < 0;
        int x0 = bx + 10, ww = w - 26;
        g.fillRoundRect(x0, y, ww, rh, 10, f);
        if (!first) g.fillRect(x0, y, ww, 10, f);
        if (!last) g.fillRect(x0, y + rh - 10, ww, 10, f);
        if (!first) g.drawFastHLine(x0 + 36, y, ww - 46, UI_LINE);
        drawIconOn(g, r.icon, 14, x0 + 12, y + (rh - 14) / 2, acc, f);
        g.setFont(F_M);
        g.setTextDatum(ML_DATUM);
        g.setTextColor(r.action == 10 && proMode ? proCyan : UI_TEXT, f);
        g.drawString(r.label, x0 + 36, y + rh / 2 + 1);
        int labW = g.textWidth(r.label);
        char v[24];
        settingsValue(r.action, v, sizeof(v));
        g.setFont(F_XS);
        g.setTextDatum(MR_DATUM);
        g.setTextColor(UI_MUTE, f);
        String vs = v;
        int room = ww - 36 - labW - 34;
        if (g.textWidth(vs.c_str()) > room) vs = "";   // never show a clipped value
        if (vs.length()) g.drawString(vs.c_str(), x0 + ww - 22, y + rh / 2 + 1);
        int cx = x0 + ww - 14, cy = y + rh / 2;
        g.drawLine(cx, cy - 4, cx + 4, cy, UI_DIM);
        g.drawLine(cx + 4, cy, cx, cy + 4, UI_DIM);
      }
      y += rh;
    }
    // slim scroll indicator
    if (maxS > 0) {
      int vh = bot - top;
      int th = max(18, vh * vh / settingsContentH());
      int ty = by + (vh - th) * settingsScroll / maxS;
      g.fillRoundRect(bx + w - 6, by, 3, vh, 1, UI_CARD);
      g.fillRoundRect(bx + w - 6, ty, 3, th, 1, UI_MUTE);
    }
  });
}

// ---- Spectrum settings: a grid of tiles (full width, no scrolling) ----
static const char* setShort(int action, const char* label) {
  switch (action) {
    case 24: return "C5 radio";
    case 9: return "WDGW stats";
    case 6: return "About";
    case 22: return "Launcher";
    case 12: return "Cluster";
    default: return label;
  }
}
static int setGridCount() { int n = 0; for (int i = 0; i < SET_ROW_N; i++) if (SET_ROWS[i].action >= 0) n++; return n; }
static Rect setGridBack() {
  if (pageStyle() == 2) return ckOsbRect('b', 0);   // Cockpit: HOME is the first bottom edge button
  return { 8, 6, 84, 28 };
}
static Rect setGridTile(int k) {
  int W = tft.width(), H = tft.height(), cols = 5, gap = 6;
  int n = setGridCount(), rows = (n + cols - 1) / cols;
  int top = 44, tw = (W - 24 - gap * (cols - 1)) / cols, th = (H - top - 8 - gap * (rows - 1)) / rows;
  return { 12 + (k % cols) * (tw + gap), top + (k / cols) * (th + gap), tw, th };
}
void settingsDrawGrid() {
  if (pageStyle() == 2) { ckSettingsDraw(); return; }
  uint16_t acc = getAccent();
  int k = 0;
  bool power = false;
  for (int i = 0; i < SET_ROW_N; i++) {
    const SetRow &row = SET_ROWS[i];
    if (row.action < 0) { power = !strcmp(row.label, "Power"); continue; }
    Rect t = setGridTile(k++);
    tapZone(t.x, t.y, t.w, t.h);
    paintRegion(t.x, t.y, t.w, t.h, [&](SkiGfx &g, int bx, int by) {
      uint16_t f = uiCardFill();
      uiCardOn(g, bx, by, t.w, t.h, UI_LINE, false, f);
      uint16_t ic = power ? C_WARN : (row.action == 10 && proMode ? proCyan : acc);
      if (pageStyle() == 3) {   // Race: numbered dash tiles with a status light
        char num[4];
        snprintf(num, sizeof(num), "%02d", k);
        g.setFont(F_M);
        g.setTextDatum(TL_DATUM);
        g.setTextColor(UI_MUTE, f);
        g.drawString(num, bx + 8, by + 4);
        g.fillCircle(bx + t.w - 11, by + 10, 3, ic);
        const char* nm = setShort(row.action, row.label);
        g.setFont(F_M);
        if (g.textWidth(nm) > t.w - 12) g.setFont(F_S);
        g.setTextDatum(BL_DATUM);
        g.setTextColor(UI_TEXT, f);
        g.drawString(nm, bx + 8, by + t.h - 12);
        char v[24];
        settingsValue(row.action, v, sizeof(v));
        String vs = v[0] ? String(v) : String("Open");
        g.setFont(F_XS);
        while (vs.length() > 3 && g.textWidth(vs.c_str()) > t.w - 12) vs = vs.substring(0, vs.length() - 3) + "..";
        g.setTextColor(UI_MUTE, f);
        g.drawString(vs.c_str(), bx + 8, by + t.h - 3);
        return;
      }
      // icon top-right, current value top-left, name along the bottom
      g.drawCircle(bx + t.w - 14, by + 13, 8, blend565(f, ic, 150));
      drawIconOn(g, row.icon, 10, bx + t.w - 19, by + 8, ic, f);
      char v[24];
      settingsValue(row.action, v, sizeof(v));
      String vs = v[0] ? String(v) : String("Open");
      g.setFont(F_XS);
      while (vs.length() > 3 && g.textWidth(vs.c_str()) > t.w - 34) vs = vs.substring(0, vs.length() - 3) + "..";
      g.setTextDatum(TL_DATUM);
      g.setTextColor(UI_MUTE, f);
      g.drawString(vs.c_str(), bx + 8, by + 6);
      const char* nm = setShort(row.action, row.label);
      g.setFont(F_S);
      if (g.textWidth(nm) > t.w - 12) g.setFont(F_XS);
      g.setTextDatum(BL_DATUM);
      g.setTextColor(UI_TEXT, f);
      g.drawString(nm, bx + 8, by + t.h - 5);
    });
  }
}
int settingsTileAt(int tx, int ty) {
  if (pageStyle() == 2) return ckSettingsHit(tx, ty);
  int k = 0;
  for (int i = 0; i < SET_ROW_N; i++) {
    if (SET_ROWS[i].action < 0) continue;
    Rect t = setGridTile(k++);
    if (tx >= t.x - 3 && tx <= t.x + t.w + 3 && ty >= t.y - 3 && ty <= t.y + t.h + 3) return SET_ROWS[i].action;
  }
  return -1;
}

int settingsRowAt(int ty) {
  int top, bot;
  settingsViewport(top, bot);
  if (ty < top || ty > bot) return -1;
  int y = top + 2 - settingsScroll;
  for (int i = 0; i < SET_ROW_N; i++) {
    int rh = setRowH(i);
    if (ty >= y && ty < y + rh) return SET_ROWS[i].action;
    y += rh;
  }
  return -1;
}

void drawSettingsScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);   // (Spectrum: goes full width, see pageClear)
  if (tft.isWide()) {
    paletteRefresh();
    if (pageStyle() == 2) { settingsDrawGrid(); return; }   // Cockpit: MENU page with edge buttons
    Rect b = setGridBack();
    drawThemedButton(b.x, b.y, b.w, b.h, "HOME", getBtnFill(), getTextAccent());
    tft.setFont(F_L);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(getAccent(), TFT_BLACK);
    tft.drawString(pageStyle() == 3 ? "Setup" : "Settings", b.x + b.w + 14, b.y + b.h / 2 + 1);
    tft.drawFastHLine(0, 38, tft.width(), UI_LINE);
    uiResetFont();
    settingsDrawGrid();
    return;
  }
  drawTitleBar("SETTINGS");
  settingsDrawList();
  drawBackButton("HOME");
  int w = tft.width();
  tft.setFont(F_XS);
  tft.setTextDatum(MR_DATUM);
  tft.setTextColor(UI_DIM, TFT_BLACK);
  tft.drawString("Drag to scroll", w - 14, tft.height() - 22);
  uiResetFont();
}

// Drag-to-scroll + tap-on-release handling for the settings list
void settingsTouch(bool touching, int tx, int ty) {
  static bool down = false, drag = false;
  static int y0 = 0, x0 = 0, s0 = 0;
  static unsigned long lastDraw = 0;
  if (touching && !down) { down = true; drag = false; x0 = tx; y0 = ty; s0 = settingsScroll; }
  if (touching && down) {
    int top, bot;
    settingsViewport(top, bot);
    int dy = ty - y0;
    if (!drag && !tft.isWide() && abs(dy) > 10 && y0 >= top && y0 <= bot) drag = true;
    if (drag) {
      int ns = constrain(s0 - dy, 0, settingsMaxScroll());
      if (ns != settingsScroll && millis() - lastDraw > 35) {
        settingsScroll = ns;
        settingsDrawList();
        lastDraw = millis();
      }
    }
    return;
  }
  if (!touching && down) {
    down = false;
    if (drag) return;
    int h = tft.height();
    lastTouchTime = millis();
    Rect gb = setGridBack();
    bool back = tft.isWide() ? (x0 >= gb.x - 6 && x0 <= gb.x + gb.w + 6 && y0 >= gb.y - 6 && y0 <= gb.y + gb.h + 6)
                             : (y0 >= h - 46 && x0 <= 110);
    if (back) {
      currentScreen = HOME_SCREEN;
      drawHomeScreen();
      beep(1, 40);
      touchIgnoreUntilUp = true;
      return;
    }
    int act = tft.isWide() ? settingsTileAt(x0, y0) : settingsRowAt(y0);
    if (act >= 0) {
      if (act == 4) filesReturnTo = SETTINGS_SCREEN;
      activateSettingsItem(act);
      touchIgnoreUntilUp = true;
    }
  }
}

void drawBrightnessScreen() {
  lanesStop();
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("BRIGHTNESS");
  int w = tft.width();
  int cardY, cardH, sliderY, presetY, presetH;
  brightGeom(cardY, cardH, sliderY, presetY, presetH);
  drawBrightnessValue();
  int sw = min(280, w - 40);
  drawSlider(20, sliderY, sw, 14, 12, 255, brightness, getAccent());
  // presets
  const char* lab[3] = { "NIGHT", "DAY", "MAX" };
  int gap = 6, pw = (w - 16 - 2 * gap) / 3;
  for (int i = 0; i < 3; i++) {
    bool on = abs(brightness - brightPresets[i]) < 8;
    drawThemedButton(8 + i * (pw + gap), presetY, pw, presetH, lab[i], on ? C_GREEN : getBtnFill(), TFT_WHITE);
  }
  tft.setFont(F_XS);
  tft.setTextDatum(MR_DATUM);
  tft.setTextColor(UI_DIM, TFT_BLACK);
  tft.drawString("Drag or tap a preset", w - 8, tft.height() - 22);
  uiResetFont();
  drawBackButton("BACK");
}

// CYD standard rotations: 0=0°, 1=90°, 2=180°, 3=270°
void orientationBtnGeom(int &btnW, int &btnH, int &gap, int &startY, int &col0, int &col1) {
  int w = tft.width();
  int h = tft.height();
  bool landscape = (w > h);
  btnW = landscape ? 130 : 100;
  btnH = landscape ? 36 : 40;
  gap = landscape ? 10 : 12;
  startY = landscape ? 58 : 70;
  col0 = (w / 2) - btnW - gap / 2;
  col1 = (w / 2) + gap / 2;
}

// ---------- Orientation ----------
void drawOrientationScreen() {
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("ORIENTATION");
  int w = tft.width();
  int h = tft.height();

  int btnW, btnH, gap, startY, col0, col1;
  orientationBtnGeom(btnW, btnH, gap, startY, col0, col1);

  const char* labels[4] = { "0 deg", "90 deg", "180 deg", "270 deg" };
  // rot index: 0,1,2,3
  for (int i = 0; i < 4; i++) {
    int col = i % 2;
    int row = i / 2;
    int x = (col == 0) ? col0 : col1;
    int y = startY + row * (btnH + gap);

    bool sel = (preferredRotation == i);
    uint16_t fill = sel ? TFT_GREEN : getBtnFill();
    drawThemedButton(x, y, btnW, btnH, labels[i], fill, sel ? TFT_BLACK : TFT_WHITE);
  }

  tft.setFont(F_XS);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.setTextDatum(TC_DATUM);
  int noteY = startY + 2 * (btnH + gap) + 6;
  if (noteY > h - 55) noteY = h - 55;
  tft.drawString("Change restarts the Tab5", w / 2, noteY);

  drawBackButton("BACK");
}

void applyOrientation(int rot) {
  if (rot < 0) rot = 0;
  if (rot > 3) rot = 3;
  preferredRotation = rot;
  tft.setRotation(preferredRotation);
  saveCalibration();
  beep(2, 70);
  runCalibration();  // saves the orientation
  delay(300);
  ESP.restart();     // same as the CYD build: come back up in the new orientation
}







// ---------- Home WiFi config ----------
// Wi-Fi password and API keys live in two places: a JSON file on the log storage (so they
// survive re-flashing the firmware) and the board's NVS (so they survive a card problem or a
// card swap). Saving writes both and reads the card copy back; loading takes the card copy
// and falls back to NVS.
static void sdBusFree() {   // the card shares the display's SPI bus
  tft.waitDMA();
  tft.endWrite();
}

static bool keysFromJson(JsonDocument &doc) {
  homeSSID = doc["ssid"] | "";
  homePass = doc["pass"] | "";
  wdgApiKey = doc["wdg_key"] | "";
  wigleApiName = doc["wigle_name"] | "";
  wigleApiToken = doc["wigle_token"] | "";
  return true;
}

static bool keysAnySet() { return homeSSID.length() || wdgApiKey.length() || wigleApiName.length() || wigleApiToken.length(); }

void loadHomeWifi() {
  sdBusFree();
  bool fromCard = false;
  if (logFs().exists(WIFI_CFG_FILE)) {
    File f = logFs().open(WIFI_CFG_FILE, FILE_READ);
    if (f) {
      JsonDocument doc;
      DeserializationError err = deserializeJson(doc, f);
      f.close();
      if (!err) {
        String s = doc["ssid"] | "", k = doc["wdg_key"] | "", n = doc["wigle_name"] | "", tk = doc["wigle_token"] | "";
        if (s.length() || k.length() || n.length() || tk.length()) { keysFromJson(doc); fromCard = true; }
      } else Serial.printf("Keys file unreadable: %s\n", err.c_str());
    }
  }
  if (!fromCard) {
    Preferences p;
    if (p.begin("skirfkeys", true)) {
      if (p.isKey("ssid")) {
        homeSSID = p.getString("ssid", ""); homePass = p.getString("pass", "");
        wdgApiKey = p.getString("wdg", ""); wigleApiName = p.getString("wname", ""); wigleApiToken = p.getString("wtok", "");
      }
      p.end();
    }
  }
  Serial.printf("Keys loaded from %s: wifi '%s', WiGLE %s, WDGWars %s\n", fromCard ? "card" : "board",
                homeSSID.c_str(), wigleApiToken.length() ? "yes" : "no", wdgApiKey.length() ? "yes" : "no");
}

// Returns true when the keys are stored somewhere that survives a restart.
bool saveHomeWifi() {
  bool nvsOk = false, cardOk = false;
  Preferences p;
  if (p.begin("skirfkeys", false)) {
    p.putString("ssid", homeSSID); p.putString("pass", homePass);
    p.putString("wdg", wdgApiKey); p.putString("wname", wigleApiName); p.putString("wtok", wigleApiToken);
    nvsOk = p.getString("ssid", "~") == homeSSID && p.getString("wtok", "~") == wigleApiToken && p.getString("wdg", "~") == wdgApiKey;
    p.end();
  }
  JsonDocument doc;
  doc["ssid"] = homeSSID;
  doc["pass"] = homePass;
  doc["wdg_key"] = wdgApiKey;
  doc["wigle_name"] = wigleApiName;
  doc["wigle_token"] = wigleApiToken;
  String js; serializeJson(doc, js);
  for (int attempt = 0; attempt < 2 && !cardOk; attempt++) {
    sdBusFree();
    if (attempt) { openLogFS(); delay(20); }
    File f = logFs().open(WIFI_CFG_FILE, FILE_WRITE);      // "w" truncates: no remove-then-create gap
    if (f) { f.print(js); f.close(); }
    File r = logFs().open(WIFI_CFG_FILE, FILE_READ);
    if (r) { cardOk = r.readString() == js; r.close(); }
  }
  Serial.printf("Keys saved: card %s, board %s\n", cardOk ? "OK" : "FAILED", nvsOk ? "OK" : "FAILED");
  return cardOk || nvsOk;
}

// ---------- Station Wi-Fi bring-up (scan, join, uploads) ----------
// WiFi.mode(WIFI_OFF) fully de-initialises the Wi-Fi driver, so every scan or join starts it
// again from scratch. After a run the Bluetooth stack used to stay up and keep its memory,
// and the restart could then fail, leaving scans empty and joins failing. Bluetooth is now
// shut down after each run, and this helper also restores full power, both bands and the country.
static volatile int wifiLastDiscReason = 0;
static bool wifiEvtHooked = false;

void bleShutdown() {
  if (huntC6.present()) huntC6.setBle(false, false);
  if (!pBLEScan) return;
  pBLEScan->stop();
  pBLEScan->clearResults();
  BLEDevice::deinit(false);
  pBLEScan = nullptr;
  Serial.println("Bluetooth stack shut down");
}

bool wifiStaUp() {
  if (!wardriveActive) bleShutdown();
  if (!wifiEvtHooked) {
    WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) {
      wifiLastDiscReason = info.wifi_sta_disconnected.reason;
    }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    wifiEvtHooked = true;
  }
  if (!WiFi.mode(WIFI_STA)) {
    wifiFailReason = "Wi-Fi did not start (" + String(ESP.getFreeHeap() / 1024) + " KB free)";
    Serial.println(wifiFailReason);
    return false;
  }
#if defined(WIFI_BAND_MODE_AUTO)
  WiFi.setBandMode(WIFI_BAND_MODE_AUTO);              // 2.4 and 5 GHz home networks
#endif
  esp_wifi_set_country_code(SKIRF_WIFI_COUNTRY, false);
  WiFi.setTxPower(WIFI_POWER_19_5dBm);                 // the portal hotspot runs at 8.5 dBm; joining needs full power
  return true;
}

static const char* wifiReasonText(int r) {
  switch (r) {
    case 201: return "Network not found";
    case 2: case 15: case 202: case 204: case 205: case 23: return "Password rejected";
    case 0: return "No answer from the router";
    default: return nullptr;
  }
}

bool tryConnectHomeWifi(uint32_t timeoutMs) {
  if (homeSSID.length() == 0) {
    Serial.println("WiFi: no SSID saved");
    return false;
  }
  if (wardriveActive) {
    Serial.println("WiFi: blocked while wardriving");
    return false;
  }

  // SoftAP on same radio often blocks STA join — tear it down first
  if (apActive) {
    Serial.println("WiFi: stopping portal AP before STA connect");
    stopPortalAP();
    delay(200);
  }

  homeSSID.trim();
  homePass.trim();  // accidental spaces from keyboard kill WPA

  Serial.printf("WiFi: connecting to '%s' (pass len=%d)\n",
                homeSSID.c_str(), homePass.length());

  WiFi.persistent(false);
  WiFi.disconnect(true, true);
  delay(100);
  wifiFailReason = "";
  wifiLastDiscReason = 0;
  if (!wifiStaUp()) return false;   // STA only — more reliable than AP_STA for join
  delay(100);
  WiFi.setSleep(false);

  // Empty pass = open network
  if (homePass.length() == 0) {
    WiFi.begin(homeSSID.c_str());
  } else {
    WiFi.begin(homeSSID.c_str(), homePass.c_str());
  }

  uint32_t start = millis();
  wl_status_t last = WL_IDLE_STATUS;
  while (millis() - start < timeoutMs) {
    wl_status_t st = WiFi.status();
    if (st != last) {
      last = st;
      Serial.printf("WiFi status=%d\n", (int)st);
    }
    if (st == WL_CONNECTED) break;
    if (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL) {
      // brief pause then one retry
      delay(400);
      WiFi.disconnect(true);
      delay(100);
      if (homePass.length() == 0) WiFi.begin(homeSSID.c_str());
      else WiFi.begin(homeSSID.c_str(), homePass.c_str());
      // don't spin forever on hard fail — allow rest of timeout for retry
    }
    delay(200);
  }

  if (WiFi.status() == WL_CONNECTED) {
    homeWifiConnected = true;
    userWantsHomeWifi = true;
    homeWifiIP = WiFi.localIP().toString();
    Serial.printf("WiFi OK IP=%s RSSI=%d\n", homeWifiIP.c_str(), WiFi.RSSI());
    portalServerStart();                 // the portal page at http://<this IP>/ on the home network
    homeLanGraceMs = millis();
    return true;
  }

  homeWifiConnected = false;
  homeWifiIP = "";
  {
    const char* why = wifiReasonText(wifiLastDiscReason);
    if (!why && WiFi.status() == WL_NO_SSID_AVAIL) why = wifiReasonText(201);
    wifiFailReason = why ? String(why) : ("Router refused (code " + String(wifiLastDiscReason) + ")");
  }
  Serial.printf("WiFi FAILED status=%d reason=%d SSID='%s' heap=%u: %s\n", (int)WiFi.status(), wifiLastDiscReason,
                homeSSID.c_str(), (unsigned)ESP.getFreeHeap(), wifiFailReason.c_str());
  WiFi.disconnect(true);
  return false;
}

void maintainHomeWifi() {
  // No auto-reconnect. Home WiFi is opt-in only (Settings > WIFI > CONNECT / JOIN).
  // Boot / portal use SoftAP. If user disconnected, stay offline.
  if (apActive) return;
  if (!userWantsHomeWifi) {
    if (WiFi.status() == WL_CONNECTED) {
      // Shouldn't happen after DISCONNECT, but keep flags honest
    } else {
      homeWifiConnected = false;
      homeWifiIP = "";
    }
    return;
  }
  // User wants WiFi: only refresh status, never silent WiFi.begin()
  if (WiFi.status() == WL_CONNECTED) {
    homeWifiConnected = true;
    homeWifiIP = WiFi.localIP().toString();
  } else {
    homeWifiConnected = false;
    homeWifiIP = "";
    // Lost connection — do not auto-retry; user must CONNECT again
    userWantsHomeWifi = false;
  }
}

// ---------- Soft AP + SD file portal ----------

// Minimal ZIP (store / no compression) for downloading all CSVs
void zipWrite16(uint8_t* buf, uint16_t v) {
  buf[0] = v & 0xFF; buf[1] = (v >> 8) & 0xFF;
}
void zipWrite32(uint8_t* buf, uint32_t v) {
  buf[0] = v & 0xFF; buf[1] = (v >> 8) & 0xFF;
  buf[2] = (v >> 16) & 0xFF; buf[3] = (v >> 24) & 0xFF;
}

uint32_t zipCrc32Update(uint32_t crc, uint8_t b) {
  crc ^= b;
  for (int i = 0; i < 8; i++)
    crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320UL : (crc >> 1);
  return crc;
}

uint32_t zipCrc32(File &f) {
  uint32_t crc = 0xFFFFFFFF;
  f.seek(0);
  while (f.available()) {
    crc = zipCrc32Update(crc, (uint8_t)f.read());
  }
  f.seek(0);
  return crc ^ 0xFFFFFFFF;
}

void handleDownloadAll() {
  if (!openLogFS()) {
    server.send(500, "text/plain", "SD error");
    return;
  }

  // Collect CSV filenames: the ones asked for (?f=a.csv&f=b.csv), or all of them
  String* names = logNameScratch();
  int nFiles = 0;
  for (int i = 0; i < server.args() && nFiles < MAX_LOG_FILES; i++) {
    if (server.argName(i) != "f") continue;
    String nm = server.arg(i);
    if (safeCsvPath(nm) && logExistsAny("/" + nm)) names[nFiles++] = nm;
  }
  if (!nFiles) nFiles = listAllLogs(names, MAX_LOG_FILES);
  if (nFiles == 0) {
    server.send(404, "text/plain", "No CSV files found");
    return;
  }

  // Build ZIP in memory is too large — stream in chunks via a temp approach:
  // Write zip to /tmp_all.zip on SD then stream it.
  const char* zipPath = "/SKIrf_WD_ALL.zip";
  if (logFs().exists(zipPath)) logFs().remove(zipPath);
  File zf = logFs().open(zipPath, FILE_WRITE);
  if (!zf) {
    server.send(500, "text/plain", "Cannot create zip");
    return;
  }

  // Track central directory entries
  struct CDEntry {
    String name;
    uint32_t crc;
    uint32_t size;
    uint32_t offset;
  };
  CDEntry* cds = new CDEntry[nFiles];
  if (!cds) { zf.close(); server.send(500, "text/plain", "OOM"); return; }

  for (int i = 0; i < nFiles; i++) {
    String path = "/" + names[i];
    File src = logOpenRead(path);
    if (!src) continue;

    uint32_t sz = src.size();
    uint32_t crc = zipCrc32(src);
    uint32_t localOff = zf.size();

    // Local file header
    uint8_t lh[30];
    memset(lh, 0, 30);
    zipWrite32(lh + 0, 0x04034b50);
    zipWrite16(lh + 8, 0);      // method = store
    zipWrite16(lh + 14, 0);     // crc later? use data descriptor free - put crc now
    zipWrite32(lh + 14, crc);
    zipWrite32(lh + 18, sz);    // compressed
    zipWrite32(lh + 22, sz);    // uncompressed
    zipWrite16(lh + 26, names[i].length());
    zf.write(lh, 30);
    zf.print(names[i]);

    // File data
    uint8_t buf[256];
    while (src.available()) {
      int n = src.read(buf, sizeof(buf));
      if (n > 0) zf.write(buf, n);
    }
    src.close();

    cds[i].name = names[i];
    cds[i].crc = crc;
    cds[i].size = sz;
    cds[i].offset = localOff;
  }

  uint32_t cdOffset = zf.size();
  uint32_t cdSize = 0;

  for (int i = 0; i < nFiles; i++) {
    if (cds[i].name.length() == 0) continue;
    uint8_t ch[46];
    memset(ch, 0, 46);
    zipWrite32(ch + 0, 0x02014b50);
    zipWrite16(ch + 10, 0); // method store
    zipWrite32(ch + 16, cds[i].crc);
    zipWrite32(ch + 20, cds[i].size);
    zipWrite32(ch + 24, cds[i].size);
    zipWrite16(ch + 28, cds[i].name.length());
    zipWrite32(ch + 42, cds[i].offset);
    zf.write(ch, 46);
    zf.print(cds[i].name);
    cdSize += 46 + cds[i].name.length();
  }

  // End of central directory
  uint8_t eocd[22];
  memset(eocd, 0, 22);
  zipWrite32(eocd + 0, 0x06054b50);
  zipWrite16(eocd + 8, nFiles);
  zipWrite16(eocd + 10, nFiles);
  zipWrite32(eocd + 12, cdSize);
  zipWrite32(eocd + 16, cdOffset);
  zf.write(eocd, 22);
  zf.close();
  delete[] cds;

  // Stream zip to client
  File out = logFs().open(zipPath, FILE_READ);
  if (!out) {
    server.send(500, "text/plain", "Zip open failed");
    return;
  }
  server.sendHeader("Content-Disposition", "attachment; filename=\"SKIrf_WD_ALL.zip\"");
  server.streamFile(out, "application/zip");
  out.close();
  // keep zip on SD for re-download, or remove:
  // logFs().remove(zipPath);
}


String urlEncode(const String& s) {
  String out;
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += c;
    else if (c == ' ') out += '+';
    else {
      char buf[4];
      snprintf(buf, sizeof(buf), "%%%02X", (unsigned char)c);
      out += buf;
    }
  }
  return out;
}



// ---------- WDGWars CSV upload ----------
// POST https://wdgwars.pl/api/upload-csv  Header X-API-Key  multipart field "file"

// Open a TLS connection for an upload, with a readable reason when it fails
// (no Wi-Fi, DNS, TLS handshake), one retry, and the free memory in the message.
bool tlsOpen(SKIRF_SECURE_CLIENT &client, const char* host, String &err) {
  for (int attempt = 0; attempt < 2; attempt++) {
    if (WiFi.status() != WL_CONNECTED) { err = "Wi-Fi dropped"; return false; }
    IPAddress ip;
    if (!WiFi.hostByName(host, ip)) {
      err = String("Can't look up ") + host + " (no internet?)";
    } else {
      client.setInsecure();
      client.setHandshakeTimeout(30);
      client.setTimeout(25000);
      if (client.connect(host, 443)) return true;
      char eb[96] = "";
      client.lastError(eb, sizeof(eb));
      err = String("Secure connection failed: ") + (eb[0] ? eb : "no reply") + " (" +
            String(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024) + " KB free)";
      client.stop();
    }
    Serial.printf("%s attempt %d: %s\n", host, attempt + 1, err.c_str());
    delay(1200);
  }
  return false;
}

// Short reason from an HTTP reply: "401 Unauthorized - <server message>"
String httpReason(const String &statusLine, const String &body) {
  String s = statusLine;
  int sp = s.indexOf(' ');
  if (sp > 0) s = s.substring(sp + 1);                  // drop "HTTP/1.1"
  if (!s.length()) s = "No reply from server";
  String msg;
  int k = body.indexOf("\"message\"");
  if (k < 0) k = body.indexOf("\"error\"");
  if (k >= 0) {
    int q1 = body.indexOf('"', body.indexOf(':', k) + 1), q2 = q1 >= 0 ? body.indexOf('"', q1 + 1) : -1;
    if (q1 >= 0 && q2 > q1) msg = body.substring(q1 + 1, q2);
  }
  if (msg.length()) s += " - " + msg.substring(0, 80);
  return s;
}

int uploadOneCsvToWdg(const String& path) {
  lastWdgError = "";
  if (wdgApiKey.length() < 8) { lastWdgError = "API key missing/too short"; return -1; }
  if (WiFi.status() != WL_CONNECTED) { lastWdgError = "WiFi not connected"; return -2; }

  File f = logOpenRead(path);
  if (!f) { lastWdgError = "Cannot open " + path; return -3; }
  size_t fsize = f.size();

  String boundary = "SKIrfWDG7a3f";
  String fname = path;
  if (fname.startsWith("/")) fname = fname.substring(1);

  String head = "--" + boundary + "\r\n";
  head += "Content-Disposition: form-data; name=\"file\"; filename=\"" + fname + "\"\r\n";
  head += "Content-Type: text/csv\r\n\r\n";
  String tail = "\r\n--" + boundary + "--\r\n";
  size_t totalLen = head.length() + fsize + tail.length();

  SKIRF_SECURE_CLIENT client;
  Serial.printf("WDG connecting... keylen=%d file=%s size=%u\n", wdgApiKey.length(), fname.c_str(), (unsigned)fsize);
  if (!tlsOpen(client, "wdgwars.pl", lastWdgError)) {
    f.close();
    Serial.println(lastWdgError);
    return -5;
  }

  client.print("POST /api/upload-csv HTTP/1.1\r\n");
  client.print("Host: wdgwars.pl\r\n");
  client.print("User-Agent: SKIrf-Wardriver/1.0\r\n");
  client.print("X-API-Key: " + wdgApiKey + "\r\n");
  client.print("Content-Type: multipart/form-data; boundary=" + boundary + "\r\n");
  client.print("Content-Length: " + String(totalLen) + "\r\n");
  client.print("Connection: close\r\n\r\n");
  client.print(head);

  uint8_t buf[512];
  while (f.available()) {
    int n = f.read(buf, sizeof(buf));
    if (n > 0) {
      size_t w = client.write(buf, n);
      if (w != (size_t)n) {
        // keep going; some stacks report partial
      }
    }
    yield();
  }
  f.close();
  client.print(tail);
  client.flush();

  unsigned long t0 = millis();
  while (client.connected() && !client.available() && millis() - t0 < 45000) {
    delay(15);
    yield();
  }

  String statusLine = client.readStringUntil('\n');
  statusLine.trim();
  String bodyPeek = "";
  t0 = millis();
  while (millis() - t0 < 2000) {
    while (client.available()) {
      char c = client.read();
      if (bodyPeek.length() < 600) bodyPeek += c;
    }
    if (!client.connected() && !client.available()) break;
    delay(10);
  }
  client.stop();

  Serial.println("WDG status: " + statusLine);
  Serial.println("WDG body: " + bodyPeek);

  if (statusLine.indexOf("200") >= 0 || statusLine.indexOf("201") >= 0 || statusLine.indexOf("202") >= 0) {
    lastWdgError = "OK " + statusLine;
    return 1;
  }
  // 409 = often "already imported" / duplicate content — treat as soft success
  if (statusLine.indexOf("409") >= 0) {
    lastWdgError = "Already on WDGWars (409 Conflict) — not an auth error";
    return 2;  // soft OK
  }
  lastWdgError = httpReason(statusLine, bodyPeek);
  return 0;
}



// Web portal: escape text placed inside an HTML attribute or element.
String htmlEsc(const String &s) {
  String o; o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') o += F("&amp;"); else if (c == '<') o += F("&lt;"); else if (c == '>') o += F("&gt;");
    else if (c == '\'') o += F("&#39;"); else if (c == '"') o += F("&quot;"); else o += c;
  }
  return o;
}
// Saved secrets are never sent back to the browser: the field shows a
// placeholder, and leaving it blank keeps the stored value.
String secretInput(const char* name, bool saved, bool password) {
  String h = F("<input name='");
  h += name;
  h += password ? F("' type='password'") : F("'");
  h += F(" autocomplete='off' placeholder='");
  h += saved ? F("saved - leave blank to keep") : F("not set");
  h += F("'>");
  return h;
}




// ---------- Wigle CSV upload ----------

String wigleBasicAuthHeader() {
  String userpass = wigleApiName + ":" + wigleApiToken;
  size_t olen = 0;
  size_t inlen = userpass.length();
  size_t outlen = ((inlen + 2) / 3) * 4 + 8;
  unsigned char* out = (unsigned char*)malloc(outlen);
  if (!out) return "";
  memset(out, 0, outlen);
  int ret = mbedtls_base64_encode(out, outlen, &olen, (const unsigned char*)userpass.c_str(), inlen);
  String b64 = "";
  if (ret == 0 && olen > 0) b64 = String((const char*)out);
  free(out);
  if (b64.length() == 0) return "";
  return "Basic " + b64;
}

int uploadOneCsvToWigle(const String& path) {
  lastWigleError = "";
  if (wigleApiName.length() < 1 || wigleApiToken.length() < 4) {
    lastWigleError = "Wigle API name/token missing";
    return -1;
  }
  if (WiFi.status() != WL_CONNECTED) {
    lastWigleError = "WiFi not connected";
    return -2;
  }
  File f = logOpenRead(path);
  if (!f) { lastWigleError = "Cannot open file"; return -3; }
  size_t fsize = f.size();
  String boundary = "SKIrfWigle9b2";
  String fname = path;
  if (fname.startsWith("/")) fname = fname.substring(1);
  String head = "--" + boundary + "\r\n";
  head += "Content-Disposition: form-data; name=\"file\"; filename=\"" + fname + "\"\r\n";
  head += "Content-Type: text/csv\r\n\r\n";
  String tail = "\r\n--" + boundary + "--\r\n";
  size_t totalLen = head.length() + fsize + tail.length();
  String auth = wigleBasicAuthHeader();
  if (auth.length() < 10) { f.close(); lastWigleError = "Base64 auth failed"; return -4; }

  SKIRF_SECURE_CLIENT client;
  Serial.printf("Wigle connect %s size=%u\n", fname.c_str(), (unsigned)fsize);
  if (!tlsOpen(client, "api.wigle.net", lastWigleError)) {
    f.close();
    return -5;
  }
  client.print("POST /api/v2/file/upload HTTP/1.1\r\n");
  client.print("Host: api.wigle.net\r\n");
  client.print("User-Agent: SKIrf-Wardriver/1.0\r\n");
  client.print("Authorization: " + auth + "\r\n");
  client.print("Accept: application/json\r\n");
  client.print("Content-Type: multipart/form-data; boundary=" + boundary + "\r\n");
  client.print("Content-Length: " + String(totalLen) + "\r\n");
  client.print("Connection: close\r\n\r\n");
  client.print(head);
  uint8_t buf[512];
  while (f.available()) {
    int n = f.read(buf, sizeof(buf));
    if (n > 0) client.write(buf, n);
    yield();
  }
  f.close();
  client.print(tail);
  client.flush();

  unsigned long t0 = millis();
  while (client.connected() && !client.available() && millis() - t0 < 60000) {
    delay(15); yield();
  }
  String statusLine = client.readStringUntil('\n');
  statusLine.trim();
  String bodyPeek = "";
  t0 = millis();
  while (millis() - t0 < 3000) {
    while (client.available()) {
      char c = client.read();
      if (bodyPeek.length() < 600) bodyPeek += c;
    }
    if (!client.connected() && !client.available()) break;
    delay(10);
  }
  client.stop();
  Serial.println("Wigle status: " + statusLine);
  Serial.println("Wigle body: " + bodyPeek);
  // WiGLE answers 200 with {"success":false,"message":...} for some refusals
  if (statusLine.indexOf(" 200") >= 0 && bodyPeek.indexOf("\"success\":false") < 0) { lastWigleError = "OK"; return 1; }
  lastWigleError = httpReason(statusLine, bodyPeek);
  return 0;
}

void doWigleUploadFromDevice() {
  if (wigleApiName.length() < 1 || wigleApiToken.length() < 4) {
    showWdgStatusScreen("No Wigle credentials", "Set in web portal", "OPEN PORTAL > WIGLE");
    delay(2500); drawSettingsScreen(); return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    showWdgStatusScreen("Connecting WiFi...", homeSSID.c_str(), "Please wait");
    if (homeSSID.length() == 0 || !tryConnectHomeWifi(15000)) {
      showWdgStatusScreen("No internet WiFi", "Set home WiFi first", "");
      delay(2500); drawSettingsScreen(); return;
    }
  }
  showWdgStatusScreen("Wigle uploading...", WiFi.localIP().toString().c_str(), "Do not power off");
  String* names = logNameScratch(); int n = 0;
  n = listAllLogs(names, MAX_LOG_FILES);
  if (n == 0) {
    showWdgStatusScreen("No CSV files", "Run a wardrive first", "");
    delay(2000); drawSettingsScreen(); return;
  }
  int ok = 0, fail = 0;
  String wigFirstErr = "";
  for (int i = 0; i < n; i++) {
    char line2[40];
    snprintf(line2, sizeof(line2), "File %d of %d", i + 1, n);
    showWdgStatusScreen("Wigle upload", line2, names[i].c_str(), i, n);
    if (uploadOneCsvToWigle("/" + names[i]) == 1) ok++;
    else { fail++; if (!wigFirstErr.length()) wigFirstErr = lastWigleError; }
    showWdgStatusScreen("Wigle upload", line2, names[i].c_str(), i + 1, n);
  }
  char result[64];
  snprintf(result, sizeof(result), "OK:%d  Fail:%d", ok, fail);
  showWdgStatusScreen("Wigle finished", result, wigFirstErr.length() ? wigFirstErr.c_str() : "Returning soon", n, n);
  beep(ok > 0 ? 2 : 1, 60);
  delay(7000);
  drawSettingsScreen();
}

// ---------- Web portal pages (WiGLE, home Wi-Fi, file list, downloads) ----------






bool isCsvName(const String& name) {
  String lower = name;
  lower.toLowerCase();
  return lower.endsWith(".csv");
}

bool safeCsvPath(String& name) {
  name.replace("..", "");
  name.replace("\\", "/");
  while (name.indexOf("//") >= 0) name.replace("//", "/");
  if (name.startsWith("/")) name = name.substring(1);
  if (name.length() == 0 || name.indexOf('/') >= 0) return false;  // root only, no subdirs
  if (!isCsvName(name)) return false;
  return true;
}




void handleDownload() {
  if (!server.hasArg("file")) {
    server.send(400, "text/plain", "Missing file");
    return;
  }
  String name = server.arg("file");
  if (name == "SKIrf_runlog.txt") {
    File jf = logFs().open("/SKIrf_runlog.txt", FILE_READ);
    if (!jf) { server.send(404, "text/plain", "No run journal yet"); return; }
    server.sendHeader("Content-Disposition", "attachment; filename=\"SKIrf_runlog.txt\"");
    server.streamFile(jf, "text/plain"); jf.close(); return;
  }
  if (!safeCsvPath(name)) {
    server.send(403, "text/plain", "Only .csv wardrive logs can be downloaded");
    return;
  }
  name = "/" + name;

  if (!logExistsAny(name)) {
    server.send(404, "text/plain", "File not found");
    return;
  }

  File f = logOpenRead(name);
  if (!f) {
    server.send(500, "text/plain", "Open failed");
    return;
  }

  String fname = name;
  if (fname.startsWith("/")) fname = fname.substring(1);

  server.sendHeader("Content-Disposition", "attachment; filename=\"" + fname + "\"");
  server.streamFile(f, "text/csv");
  f.close();
}




void handleDelete() {
  if (!server.hasArg("file")) {
    server.send(400, "text/plain", "Missing file");
    return;
  }
  String name = server.arg("file");
  if (!safeCsvPath(name)) {
    server.send(403, "text/plain", "Only .csv wardrive logs can be deleted");
    return;
  }
  name = "/" + name;

  if (logRemoveAny(name)) {
    Serial.println("Deleted CSV: " + name);
  }
  server.sendHeader("Location", "/");
  server.send(303);
}

// ---------- Web portal (one page + JSON API; tools/web/portal.html) ----------
unsigned long portalLastHitMs = 0;          // last request from a browser: keeps the hotspot open while the page is in use
volatile int apStations = 0;                // phones joined to the hotspot right now
const unsigned long AP_IDLE_MAX = 600000;   // a joined phone keeps the hotspot up for at most 10 min without using the page

// Phones joining / leaving the hotspot, with the reason a phone was dropped (Serial Monitor)
void portalApEvent(arduino_event_id_t e, arduino_event_info_t info) {
  if (e == ARDUINO_EVENT_WIFI_AP_STACONNECTED) {
    apStations++;
    const uint8_t* m = info.wifi_ap_staconnected.mac;
    Serial.printf("Portal: phone joined %02X:%02X:%02X:%02X:%02X:%02X (%d on the hotspot)\n", m[0], m[1], m[2], m[3], m[4], m[5], (int)apStations);
  } else if (e == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) {
    if (apStations > 0) apStations--;
    const uint8_t* m = info.wifi_ap_stadisconnected.mac;
    Serial.printf("Portal: phone left %02X:%02X:%02X:%02X:%02X:%02X, reason %d (%d on the hotspot)\n", m[0], m[1], m[2], m[3], m[4], m[5],
                  (int)info.wifi_ap_stadisconnected.reason, (int)apStations);
  }
}
// The hotspot stays up while the page is in use, or while a phone is still joined
// (a locked phone or a backgrounded browser stops polling) for up to AP_IDLE_MAX.
bool portalInUse(unsigned long now) {
  if (portalLastHitMs && now - portalLastHitMs < 20000) return true;
  unsigned long since = portalLastHitMs ? portalLastHitMs : apStartTime;
  return apStations > 0 && now - since < AP_IDLE_MAX;
}
static inline void portalHit() { portalLastHitMs = millis(); sdBusFree(); }   // handlers touch the card: free the shared SPI bus first

// Uploads started from the portal run on the board: the hotspot has to close so the radio
// can join the home network, which would cut the browser off mid-request.
bool upJobPending = false;
unsigned long upJobAt = 0;
String upJobTarget = "";
int upJobN = 0;                              // 0 = every log
String upLastReport = "";                    // JSON object shown on the portal's Upload tab

String jsonStr(const String &s) {
  String o; o.reserve(s.length() + 2); o += '"';
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((uint8_t)c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
    else o += c;
  }
  o += '"';
  return o;
}

static void webSendBin(const char* type, const uint8_t* data, size_t len, bool gz, bool cache) {
  portalHit();
  server.sendHeader("Cache-Control", cache ? "public, max-age=604800" : "no-store");
  if (gz) server.sendHeader("Content-Encoding", "gzip");
  server.send_P(200, type, (const char*)data, len);
}

static void webJson(int code, bool ok, const String &msg) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", String("{\"ok\":") + (ok ? "true" : "false") + ",\"msg\":" + jsonStr(msg) + "}");
}

static String cssHex(uint16_t c) {
  uint8_t r, g, b; rgbOf565(c, r, g, b);
  char s[8]; snprintf(s, sizeof(s), "#%02x%02x%02x", r, g, b);
  return s;
}

// The page takes its colours from the theme picked on the board.
void handleThemeCss() {
  portalHit();
  uint8_t r, g, b; rgbOf565(getAccent(), r, g, b);
  bool lightAcc = (r * 299 + g * 587 + b * 114) / 1000 > 140;
  String css = ":root{--card:" + cssHex(UI_CARD) + ";--card2:" + cssHex(UI_CARD2) + ";--line:" + cssHex(UI_LINE) +
               ";--text:" + cssHex(UI_TEXT) + ";--mute:" + cssHex(UI_MUTE) + ";--dim:" + cssHex(UI_DIM) +
               ";--acc:" + cssHex(getAccent()) + ";--accText:" + (lightAcc ? "#05070a" : "#ffffff") +
               ";--w24:" + cssHex(C_W24) + ";--w5:" + cssHex(C_W5) + ";--ble:" + cssHex(C_BLE) +
               ";--ok:" + cssHex(C_OK) + ";--warn:" + cssHex(C_WARN) + ";--bad:" + cssHex(C_BAD) + ";--new:" + cssHex(C_NEW) + "}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/css", css);
}

void handleRoot()    { webSendBin("text/html", WEB_INDEX_GZ, WEB_INDEX_GZ_LEN, true, false); }
void handleFontM()   { webSendBin("font/woff2", WEB_FONT_M, WEB_FONT_M_LEN, false, true); }
void handleFontB()   { webSendBin("font/woff2", WEB_FONT_B, WEB_FONT_B_LEN, false, true); }
void handleLogo()    { webSendBin("image/png", WEB_LOGO, WEB_LOGO_LEN, false, true); }
void handleFavicon() { webSendBin("image/png", WEB_FAVICON, WEB_FAVICON_LEN, false, true); }

static int listCsv(String* names, int maxN, uint32_t* sizes = nullptr, uint8_t* where = nullptr) {
  return listAllLogs(names, maxN, sizes, where);
}

void handleApiStatus() {
  portalHit();
  openLogFS();
  String* names = logNameScratch(); static uint32_t sizes[MAX_LOG_FILES]; static uint8_t where[MAX_LOG_FILES];
  int n = listCsv(names, MAX_LOG_FILES, sizes, where);
  bool sd = !logUseLittleFS && sdReady;
  uint64_t used = sd ? SD.usedBytes() : LittleFS.usedBytes();
  uint64_t total = sd ? SD.totalBytes() : LittleFS.totalBytes();
  String j; j.reserve(400 + n * 60);
  j += "{\"v\":" + jsonStr(SKIRF_VERSION) + ",\"build\":" + jsonStr(SKIRF_BUILD) + ",\"ap\":" + String(apActive ? "true" : "false");
  j += ",\"store\":{\"kind\":\"" + String(sd ? "SD" : "flash") + "\",\"used\":" + String((double)used, 0) + ",\"total\":" + String((double)total, 0) + "}";
  j += ",\"gps\":{\"fix\":" + String(gpsValid ? "true" : "false") + ",\"sats\":" + String(gpsSats) +
       ",\"lat\":" + String(gpsLat, 6) + ",\"lng\":" + String(gpsLng, 6) + "}";
  j += ",\"rec\":{\"best\":" + String(recBestSession) + ",\"life\":" + String(recLifetime) + ",\"runs\":" + String(recSessions) + "}";
  j += ",\"wifi\":{\"ssid\":" + jsonStr(homeSSID) + ",\"pass\":" + String(homePass.length() ? "true" : "false") + "}";
  j += ",\"wigle\":{\"name\":" + jsonStr(wigleApiName) + ",\"token\":" + String(wigleApiToken.length() ? "true" : "false") + "}";
  j += ",\"wdg\":{\"key\":" + String(wdgApiKey.length() >= 8 ? "true" : "false") + ",\"user\":" + jsonStr(wdgMeUser) + "}";
  j += String(",\"mesh\":{\"role\":\"") + (unitRole == UNIT_CORE ? "core" : (unitRole == UNIT_NODE ? "node" : "solo")) +
       "\",\"def\":\"" + meshRoleKey(meshDefRole) + "\",\"nodes\":[";
  for (int i = 0; i < meshRosterN; i++) {
    char hx[13]; meshMacStr(meshRoster[i].mac, hx, false);
    if (i) j += ',';
    j += String("{\"m\":\"") + hx + "\",\"r\":" + String(meshRoster[i].role) + "}";
  }
  j += "]}";
  j += ",\"last\":" + (upLastReport.length() ? upLastReport : String("null"));
  j += ",\"files\":[";
  for (int i = 0; i < n; i++) {
    if (i) j += ',';
    j += "{\"n\":" + jsonStr(names[i]) + ",\"s\":" + String(sizes[i]) + ",\"w\":" + String(where[i]) + "}";
  }
  j += "]}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", j);
}

void handleApiMesh() {
  portalHit();
  uint8_t mac[6], addMac[6];
  bool haveAdd = server.hasArg("add") && server.arg("add").length();
  if (haveAdd && !meshParseMac(server.arg("add").c_str(), addMac)) {
    webJson(400, false, "That is not a MAC address (12 hex digits)");
    return;
  }
  if (server.hasArg("role")) {
    String r = server.arg("role");
    unitRole = (r == "core") ? UNIT_CORE : (r == "node" ? UNIT_NODE : UNIT_SOLO);
  }
  if (server.hasArg("def")) { uint8_t d = meshRoleFromKey(server.arg("def")); if (d <= NR_BLE) meshDefRole = d; }
  for (int i = 0; i < server.args(); i++) {
    String k = server.argName(i);
    if (!k.startsWith("n.") || !meshParseMac(k.c_str() + 2, mac)) continue;
    int v = server.arg(i).toInt();
    if (v == 9) meshRosterRemove(mac);
    else if (v >= 0 && v <= NR_DEFAULT) meshRosterSet(mac, (uint8_t)v);
  }
  if (haveAdd) meshRosterSet(addMac, NR_DEFAULT);
  meshRosterDirty = false;
  meshSavePrefs();
  webJson(200, true, unitRole == UNIT_CORE ? "Saved: this unit is a Core" : (unitRole == UNIT_NODE ? "Saved: this unit is a Node" : "Saved: this unit is Solo"));
}

void handleApiWifi() {
  portalHit();
  String oldSSID = homeSSID;
  if (server.hasArg("ssid")) { homeSSID = server.arg("ssid"); homeSSID.trim(); }
  // Blank password keeps the saved one for the same network; a new network with a blank
  // password is treated as an open network.
  if (server.hasArg("pass") && server.arg("pass").length()) { homePass = server.arg("pass"); homePass.trim(); }
  else if (homeSSID != oldSSID) homePass = "";
  if (!saveHomeWifi()) { webJson(500, false, "Could not store it - check the card"); return; }
  webJson(200, true, homeSSID.length() ? "Home Wi-Fi saved" : "Home Wi-Fi cleared");
}

void handleApiWigle() {
  portalHit();
  if (server.hasArg("name")) { wigleApiName = server.arg("name"); wigleApiName.trim(); }
  if (server.hasArg("token") && server.arg("token").length()) { wigleApiToken = server.arg("token"); wigleApiToken.trim(); }
  if (!saveHomeWifi()) { webJson(500, false, "Could not store it - check the card"); return; }
  webJson(200, true, "WiGLE keys saved");
}

void handleApiWdg() {
  portalHit();
  if (!server.hasArg("key") || !server.arg("key").length()) { webJson(400, false, "Paste your API key first"); return; }
  String k = server.arg("key"); k.trim();
  if (k.length() < 8) { webJson(400, false, "That key looks too short"); return; }
  wdgApiKey = k;
  if (!saveHomeWifi()) { webJson(500, false, "Could not store it - check the card"); return; }
  webJson(200, true, "WDGWars key saved");
}

void handleApiDelete() {
  portalHit();
  int deleted = 0;
  if (server.hasArg("all")) {
    String* names = logNameScratch();
    int n = listCsv(names, MAX_LOG_FILES);
    for (int i = 0; i < n; i++) if (logRemoveAny("/" + names[i])) deleted++;
  } else {
    for (int i = 0; i < server.args(); i++) {
      if (server.argName(i) != "f") continue;
      String nm = server.arg(i);
      if (safeCsvPath(nm) && logRemoveAny("/" + nm)) deleted++;
    }
  }
  Serial.printf("Portal: deleted %d log(s)\n", deleted);
  webJson(200, true, String(deleted) + (deleted == 1 ? " log deleted" : " logs deleted"));
}

void handleApiUpload() {
  portalHit();
  String target = server.arg("target");
  if (target != "wigle" && target != "wdg" && target != "both") { webJson(400, false, "Pick WiGLE, WDGWars or both"); return; }
  if (!homeSSID.length()) { webJson(400, false, "Add your home Wi-Fi first"); return; }
  if (target != "wdg" && (wigleApiName.length() < 1 || wigleApiToken.length() < 4)) { webJson(400, false, "Add your WiGLE API name and token first"); return; }
  if (target != "wigle" && wdgApiKey.length() < 8) { webJson(400, false, "Add your WDGWars API key first"); return; }
  if (wardriveActive) { webJson(409, false, "Stop the run on the board first"); return; }
  upJobN = 0;
  for (int i = 0; i < server.args() && upJobN < MAX_LOG_FILES; i++) {
    if (server.argName(i) != "f") continue;
    String nm = server.arg(i);
    if (safeCsvPath(nm)) upJobFiles[upJobN++] = nm;
  }
  upJobTarget = target;
  upJobPending = true;
  upJobAt = millis() + 1500;               // let this reply reach the phone before the hotspot goes
  webJson(200, true, "Upload starting on the board");
}

// Runs from loop(): hotspot off, join home Wi-Fi, upload with progress on screen, radio off.
void runUploadJob() {
  upJobPending = false;
  portalCountdownActive = false;
  bool doWigle = upJobTarget != "wdg", doWdg = upJobTarget != "wigle";
  if (upJobN == 0) { upJobN = listCsv(upJobFiles, MAX_LOG_FILES); }
  int n = upJobN;
  Serial.printf("Portal upload job: %d file(s) to %s\n", n, upJobTarget.c_str());
  showWdgStatusScreen("Joining Wi-Fi...", homeSSID.c_str(), "Please wait");
  String items = "", note = "", firstErr = "";
  int ok = 0, bad = 0;
  if (!tryConnectHomeWifi(20000)) {
    note = "Could not join \"" + homeSSID + "\": " + wifiFailReason;
    showWdgStatusScreen("No Wi-Fi", homeSSID.c_str(), wifiFailReason.c_str());
    bad = n;
  } else {
    for (int i = 0; i < n; i++) {
      String path = "/" + upJobFiles[i];
      char l2[32]; snprintf(l2, sizeof(l2), "File %d of %d", i + 1, n);
      String it = "{\"f\":" + jsonStr(upJobFiles[i]);
      bool fileOk = true;
      if (doWigle) {
        showWdgStatusScreen("WiGLE upload", l2, upJobFiles[i].c_str(), i, n);
        int r = uploadOneCsvToWigle(path);
        it += ",\"wigle\":" + jsonStr(r == 1 ? String("OK") : lastWigleError);
        if (r != 1) { fileOk = false; if (!firstErr.length()) firstErr = "WiGLE: " + lastWigleError; }
      }
      if (doWdg) {
        showWdgStatusScreen("WDGWars upload", l2, upJobFiles[i].c_str(), i, n);
        int r = uploadOneCsvToWdg(path);
        it += ",\"wdg\":" + jsonStr(r == 1 ? String("OK") : (r == 2 ? String("SKIP") : lastWdgError));
        if (r != 1 && r != 2) { fileOk = false; if (!firstErr.length()) firstErr = "WDG: " + lastWdgError; }
      }
      it += "}";
      if (items.length()) items += ",";
      items += it;
      if (fileOk) ok++; else bad++;
    }
  }
  char when[24] = "";
  if (gps.time.isValid() && gps.date.isValid() && gps.date.year() > 2020)
    snprintf(when, sizeof(when), "%d %s %02d:%02d UTC", gps.date.day(),
             (const char*[]){"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"}[(gps.date.month() + 11) % 12],
             gps.time.hour(), gps.time.minute());
  upLastReport = "{\"when\":" + jsonStr(when) + ",\"note\":" + jsonStr(note) + ",\"items\":[" + items + "]}";
  char res[40]; snprintf(res, sizeof(res), "OK %d   Failed %d", ok, bad);
  showWdgStatusScreen("Upload finished", res, firstErr.length() ? firstErr.c_str() : "Details: web portal > Upload", n, n);
  if (firstErr.length()) Serial.println("First upload error: " + firstErr);
  beep(ok > 0 && bad == 0 ? 2 : 1, 60);
  delay(firstErr.length() ? 9000 : 5000);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  homeWifiConnected = false; homeWifiIP = ""; userWantsHomeWifi = false;
  currentScreen = HOME_SCREEN;
  drawHomeScreen();
  touchIgnoreUntilUp = true;
}

void handleReturn() {
  portalHit();
  returnToDevice = true;
  webJson(200, true, "Back to the board");
}

// The portal's web server: the same page and API on the board's hotspot (192.168.4.1) and,
// while the board is on your home network, at its address there. Routes are registered once.
bool portalRoutesReady = false, portalServerUp = false;
void portalServerStart() {
  if (!portalRoutesReady) {
  server.on("/", handleRoot);
    server.on("/theme.css", handleThemeCss);
    server.on("/f/m.woff2", handleFontM);
    server.on("/f/b.woff2", handleFontB);
    server.on("/logo.png", handleLogo);
    server.on("/favicon.png", handleFavicon);
    server.on("/favicon.ico", handleFavicon);
    server.on("/api/status", handleApiStatus);
    server.on("/api/wifi", HTTP_POST, handleApiWifi);
    server.on("/api/mesh", HTTP_POST, handleApiMesh);
    server.on("/api/wigle", HTTP_POST, handleApiWigle);
    server.on("/api/wdg", HTTP_POST, handleApiWdg);
    server.on("/api/delete", HTTP_POST, handleApiDelete);
    server.on("/api/upload", HTTP_POST, handleApiUpload);
    server.on("/download", []() { portalHit(); handleDownload(); });
    server.on("/downloadall", []() { portalHit(); handleDownloadAll(); });
    server.on("/delete", []() { portalHit(); handleDelete(); });
    server.on("/return", handleReturn);
    // Captive-portal style: any unknown path -> main page
    server.onNotFound([]() {
      // captive-portal style on the hotspot; on the home network, unknown paths go to the page
      server.sendHeader("Location", apActive ? "http://192.168.4.1/" : "/", true);
      server.send(302, "text/plain", "");
    });
    portalRoutesReady = true;
  }
  // always a fresh listening socket: the Wi-Fi driver may have been restarted since the last start
  if (portalServerUp) server.stop();
  server.begin(); portalServerUp = true;
  Serial.println("Web portal server up");
}
void portalServerStop() {
  if (portalServerUp) { server.stop(); portalServerUp = false; }
}

// ---------- Web portal hotspot + 60 s countdown screen ----------
void startPortalAP() {
  // Pure AP during portal so 192.168.4.1 always works for clients.
  // (Connecting home STA at the same time was breaking the portal page.)
  WiFi.disconnect(true);
  delay(100);
  WiFi.mode(WIFI_AP);
  delay(100);

  // Force classic SoftAP subnet
  IPAddress apIP(192, 168, 4, 1);
  IPAddress gateway(192, 168, 4, 1);
  IPAddress subnet(255, 255, 255, 0);
  WiFi.softAPConfig(apIP, gateway, subnet);

  static bool apEvtReady = false;
  if (!apEvtReady) { WiFi.onEvent(portalApEvent); apEvtReady = true; }
  apStations = 0;
  bool ok = WiFi.softAP("SKIrf_WARDRIVER", nullptr, 1, 0, 4);
  if (!ok) {
    Serial.println("SoftAP failed");
    apActive = false;
    return;
  }
  // Tab5: the GPS is on PORT.A, away from the C6's antenna, so the hotspot can run stronger
  // than the CYD's 8.5 dBm (which dropped phones a few metres away or in a pocket).
  WiFi.setTxPower(WIFI_POWER_15dBm);
  delay(200);

  IPAddress ip = WiFi.softAPIP();
  Serial.print("AP started: SKIrf_WARDRIVER  IP=");
  Serial.println(ip);

  portalServerStart();

  apActive = true;
  apStartTime = millis();
  portalLastHitMs = 0;
  homeWifiConnected = false;  // STA not used while pure AP is up
  homeWifiIP = "";

  Serial.println("Portal AP ready — open http://192.168.4.1");
  // SoftAP only here — home STA is manual via Settings > WIFI.
  // Keys in memory are current; only load them if none are (e.g. a card fitted after boot).
  if (!keysAnySet()) loadHomeWifi();
  userWantsHomeWifi = false;
}

void portalSkipRect(int &bx, int &by, int &bw, int &bh) {
  int w = tft.width(), h = tft.height();
  bw = (w > h) ? min(280, w - 16) : min(200, w - 20);
  bh = (w > h) ? 50 : 48;
  bx = (w - bw) / 2;
  by = h - 58;
}

void portalRingGeom(int &cx, int &cy, int &r) {
  int w = tft.width(), h = tft.height();
  if (w > h) { cx = w - 64; cy = 112; r = 40; }
  else { cx = w / 2; cy = 230; r = 30; }
}

void portalDrawRing(SkiGfx &g, int cx, int cy, int r, int secsLeft) {
  uint16_t acc = getAccent();
  g.fillCircle(cx, cy, r + 2, TFT_BLACK);
  g.fillArc(cx, cy, r, r - 6, 0, 360, C565(30, 33, 42));
  float frac = constrain(secsLeft / (AP_DURATION / 1000.0f), 0.0f, 1.0f);
  if (frac > 0.0f) g.fillArc(cx, cy, r, r - 6, 270, 270 + (int)(360 * frac), secsLeft <= 10 ? C_WARN : acc);
  char buf[8];
  snprintf(buf, sizeof(buf), "%d", secsLeft < 0 ? 0 : secsLeft);
  g.setTextDatum(MC_DATUM);
  g.setFont(F_L);
  g.setTextColor(UI_TEXT);
  g.drawString(buf, cx, cy - 2);
  g.setFont(F_XS);
  g.setTextColor(UI_MUTE);
  g.drawString("sec", cx, cy + 13);
}

void drawPortalCountdown(int secsLeft) {
  tft.fillScreen(TFT_BLACK);
  drawTitleBar("WEB PORTAL");
  int w = tft.width();
  int h = tft.height();
  bool landscape = (w > h);
  int cardX = 8, cardY = landscape ? 54 : 98, cardW = landscape ? w - 130 : w - 16, cardH = landscape ? 116 : 92;
  uiCard(cardX, cardY, cardW, cardH, getAccent(), false);
  uint16_t fill = uiCardFill();
  int rowY = cardY + 12;
  drawIcon(ICON_WIFI, 20, cardX + 10, rowY, getAccent(), fill);
  tft.setFont(F_XS);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(UI_MUTE, fill);
  tft.setFont(F_XS);
  tft.drawString("1. Join this Wi-Fi", cardX + 38, rowY);
  uiResetFont();
  tft.setFont(F_M);
  tft.setTextColor(UI_TEXT, fill);
  tft.drawString("SKIrf_WARDRIVER", cardX + 38, rowY + 10);
  uiResetFont();
  rowY += landscape ? 52 : 42;
  drawIcon(ICON_PORTAL, 20, cardX + 10, rowY, getAccent(), fill);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(UI_MUTE, fill);
  tft.setFont(F_XS);
  tft.drawString("2. Open in a browser", cardX + 38, rowY);
  uiResetFont();
  tft.setFont(F_M);
  tft.setTextColor(C_CYAN, fill);
  tft.drawString("192.168.4.1", cardX + 38, rowY + 10);
  uiResetFont();
  int cx, cy, r;
  portalRingGeom(cx, cy, r);
  portalDrawRing(tft, cx, cy, r, secsLeft);
  if (landscape) {
    tft.setFont(F_XS);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(UI_DIM, TFT_BLACK);
    tft.drawString("closes in", cx, cy - r - 10);
    uiResetFont();
  }
  int bx, by, bw, bh;
  portalSkipRect(bx, by, bw, bh);
  drawThemedButton(bx, by, bw, bh, "SKIP", getBtnFill(), getTextAccent());
  if (!landscape) laneConfigure(0, 0, 50, w, 44, laneSceneFor(ROLE_HOME_A), ROLE_HOME_A, false, true);
}

void portalUpdateSecondsOnly(int secsLeft) {
  int cx, cy, r;
  portalRingGeom(cx, cy, r);
  int s = r * 2 + 6;
  paintRegion(cx - s / 2, cy - s / 2, s, s, [&](SkiGfx &g, int bx, int by) {
    portalDrawRing(g, bx + s / 2, by + s / 2, r, secsLeft);
  });
}

// NON-BLOCKING: start portal UI then return; tickPortalCountdown() runs from loop()
void runPortalCountdown() {
  if (!apActive) return;
  portalStartMs = millis();
  portalLastSec = 60;
  portalCountdownActive = true;
  drawPortalCountdown(60);
  Serial.println("Portal countdown (non-blocking) start");
}

void tickPortalCountdown() {
  if (!portalCountdownActive) return;
  if (!apActive) {
    // SoftAP died — leave portal UI
    portalCountdownActive = false;
    currentScreen = HOME_SCREEN;
    drawHomeScreen();
    return;
  }

  unsigned long now = millis();
  // A browser that is still using the page keeps the hotspot open (it polls every 8 s).
  if (portalInUse(now) && now - portalStartMs > 1000) portalStartMs = now - 1000;
  unsigned long elapsed = now - portalStartMs;

  // ONLY way out (besides web /return): full 60s timeout
  // Touch SKIP disabled — was false-triggering and locking the UI on this CYD
  if (elapsed >= AP_DURATION) {
    portalCountdownActive = false;
    stopPortalAP();
    Serial.println("Portal timeout -> home");
    delay(50);
    currentScreen = HOME_SCREEN;
    drawHomeScreen();
    Serial.println("Home drawn");
    touchIgnoreUntilUp = true;
    return;
  }

  int secsLeft = (int)((AP_DURATION - elapsed + 999UL) / 1000UL);
  if (secsLeft < 0) secsLeft = 0;
  if (secsLeft != portalLastSec) {
    portalLastSec = secsLeft;
    portalUpdateSecondsOnly(secsLeft);
    Serial.printf("Portal %d\n", secsLeft);
  }

  // Serve web clients; do not call softAPgetStationNum here
  server.handleClient();

  if (returnToDevice) {
    returnToDevice = false;
    portalCountdownActive = false;
    stopPortalAP();
    currentScreen = HOME_SCREEN;
    drawHomeScreen();
    touchIgnoreUntilUp = true;
    return;
  }

  // SKIP: only the drawn button, only after 2s, only a real mapped tap.
  // Ghost IRQ / raw "touched" used to end the portal in ~1 second.
  if (elapsed < 2000) return;

  static unsigned long lastPoll = 0;
  static unsigned long downSince = 0;
  if (now - lastPoll < 40) return;
  lastPoll = now;

  int tx = 0, ty = 0;
  if (!getTouchMapped(tx, ty)) {
    downSince = 0;
    return;
  }

  int h = tft.height();
  int bx, by, btnW, btnH;
  portalSkipRect(bx, by, btnW, btnH);
  bool onSkip = (tx >= bx && tx <= bx + btnW && ty >= by - 4 && ty <= h - 1);
  if (!onSkip) {
    downSince = 0;
    return;
  }

  if (downSince == 0) downSince = now;
  if (now - downSince < 120) return;

  downSince = 0;
  portalCountdownActive = false;
  stopPortalAP();
  touchIgnoreUntilUp = true;
  Serial.println("Portal SKIP -> home");
  currentScreen = HOME_SCREEN;
  drawHomeScreen();
}

void stopPortalAP() {
  if (!apActive) return;
  WiFi.softAPdisconnect(true);
  apActive = false;
  apStations = 0;
  if (homeWifiConnected && WiFi.status() == WL_CONNECTED) {
    WiFi.mode(WIFI_STA);
    Serial.println("AP stopped — home WiFi still up");
  } else {
    portalServerStop();
    WiFi.disconnect();
    WiFi.mode(WIFI_OFF);          // radio silent until a run or Wi-Fi screen needs it (GPS-friendly)
    Serial.println("AP stopped, Wi-Fi radio off");
  }
}

void handlePortal() {
  // Serve web UI while AP is up OR while connected to home WiFi
  if (apActive || homeWifiConnected) {
    server.handleClient();
  }
  if (returnToDevice) {
    returnToDevice = false;
    stopPortalAP();
    currentScreen = HOME_SCREEN;
    drawHomeScreen();
    return;
  }
  // Auto-stop only when not in UI countdown (tickPortalCountdown owns that)
  static unsigned long apIdleFrom = 0;
  if (!apActive) apIdleFrom = 0;
  else if (portalInUse(millis()) || !apIdleFrom) apIdleFrom = millis();
  if (apActive && !portalCountdownActive && millis() - apIdleFrom >= AP_DURATION) {
    stopPortalAP();
  }
}

// ---------- Tab5 side panel (native 1280x720 resolution) ----------
// Drawn by the present task twice a second into the 320 px the 3x UI leaves free.
// Only reads globals; anything that needs I2C (battery) is cached by loop().
volatile int tab5BattPct = -1;
volatile int tab5BattMv = 0;
volatile bool tab5Charging = false;

// Rows and cards in the app's own typeface (native Saira), matching the main UI.
static const int PANEL_ROW = 40;
// Label left, value right, never overlapping: the value steps down a size when the row is
// tight, and is cut with ".." if it still does not fit.
static void panelRow(M5Canvas& g, int x, int& y, int w, const char* label, const char* value, uint16_t col) {
  int cy = y + PANEL_ROW / 2;
  g.setFont(F_L);
  g.setTextDatum(ML_DATUM);
  g.setTextColor(UI_MUTE);
  int lw = g.drawString(label, x, cy);
  int room = w - lw - 12;
  char v[40];
  snprintf(v, sizeof(v), "%s", value);
  g.setFont(skiNative(F_XS));
  if (g.textWidth(v) > room) g.setFont(F_L);
  while (strlen(v) > 2 && g.textWidth(v) > room) {
    size_t n = strlen(v);
    v[n - 3] = '.'; v[n - 2] = '.'; v[n - 1] = 0;
  }
  g.setTextDatum(MR_DATUM);
  g.setTextColor(col);
  g.drawString(v, x + w, cy);
  y += PANEL_ROW;
}

static int panelCard(M5Canvas& g, int x, int y, int w, int rows, const char* title, uint16_t col) {
  int h = 48 + rows * PANEL_ROW + 8;
  if (skiHud.on) {
    if (skiHud.cut == 0 && skiHud.radius > 0) {
      skiRoundFill(&g, x, y, w, h, skiHud.radius, UI_CARD);
      skiRoundLine(&g, x, y, w, h, skiHud.radius, skiHud.lw, blend565(UI_CARD, col, 130));
    } else {
      skiChamferFill(&g, x, y, w, h, skiHud.cut, UI_CARD);
      skiChamferLine(&g, x, y, w, h, skiHud.cut, skiHud.lw, blend565(UI_CARD, col, 130));
    }
    g.fillRect(x + skiHud.cut + 6, y, 40, skiHud.lw + 1, col);   // HUD: accent tab on the top edge
  } else {
    g.fillSmoothRoundRect(x, y, w, h, 18, UI_CARD);
    g.drawRoundRect(x, y, w, h, 18, blend565(UI_CARD, col, 90));
  }
  g.setFont(skiNative(F_XS));
  g.setTextDatum(ML_DATUM);
  g.setTextColor(col);
  g.drawString(title, x + 18, y + 26);
  return h;
}

void drawTab5Panel(M5Canvas& g, int w, int h) {
  bool land = h > w;                 // tall strip on the right in landscape
  if (skiHud.on) skiBgFill(&g, 0, 0, w, h, land ? tft.width() * 3 : 0, land ? 0 : tft.height() * 3, true);
  else g.fillScreen(TFT_BLACK);
  uint16_t acc = getAccent();
  char b[48];
  const int pad = 12, gap = 14;
  int colW = land ? w - 2 * pad : (w - 3 * pad) / 2;
  int x0 = pad, y = pad;
  g.drawFastVLine(0, 0, h, UI_LINE);   // divider from the main UI

  // header: wordmark + battery
  g.setFont(skiNative(&fonts::Orbitron_Light_24));
  g.setTextDatum(ML_DATUM);
  g.setTextColor(C565(255, 128, 0));
  g.drawString("SKI", x0, y + 26);
  g.setTextColor(UI_TEXT);
  g.drawString("rf", x0 + g.textWidth("SKI"), y + 26);
  if (tab5BattPct >= 0) snprintf(b, sizeof(b), "%d%%%s", tab5BattPct, tab5Charging ? " CHG" : "");
  else snprintf(b, sizeof(b), "USB");
  g.setFont(skiNative(F_XS));
  g.setTextDatum(MR_DATUM);
  g.setTextColor(tab5BattPct >= 0 && tab5BattPct < 15 ? C_BAD : UI_MUTE);
  g.drawString(b, land ? w - pad : w / 2 - pad / 2, y + 26);
  y += 52 + gap;

  // radios
  int rr = (unitRole != UNIT_SOLO ? 5 : 4) - (SKIRF_TAB5_5GHZ ? 0 : 1);
  int ch = panelCard(g, x0, y, colW, rr, "RADIOS", acc);
  int ry = y + 48, rx = x0 + 14, rw = colW - 28;
  const char* st24 = wdWifiFailed ? "FAILED" : (wdLocalScanning ? "SWEEP" : (wardriveActive ? "READY" : "IDLE"));
  snprintf(b, sizeof(b), "%s %d", st24, sessionWifi24Total);
  panelRow(g, rx, ry, rw, "2.4 GHZ", b, wdWifiFailed ? C_BAD : C_W24);
#if SKIRF_TAB5_5GHZ
  if (c5.linked()) snprintf(b, sizeof(b), "%s  %d", wdC5Scanning ? "SWEEP" : "LINK", sessionWifi5Total);
  else if (c5.rxBytes() == 0) snprintf(b, sizeof(b), "NO C5 0B");
  else snprintf(b, sizeof(b), "%s %luB", c5.everLinked() ? "LOST" : "NOISE", (unsigned long)c5.rxBytes());
  panelRow(g, rx, ry, rw, "5 GHZ", b, c5.linked() ? C_W5 : C_WARN);
#endif
  snprintf(b, sizeof(b), "%s %d", wdBleFailed ? "OFF" : "ON", sessionBleTotal);
  panelRow(g, rx, ry, rw, "BLE", b, wdBleFailed ? C_BAD : C_BLE);
  if (unitRole != UNIT_SOLO) {
    if (wardriveActive && meshOn) {
      if (unitRole == UNIT_CORE) snprintf(b, sizeof(b), "CORE  %d", meshNodeCount());
      else snprintf(b, sizeof(b), meshNodeLinked() ? "NODE LINKED" : "NODE SEARCH");
    } else snprintf(b, sizeof(b), "%s", unitRole == UNIT_CORE ? "CORE" : "NODE");
    panelRow(g, rx, ry, rw, "CLUSTER", b, (wardriveActive && meshFailed) ? C_BAD : acc);
  }
#if SKIRF_TAB5_5GHZ
  if (c5.brownouts()) snprintf(b, sizeof(b), "BROWNOUT x%lu", (unsigned long)c5.brownouts());
  else if (c5.linked()) snprintf(b, sizeof(b), "FW %s", c5.fw());
  else snprintf(b, sizeof(b), "G%d / G%d", SKIRF_C5_TX, SKIRF_C5_RX);
  panelRow(g, rx, ry, rw, "C5", b, c5.brownouts() ? C_WARN : UI_DIM);
#else
  c6FwLabel(b, sizeof(b));
  panelRow(g, rx, ry, rw, "C6 FW", b, c6FwState == 1 ? C_WARN : UI_DIM);
#endif
  y += ch + gap;

  // second column in portrait
  int x1 = land ? x0 : x0 + colW + pad;
  int y1 = land ? y : pad + 52 + gap;

  // GPS
  uint16_t gcol = gpsValid ? C_OK : C_WARN;
  int gh = panelCard(g, x1, y1, colW, 4, "GPS", gcol);
  ry = y1 + 48; rx = x1 + 14;
  snprintf(b, sizeof(b), "%s %d", gpsValid ? "FIX" : (gpsChars ? "SEARCH" : "NO DATA"), gpsValid ? gpsSats : gpsInView);
  panelRow(g, rx, ry, rw, "GPS", b, gcol);
  if (gpsValid) snprintf(b, sizeof(b), "%.5f", gpsLat); else snprintf(b, sizeof(b), "--");
  panelRow(g, rx, ry, rw, "LAT", b, UI_TEXT);
  if (gpsValid) snprintf(b, sizeof(b), "%.5f", gpsLng); else snprintf(b, sizeof(b), "--");
  panelRow(g, rx, ry, rw, "LON", b, UI_TEXT);
  snprintf(b, sizeof(b), "G%d %lu", gpsPinsSwapped ? gpsTxPin : gpsRxPin, (unsigned long)gpsBaudNow);
  panelRow(g, rx, ry, rw, "PORT", b, UI_DIM);
  y1 += gh + gap;

  if (!land) return;   // the portrait strip is only 320 px tall

  // run
  if (y1 + 48 + 3 * PANEL_ROW + 8 > h - pad) return;
  panelCard(g, x0, y1, colW, 3, wardriveActive ? "RECORDING" : "RUN", wardriveActive ? C_BAD : UI_MUTE);
  ry = y1 + 48; rx = x0 + 14;
  if (wardriveActive) {
    unsigned long t = (millis() - wdStartMs) / 1000;
    snprintf(b, sizeof(b), "%lu:%02lu:%02lu", t / 3600, (t / 60) % 60, t % 60);
  } else snprintf(b, sizeof(b), "--");
  panelRow(g, rx, ry, rw, "TIME", b, UI_TEXT);
  snprintf(b, sizeof(b), "%lu", (unsigned long)rowsLogged);
  panelRow(g, rx, ry, rw, "ROWS", b, UI_TEXT);
  snprintf(b, sizeof(b), "%lu", (unsigned long)(sessionWifiTotal + sessionBleTotal));
  panelRow(g, rx, ry, rw, "UNIQUE", b, acc);
}

// ---------- Boot splash ----------
void drawSplashText() {
  int w = tft.width(), h = tft.height();
  bool portrait = h > w;
  int cy = portrait ? h / 2 - 4 : h / 2;
  uint16_t acc = getAccent();
  // faint radar rings behind the wordmark
  for (int r = 26; r <= 96; r += 18) tft.drawCircle(w / 2, cy - 6, r, blend565(TFT_BLACK, acc, (uint8_t)(70 - r / 2)));
  tft.drawFastHLine(w / 2 - 100, cy - 6, 200, blend565(TFT_BLACK, acc, 30));
  tft.setFont(&fonts::Orbitron_Light_32);
  int skiW = tft.textWidth("SKI"), rfW = tft.textWidth("rf");
  int x0 = (w - skiW - rfW) / 2;
  tft.setTextDatum(BL_DATUM);
  tft.setTextColor(C565(255, 128, 0));
  tft.drawString("SKI", x0, cy + 4);
  tft.setTextColor(TFT_WHITE);
  tft.drawString("rf", x0 + skiW, cy + 4);
  tft.setFont(F_M);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(UI_TEXT);
  tft.drawString("W A R D R I V E R", w / 2, cy + 12);
  int lw = 150;
  for (int i = 0; i < lw; i++) {
    int d = abs(i - lw / 2);
    tft.drawPixel((w - lw) / 2 + i, cy + 36, blend565(TFT_BLACK, acc, (uint8_t)(255 - d * 255 / (lw / 2))));
  }
  uiResetFont();
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(UI_MUTE);
  tft.drawString(SKIRF_TAB5_5GHZ ? SKIRF_VERSION "   TAB5  2.4 + 5 GHz  BLE" : SKIRF_VERSION "   TAB5  2.4 GHz  BLE", w / 2, cy + 43);
  tft.drawString(SKIRF_BUILD, w / 2, cy + 56);
  if (bootResetNote) {
    tft.setTextColor(C_WARN, TFT_BLACK);
    tft.drawString(bootResetNote, w / 2, cy + 70);
  }
  uiResetFont();
}

void runSplash(unsigned long ms) {
  paletteRefresh();
  tft.fillScreen(TFT_BLACK);
  int w = tft.width(), h = tft.height();
  bool portrait = h > w;
  drawSplashText();
  bootSplashActive = true;
  int ya = portrait ? 34 : 2, yb = portrait ? h - 84 : h - 46;
  laneConfigure(0, 0, ya, w, 44, laneSceneFor(ROLE_SPLASH_A), ROLE_SPLASH_A, false, true);
  laneConfigure(1, 0, yb, w, 44, laneSceneFor(ROLE_SPLASH_B), ROLE_SPLASH_B, false, false);
  for (int i = 0; i < 2; i++) {
    if (!lanes[i].on) continue;
    if (lanes[i].scene != SC_ROAD) continue;
    laneSetupActor(lanes[i]);
    lanes[i].a.speed *= 1.7f;
    lanes[i].a.x += lanes[i].a.right ? 30 : -30;
  }
  unsigned long t0 = millis();
  while (millis() - t0 < ms) {
    updateCarAnimation();
    delay(4);
  }
  lanesStop();
  bootSplashActive = false;
}

// ---------- TLS memory ----------
// A TLS connection (WiGLE / WDGWars uploads) needs 40-50 KB, and with Wi-Fi, the display
// and the SD card running the chip's internal RAM has less than that left. mbedTLS lets the
// firmware supply its allocator: blocks of 512 bytes or more go to the 8 MB PSRAM, small
// ones stay internal (the same as ESP-IDF's CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC option).
#ifndef SKIRF_HOST_PREVIEW
static void* tlsCalloc(size_t n, size_t size) {
  void* p = nullptr;
  if (n * size >= 512) p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!p) p = heap_caps_calloc(n, size, MALLOC_CAP_8BIT);
  return p;
}
static void tlsFree(void* p) { heap_caps_free(p); }
#endif

// ---------- setup() ----------
void setup() {
  Serial.begin(115200);
  Serial.println("[TAB5] SKIrf Wardriver " SKIRF_VERSION "  " SKIRF_BUILD);
  switch (esp_reset_reason()) {     // why the last session ended, if it was not a normal start
    case ESP_RST_PANIC:    bootResetNote = "Last restart: crash (panic)"; break;
    case ESP_RST_INT_WDT:  bootResetNote = "Last restart: interrupt watchdog"; break;
    case ESP_RST_TASK_WDT: bootResetNote = "Last restart: task watchdog"; break;
    case ESP_RST_WDT:      bootResetNote = "Last restart: watchdog"; break;
    case ESP_RST_BROWNOUT: bootResetNote = "Last restart: power dip (brownout)"; break;
    default: break;
  }
  static char noteBuf[64];
  if (bootResetNote && skiCrumbMagic == 0x5C1C0DE5 && skiCrumb[0]) {
    skiCrumb[sizeof(skiCrumb) - 1] = 0;
    snprintf(noteBuf, sizeof(noteBuf), "%s at %s", bootResetNote, skiCrumb);
    bootResetNote = noteBuf;
  }
  CRUMB("boot");
  if (bootResetNote) Serial.printf("[TAB5] %s\n", bootResetNote);
  delay(200);
  Serial.println("\n=== WARDRIVER BOOT ===");
  fileNames = psStringArray(MAX_LOG_FILES);
  upJobFiles = psStringArray(MAX_LOG_FILES);
#ifndef SKIRF_HOST_PREVIEW
  if (ESP.getPsramSize() > 0) mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree);
#endif

  // Tab5: M5Unified brings up the MIPI-DSI panel, GT911 touch, speaker and the IO expanders
  {
    auto cfg = M5.config();
    cfg.serial_baudrate = 0;        // Serial already started above
    cfg.output_power = true;        // EXT 5 V on: PORT.A (GPS), Ext.Port and M5-Bus
    cfg.internal_imu = false;
    cfg.internal_mic = false;
    M5.begin(cfg);
    M5.Power.setExtOutput(true);
    M5.Speaker.setVolume(96);
  }
  tft.init();
  initFonts();
  tft.setRotation(0);
  tft.setBrightness(255);
  tft.fillScreen(TFT_BLACK);
  Serial.printf("Display %dx%d rot=%d\n", tft.width(), tft.height(), tft.getRotation());


  delay(80);
  loadLogStoreMode();
  openLogFS();          // SD if present, else internal flash (Settings > Storage)
  loadHomeWifi();

  loadGpsPins();
  gpsLastHuntMs = millis();
  gpsOpenPort(gpsRxPin, gpsTxPin, 9600);

  // 5 GHz radio (ESP32-C5) on the Ext.Port; harmless if nothing is connected
#if SKIRF_TAB5_5GHZ
  c5.begin(SKIRF_C5_RX, SKIRF_C5_TX);
  c5.setCountry(SKIRF_WIFI_COUNTRY);
#endif
  skiPanelDraw = drawTab5Panel;

  calLoaded = loadCalibration();
  meshLoadPrefs();        // Solo / Core / Node and the known nodes
  if (calLoaded && lgfxCalOk) tft.setTouchCalibrate(lgfxCal);
  applyTransportProfile(WD_XPORT_CAR);
  // Respect saved orientation (0/1/2/3). Do NOT force portrait — that
  // overwrote landscape choices after orientation + calibration.
  if (preferredRotation < 0 || preferredRotation > 3) preferredRotation = 0;
  tft.setRotation(preferredRotation);
  Serial.printf("Boot rotation=%d  %dx%d  calLoaded=%d\n",
                preferredRotation, tft.width(), tft.height(), (int)calLoaded);

  if (calLoaded) {
    setBrightness(brightness);
  } else {
    // First boot on the Tab5: landscape (960x720 UI + side panel), nothing to calibrate
    preferredRotation = 1;
    runCalibration();   // just saves the settings
    setBrightness(brightness);
  }
  tft.setRotation(preferredRotation);

  loadRecords();
  randomSeed(esp_random());
  paletteRefresh();   // theme (HUD by default) in place before the first frame
  skiClearHook = pageClear;
  runSplash(2800);

  // No portal hotspot at boot any more: start it from Settings when needed.
  // Bring up the link to the C6 (no AP) so its firmware can be checked.
  if (!hostedIsInitialized()) hostedInitWiFi();
  c6FwRefresh();   // Tab5: log whether the C6's ESP-Hosted firmware matches this build
  huntC6.begin();  // Tab5: is HUNTR/SEEKR's C6 radio firmware on the C6? (it answers a ping)

  // Only force calibration if none is saved
  if (!calLoaded) {
    Serial.println("No calibration saved — running touch cal...");
    runCalibration();  // saves + restarts
  }

  if (!portalCountdownActive) {
    currentScreen = HOME_SCREEN;
    drawHomeScreen();
    Serial.println("=== READY ===");
  } else {
    Serial.println("=== READY (portal active) ===");
  }
}

// ---------- loop(): touch dispatch for every screen ----------
void loop() {
  CRUMB("loop");
  huntC6.tick();
  if (upJobPending && (long)(millis() - upJobAt) >= 0) { server.handleClient(); runUploadJob(); return; }
  // Serial: press 'c' + Enter to force touch calibration anytime
  if (Serial.available()) {
    char c = (char)Serial.read();
    if (c == 'c' || c == 'C') {
      Serial.println("Serial: force calibration");
      runCalibration();
    }
  }

  // Portal countdown must run even if WiFi/touch is slow elsewhere
  if (portalCountdownActive) {
    readGPS();            // keep the GPS link drained while the portal is up
    tickPortalCountdown();
    if (portalCountdownActive) updateCarAnimation();
    delay(10);
    return;
  }

  readGPS();
  handlePortal();
  maintainHomeWifi();

  if (wardriveActive) {
    meshSetBusy(scanPhase != 0);                 // a Node keeps off the cluster channel while it scans
    meshTick();
    if (unitRole == UNIT_CORE) coreDrain();
  }
  if (meshRosterDirty) { meshRosterDirty = false; meshSavePrefs(); }
  clusterScreenTick();
  if (wardriveActive && (millis() - lastUiTouchMs > 350)) pumpWardriveScan();

  static unsigned long last1Hz = 0;
  if (millis() - last1Hz >= 1000) {
    last1Hz = millis();
    wdTrackDistance();
    {   // Tab5 battery for the side panel (I2C stays on this task)
      static uint8_t bt = 0;
      if (++bt >= 5) {
        bt = 0;
        int mv = M5.Power.getBatteryVoltage();
        tab5BattMv = mv;
        tab5BattPct = mv > 3000 ? M5.Power.getBatteryLevel() : -1;
        tab5Charging = M5.Power.isCharging() == m5::Power_Class::is_charging;
      }
    }
    // Wi-Fi off whenever nothing uses it: the ESP32-C5's radio sits next to the GPS antenna,
    // and an idle-but-on radio is still noise the GPS has to dig through for its first fix.
    {
      // This includes a home-network connection: it stays up only while a Wi-Fi screen is open
      // (plus 20 s); uploads join the network again by themselves when they need it.
      static unsigned long wifiNeededMs = 0;
      bool wifiScreen = (currentScreen == WIFI_SCREEN || currentScreen == WIFI_SCAN_SCREEN || currentScreen == WIFI_PASS_SCREEN || currentScreen == GAME_STATS_SCREEN);
      if (wifiScreen || wardriveActive || apActive) wifiNeededMs = millis();
      // the portal page on the home network: keep Wi-Fi up for 2 minutes after joining, and
      // while a browser uses the page (it polls every 8 s)
      if (homeWifiConnected && ((homeLanGraceMs && millis() - homeLanGraceMs < 120000) ||
                                (portalLastHitMs && millis() - portalLastHitMs < 30000))) wifiNeededMs = millis();
      if (!wardriveActive && !apActive && !wifiScreen && millis() - wifiNeededMs > 20000 && WiFi.getMode() != WIFI_OFF) {
        if (homeWifiConnected) WiFi.disconnect(true);
        portalServerStop();
        WiFi.mode(WIFI_OFF);
        homeWifiConnected = false; homeWifiIP = ""; userWantsHomeWifi = false;
        Serial.println("Wi-Fi radio off (idle)");
      }
    }
    // live hints on the Home tiles (REC count, GPS lock)
    if (currentScreen == HOME_SCREEN) {
      static String lastHints = "";
      char h0[40], h1[40];
      homeHint(0, h0, sizeof(h0));
      h1[0] = 0;
      String hs = String(h0) + "|" + h1;
      if (hs != lastHints) {
        if (lastHints.length()) drawHomePrimary();
        lastHints = hs;
      }
    }
  }

  if (millis() - lastGPSUpdate >= 400) {
    if (currentScreen == GPS_SCREEN) updateGPSScreen();
    lastGPSUpdate = millis();
  }

  if (currentScreen == HOME_SCREEN) updateHomeStatusBar(false);
  if (currentScreen == WARDRIVING_SCREEN) wdUiTick();
  drawTitleStatus(false);

  // Sprite lanes (self-throttled to ~20-25 fps)
  updateCarAnimation();

  int tx = 0, ty = 0;
  bool touching = getTouchMapped(tx, ty);

  // After navigation, ignore until the finger fully lifts.
  // Do NOT time out while still down — that was "tap goes so fast it reverts".
  static unsigned long lastLiftMs = 0;
  if (touchIgnoreUntilUp) {
    if (!touching) {
      touchIgnoreUntilUp = false;
      lastLiftMs = millis();
    } else {
      touching = false;
    }
  }
  // Dead time after a lift so the same tap cannot chain into the next page
  if (touching && lastLiftMs && (millis() - lastLiftMs < 220)) {
    touching = false;
  }

  static unsigned long touchDownAt = 0;
  static bool holdFired = false;
  if (touching && !wasTouching) {
    touchDownAt = millis();
    holdFired = false;
  }
  bool edgePress = touching && !wasTouching;
  // holdPress only for continuous controls (brightness slider)
  bool holdPress = touching && wasTouching && !holdFired && (millis() - touchDownAt > 50);
  if (holdPress) holdFired = true;

  int debounceNeed = (currentScreen == WIFI_PASS_SCREEN) ? 20 : DEBOUNCE_DELAY;
  // Navigation = rising edge only (one action per tap)
  bool menuPress = edgePress;
  if (currentScreen == BRIGHTNESS_SCREEN)
    menuPress = edgePress || holdPress;

  if (currentScreen == SETTINGS_SCREEN) settingsTouch(touching, tx, ty);
  scrollListsTouch(touching, tx, ty);

  if (currentScreen == WIFI_PASS_SCREEN) {
    static bool kbDown = false;
    static int kbDownX = 0, kbDownY = 0;
    int w = tft.width();
    int h = tft.height();
    int fieldY, fieldH, gridY, keyH, keyGap, actY, actH, joinY, joinH, cols;
    wifiPassKbGeom(fieldY, fieldH, gridY, keyH, keyGap, actY, actH, joinY, joinH, cols);
    int keyW = (w - 8) / cols;

    if (touching && !kbDown) {
      kbDown = true;
      kbDownX = tx;
      kbDownY = ty;
    }
    if (!touching && kbDown) {
      kbDown = false;
      int x = kbDownX, y = kbDownY;
      bool acted = false;
      const char* keys = wifiPassActiveKeys();
      int nkeys = strlen(keys);
      int startX = (w - keyW * cols) / 2;
      for (int i = 0; i < nkeys && i < cols * 2; i++) {
        int r = i / cols, c = i % cols;
        int kx = startX + c * keyW;
        int ky = gridY + r * (keyH + keyGap);
        if (x >= kx && x < kx + keyW && y >= ky && y < ky + keyH) {
          if (pendingPass.length() < 63) pendingPass += keys[i];
          drawWifiPassScreen();
          beep(1, 10);
          acted = true;
          break;
        }
      }
      if (!acted) {
        int nAct = 7;
        int aw = (w - 10) / nAct;
        for (int i = 0; i < nAct; i++) {
          int ax0 = 5 + i * aw;
          if (x >= ax0 && x < ax0 + aw && y >= actY && y < actY + actH) {
            if (i == 0) { if (pendingPass.length() < 63) pendingPass += ' '; }
            else if (i == 1) {
              if (kbMode != 0) { kbMode = 0; kbPage = 0; }
              else kbUpperCase = !kbUpperCase;
            } else if (i == 2) { kbMode = 1; kbPage = 0; }
            else if (i == 3) { kbMode = 2; kbPage = 0; }
            else if (i == 4) { if (kbMode == 0) kbPage = 0; }
            else if (i == 5) { if (kbMode == 0) kbPage = 1; }
            else if (i == 6) { if (pendingPass.length()) pendingPass.remove(pendingPass.length() - 1); }
            drawWifiPassScreen();
            beep(1, 12);
            acted = true;
            break;
          }
        }
      }
      if (!acted && y >= joinY && y <= h - 1) {
        int jw = (w - 18) / 2;
        // Dead zone in the middle so JOIN cannot fire BACK
        if (x >= 6 && x <= 6 + jw - 8) {
          homeSSID = pendingSSID;
          homePass = pendingPass;
          saveHomeWifi();
          showWdgStatusScreen("Connecting...", homeSSID.c_str(), "Please wait", -1, 0, "WIFI");
          bool ok = tryConnectHomeWifi(18000);
          if (ok) {
            showWdgStatusScreen("Connected!", WiFi.localIP().toString().c_str(), "Saved as home WiFi", -1, 0, "WIFI");
            beep(2, 40);
            delay(2200);
            currentScreen = WIFI_SCREEN;
            drawWifiScreen();
          } else {
            showWdgStatusScreen("Connect failed", homeSSID.c_str(), wifiFailReason.c_str(), -1, 0, "WIFI");
            delay(2800);
            drawWifiPassScreen();
          }
          touchIgnoreUntilUp = true;
        } else if (x >= 6 + jw + 8) {
          currentScreen = WIFI_SCAN_SCREEN;
          drawWifiScanScreen();
          beep(1, 25);
          touchIgnoreUntilUp = true;
        }
      }
    }
    if (!touching) kbDown = false;
  }

  if (menuPress && (millis() - lastTouchTime >= (unsigned long)debounceNeed)) {
    {
      lastTouchTime = millis();
      int w = tft.width();
      int h = tft.height();

      if (currentScreen == HOME_SCREEN) {
        int tile = homeTileHit(tx, ty);
        if (tile == 0) {
          // mid-session: jump straight back to the live dashboard
          currentScreen = wardriveActive ? WARDRIVING_SCREEN : WD_MODE_SCREEN;
          if (wardriveActive) drawWardrivingScreen(); else drawWdModeScreen();
          beep(1, 35);
          touchIgnoreUntilUp = true;
        } else if (tile == 1) {
          currentScreen = GPS_SCREEN;
          drawGPSScreen();
          beep(1, 35);
          touchIgnoreUntilUp = true;
        } else if (tile == 2) {
          loadCsvFileList();
          filesReturnTo = HOME_SCREEN;
          currentScreen = FILES_SCREEN;
          drawFilesScreen();
          beep(1, 35);
          touchIgnoreUntilUp = true;
        } else if (tile == 3) {
          currentScreen = SETTINGS_SCREEN;
          settingsScroll = 0;
          drawSettingsScreen();
          beep(1, 35);
          touchIgnoreUntilUp = true;
        } else if (tile >= 4 && tile <= 6 && !wardriveActive) {   // Cockpit: pick the profile right here
          applyTransportProfile(tile - 4);
          saveCalibration();
          drawHomeScreen();
          touchIgnoreUntilUp = true;
        }
      }
      else if (currentScreen == SUMMARY_SCREEN) {
        Rect d = summaryDoneRect();
        if (ty >= d.y - 8) {
          currentScreen = WARDRIVING_SCREEN;
          drawWardrivingScreen();
          beep(1, 35);
          touchIgnoreUntilUp = true;
        }
      }
      else if (currentScreen == WD_MODE_SCREEN) {
        int h = tft.height();
        lastUiTouchMs = millis();
        if (ty >= h - 48 && tx <= 110) {
          currentScreen = HOME_SCREEN;
          drawHomeScreen();
          beep(1, 35);
          touchIgnoreUntilUp = true;
        } else {
          int picked = -1;
          for (int i = 0; i < 3; i++) {
            int x, y, bw, bh;
            wdModeTileRect(i, x, y, bw, bh);
            if (tx >= x - 4 && tx <= x + bw + 4 && ty >= y - 3 && ty <= y + bh + 3) { picked = i; break; }
          }
          {
            if (picked >= 0) {
              applyTransportProfile(picked);
              currentScreen = WARDRIVING_SCREEN;
              drawWardrivingScreen();
              beep(2, 35);
              touchIgnoreUntilUp = true;
            }
          }
        }
      }
      else if (currentScreen == WARDRIVING_SCREEN) {
        wardriveTap(tx, ty);
      }
      else if (currentScreen == GPS_SCREEN) {
        if (tx >= 2 && tx <= 110 && ty >= h-50 && ty <= h-1) {
          currentScreen = HOME_SCREEN;
          drawHomeScreen();
          beep(1, 35);
        }
      }
      else if (currentScreen == WIFI_SCAN_SCREEN) {
        int w = tft.width();
        int h = tft.height();
        int navW = (w - 24) / 2;
        int navY = h - 40;

        if (tx >= 8 && tx <= 8 + navW && ty >= navY && ty <= navY + 34) {
          currentScreen = WIFI_SCREEN;
          drawWifiScreen();
          beep(1, 25);
        } else if (tx >= 16 + navW && tx <= w - 8 && ty >= navY && ty <= navY + 34) {
          doWifiScan();
          drawWifiScanScreen();
          beep(1, 25);
        }
      }
      else if (currentScreen == WIFI_SCREEN) {
        int w = tft.width();
        int h = tft.height();
        bool landscape = (w > h);
        int navH = landscape ? 36 : 34;
        int navY = h - navH - 6;
        int btnH = landscape ? 40 : 44;
        int btnY = navY - btnH - 8;
        int btnW = (w - 24) / 2;
        int gap = 8;
        int x0 = 8;
        int x1 = x0 + btnW + gap;
        int navW = (w - 24) / 2;
        int pad = 8;

        // BACK
        if (tx >= 0 && tx <= 8 + navW + pad && ty >= navY - pad && ty <= h - 1) {
          currentScreen = SETTINGS_SCREEN;
          drawSettingsScreen();
          beep(1, 30);
          touchIgnoreUntilUp = true;
        }
        // CHOOSE NET → scan / pick network
        else if (tx >= 16 + navW - pad && tx <= w - 1 && ty >= navY - pad && ty <= h - 1) {
          doWifiScan();
          currentScreen = WIFI_SCAN_SCREEN;
          drawWifiScanScreen();
          beep(1, 30);
          touchIgnoreUntilUp = true;
        }
        // CONNECT
        else if (tx >= x0 - pad && tx <= x0 + btnW + pad && ty >= btnY - pad && ty <= btnY + btnH + pad) {
          if (homeSSID.length() == 0) {
            showWdgStatusScreen("No saved WiFi", "Use CHOOSE NET", "or set in portal", -1, 0, "WIFI");
            delay(2500);
            drawWifiScreen();
          } else {
            showWdgStatusScreen("Connecting...", homeSSID.c_str(), "Please wait", -1, 0, "WIFI");
            bool ok = tryConnectHomeWifi(15000);
            if (ok) {
              showWdgStatusScreen("Connected!", WiFi.localIP().toString().c_str(), "You can upload files", -1, 0, "WIFI");
              beep(2, 40);
              delay(2500);
            } else {
              showWdgStatusScreen("Connect failed", homeSSID.c_str(), wifiFailReason.c_str(), -1, 0, "WIFI");
              beep(1, 80);
              delay(2800);
            }
            drawWifiScreen();
          }
          touchIgnoreUntilUp = true;
        }
        // DISCONNECT
        else if (tx >= x1 - pad && tx <= x1 + btnW + pad && ty >= btnY - pad && ty <= btnY + btnH + pad) {
          userWantsHomeWifi = false;
          WiFi.disconnect(true);
          WiFi.mode(WIFI_OFF);
          homeWifiConnected = false;
          homeWifiIP = "";
          beep(1, 30);
          drawWifiScreen();
          touchIgnoreUntilUp = true;
        }
      }
      

      else if (currentScreen == GAME_STATS_SCREEN) {
        int w = tft.width();
        int h = tft.height();
        if (tx >= 5 && tx <= 100 && ty >= h - 40 && ty <= h - 4) {
          currentScreen = SETTINGS_SCREEN;
          drawSettingsScreen();
          beep(1, 30);
          touchIgnoreUntilUp = true;
        } else if (tx >= 8 + 100 && ty >= h - 40 && ty <= h - 4) {
          beep(1, 25);
          touchIgnoreUntilUp = true;
          gameStatsScroll = 0;
          drawGameStatsScreen(true);
        }
      }

      else if (currentScreen == UNIT_SCREEN) {
        if (ty >= tft.height() - 48 && tx <= 110) {
          currentScreen = SETTINGS_SCREEN; drawSettingsScreen(); beep(1, 30); touchIgnoreUntilUp = true;
        }
      }
      else if (currentScreen == CLUSTER_SCREEN) {
        if (ty >= tft.height() - 48 && tx <= 110) {
          currentScreen = UNIT_SCREEN; drawUnitScreen(); beep(1, 25); touchIgnoreUntilUp = true;
        }
      }
      else if (currentScreen == PRO_SCREEN) {
        int w = tft.width();
        int h = tft.height();
        if (ty >= h - 48 && tx <= 110) {
          currentScreen = SETTINGS_SCREEN;
          drawSettingsScreen();
          beep(1, 30);
          touchIgnoreUntilUp = true;
        }
      }

      else if (currentScreen == PRO_SESSION_SCREEN) {
        int h = tft.height();
        if (ty >= h - 48 && tx <= 110) {
          currentScreen = PRO_SCREEN;
          drawProScreen();
          beep(1, 25);
          touchIgnoreUntilUp = true;
        }
      }

      else if (currentScreen == DISCLAIMER_SCREEN) {
        int w = tft.width();
        int h = tft.height();
        if (tx >= 8 && tx <= 118 && ty >= h - 40 && ty <= h - 6) {
          currentScreen = SETTINGS_SCREEN;
          drawSettingsScreen();
          beep(1, 30);
        }
      }
      else if (currentScreen == FILES_SCREEN) {
        int w = tft.width();
        int h = tft.height();
        int listTop, listBottom, rowH, rowX, rowW, ax, dockY, viewRows;
        filesGeom(listTop, listBottom, rowH, rowX, rowW, ax, dockY, viewRows);
        int gap = 6;
        int dw = (w - 24 - 2 * gap) / 3;
        int y1 = dockY;
        int bh = 32;

        if (false) {
        } else if (ty >= y1 && ty <= y1 + bh) {
          int slot = -1;
          if (tx >= 8 && tx < 12 + dw + gap / 2) slot = 0;
          else if (tx < 12 + 2 * dw + gap + gap / 2) slot = 1;
          else if (tx <= w - 8) slot = 2;
          if (slot == 0) {
            bool allOn = (fileBrowserCount > 0 && filesSelectedCount() == fileBrowserCount);
            for (int i = 0; i < fileBrowserCount; i++) fileSelected[i] = !allOn;
            fileArmDelete = 0;
            drawFilesScreen();
            beep(1, 22);
          } else if (slot == 1) {
            fileArmDelete = 0;
            filesUploadSelected(true, false);
            beep(1, 35);
          } else if (slot == 2) {
            fileArmDelete = 0;
            filesUploadSelected(false, true);
            beep(1, 35);
          }
        } else if (ty >= h - 40 && tx >= 8 + 100) {
          if (filesSelectedCount() == 0) {
            filesShowMsg("Nothing selected", "Tap files or ALL first");
          } else if (fileArmDelete != 1) {
            fileArmDelete = 1;
            drawFilesScreen();
            beep(2, 30);
          } else {
            fileArmDelete = 0;
            filesDeleteSelected();
            beep(1, 35);
          }
        } else if (ty >= h - 40 && tx <= 100) {
          fileArmDelete = 0;
          currentScreen = filesReturnTo;
          if (filesReturnTo == HOME_SCREEN) drawHomeScreen(); else drawSettingsScreen();
          beep(1, 30);
        }
      }

      else if (currentScreen == STORAGE_SCREEN) { storageTouch(tx, ty); }
      else if (currentScreen == GPS_PINS_SCREEN) {
        int w = tft.width();
        int h = tft.height();
        int hintY, boxY, boxH, bw, stepY, stepH, presetY, pw, ph, saveY, saveH, pGap;
        gpsPinsGeom(hintY, boxY, boxH, bw, stepY, stepH, presetY, pw, ph, saveY, saveH, pGap);
        int stepW = (w - 24) / 2;

        if (tx >= 8 + 100 && ty >= saveY && ty <= saveY + saveH) {
          saveGpsPinsAndRestart();
        } else if (tx >= 5 && tx <= 100 && ty >= h - 40 && ty <= h - 2) {
          currentScreen = SETTINGS_SCREEN;
          drawSettingsScreen();
          beep(1, 40);
        } else if (tx >= 8 && tx <= 8 + bw && ty >= boxY && ty <= boxY + boxH) {
          gpsEditFocusRx = true;
          drawGpsPinsScreen();
          beep(1, 20);
        } else if (tx >= 16 + bw && tx <= 16 + 2 * bw && ty >= boxY && ty <= boxY + boxH) {
          gpsEditFocusRx = false;
          drawGpsPinsScreen();
          beep(1, 20);
        } else if (tx >= 8 && tx <= 8 + stepW && ty >= stepY && ty <= stepY + stepH) {
          if (gpsEditFocusRx) gpsPinEditRx--; else gpsPinEditTx--;
          gpsPinsClampEdit();
          drawGpsPinsScreen();
          beep(1, 15);
        } else if (tx >= 16 + stepW && tx <= 16 + 2 * stepW && ty >= stepY && ty <= stepY + stepH) {
          if (gpsEditFocusRx) gpsPinEditRx++; else gpsPinEditTx++;
          gpsPinsClampEdit();
          drawGpsPinsScreen();
          beep(1, 15);
        } else {
          for (int i = 0; i < 4; i++) {
            int col = i % 2, row = i / 2;
            int x = 8 + col * (pw + 8);
            int y = presetY + row * (ph + pGap);
            if (tx >= x && tx <= x + pw && ty >= y && ty <= y + ph) {
              gpsPinEditRx = gpsPresetRx[i];
              gpsPinEditTx = gpsPresetTx[i];
              drawGpsPinsScreen();
              beep(1, 25);
              break;
            }
          }
        }
      }

      else if (currentScreen == BRIGHTNESS_SCREEN) {
        int cardY, cardH, sliderY, presetY, presetH;
        brightGeom(cardY, cardH, sliderY, presetY, presetH);
        if (tx >= 5 && tx <= 95 && ty >= h-40 && ty <= h-5) {
          saveCalibration();
          currentScreen = SETTINGS_SCREEN;
          drawSettingsScreen();
          beep(1, 60);
        } else if (ty >= presetY - 3 && ty <= presetY + presetH + 3) {
          int gap = 6, pw = (w - 16 - 2 * gap) / 3;
          int i = (tx - 8) / (pw + gap);
          if (i >= 0 && i < 3) {
            setBrightness(brightPresets[i]);
            drawBrightnessScreen();
            beep(1, 25);
          }
        }
      }
      
      else if (currentScreen == UI_COLOR_SCREEN) {
        if (tx >= 5 && tx <= 110 && ty >= h - 45 && ty <= h - 2) {
          currentScreen = SETTINGS_SCREEN;
          drawSettingsScreen();
          beep(1, 60);
        }
      }
      else if (currentScreen == ORIENTATION_SCREEN) {
        int btnW, btnH, gap, startY, col0, col1;
        orientationBtnGeom(btnW, btnH, gap, startY, col0, col1);
        bool hit = false;
        for (int i = 0; i < 4; i++) {
          int col = i % 2;
          int row = i / 2;
          int x = (col == 0) ? col0 : col1;
          int y = startY + row * (btnH + gap);
          int pad = 10;
          if (tx >= x - pad && tx <= x + btnW + pad && ty >= y - pad && ty <= y + btnH + pad) {
            applyOrientation(i);  // 0,90,180,270 -> rot 0..3
            hit = true;
            break;
          }
        }
        if (!hit && tx >= 5 && tx <= 95 && ty >= h-40 && ty <= h-5) {
          currentScreen = SETTINGS_SCREEN;
          drawSettingsScreen();
          beep(1, 60);
        }
      }
    }
  }

  // Wardrive buttons are edge-only (see menuPress). No hold-repeat.


  // Continuous brightness slider drag (while finger is down)
  if (touching && currentScreen == BRIGHTNESS_SCREEN) {
    int w = tft.width();
    int sw = min(280, w - 40);
    int cardY, cardH, sliderY, presetY, presetH;
    brightGeom(cardY, cardH, sliderY, presetY, presetH);
    if (tx >= 8 && tx <= w - 8 && ty >= sliderY - 22 && ty <= sliderY + 30) {
      int v = map(constrain(tx, 20, 20 + sw), 20, 20 + sw, 12, 255);
      if (abs(v - brightness) >= 2) {
        setBrightness(v);
        drawBrightnessValue();
        drawSlider(20, sliderY, sw, 14, 12, 255, brightness, getAccent());
      }
    }
  }

  // Emergency: hold a finger ~3s on an empty part of HOME → touch calibration
  static unsigned long homeHoldStart = 0;
  int rawX = 0, rawY = 0;
  bool rawDown = c5RawTouch(rawX, rawY);
  if (touchIgnoreUntilUp) {
    homeHoldStart = 0;
  } else if (false && currentScreen == HOME_SCREEN && rawDown) {   // Tab5: capacitive, no calibration gesture
    if (homeHoldStart == 0) homeHoldStart = millis();
    else if (millis() - homeHoldStart > 3000) {
      homeHoldStart = 0;
      touchIgnoreUntilUp = true;
      beep(3, 40);
      runCalibration();
      touchIgnoreUntilUp = true;
    }
  } else {
    homeHoldStart = 0;
  }

  wasTouching = touching;
  delay(1);
}
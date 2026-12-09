/*
 * ============================================================
 *  SKIrf C5 RADIO  -  5 GHz sidecar for the SKIrf Wardriver on the M5Stack Tab5
 * ============================================================
 *  Copyright (C) 2026 SKIrf Labs.
 *  This program is free software: you can redistribute it and/or modify it
 *  under the terms of the GNU General Public License as published by the
 *  Free Software Foundation, either version 3 of the License, or (at your
 *  option) any later version. It comes with NO WARRANTY. See ../../LICENSE.
 *  SPDX-License-Identifier: GPL-3.0-or-later
 *
 *  The Tab5's own radio (ESP32-C6) is 2.4 GHz only. Flash this onto any ESP32-C5 board
 *  (the NM-CYD-C5 works: its GPS connector becomes the link) and wire it to the Tab5:
 *
 *      Tab5 M5-Bus pin 23, G47 (TX)  ->  C5 GPIO 4 (LINK_RX)   (CYD: GPS header pin 4)
 *      Tab5 M5-Bus pin 22, G48 (RX)  <-  C5 GPIO 5 (LINK_TX)   (CYD: GPS header pin 5)
 *      Tab5 GND (M5-Bus pin 1)        --  C5 GND
 *  (The Tab5 tries both wire orders, so swapped wires still link.)
 *      Power the C5 from its own USB-C (the Tab5's USB-A port works).
 *
 *  The Tab5 asks for a sweep; this board runs it on the channels asked for (normally
 *  5 GHz only, while the Tab5's C6 sweeps 2.4 GHz at the same time) and sends every
 *  access point back as one text line. Protocol: src/SKIrf_WARDRIVER_TAB5/SKIrf_C5Link.h
 *
 *  It is also the Tab5's ESP-NOW radio for cluster mode (Core / Node): the ESP32-P4 has no
 *  ESP-NOW, so the Tab5 passes cluster frames through here. Between sweeps this board sits
 *  on the cluster channel (6). Other units see THIS board's MAC as the Tab5's.
 *
 *  Arduino: Tools > Board "ESP32C5 Dev Module" (esp32 by Espressif 3.3.x).
 *  With SKIRF_C5R_CYD_SCREEN 1 the CYD's screen shows the link status (needs LovyanGFX);
 *  set it to 0 for a bare C5 board (XIAO ESP32-C5, DevKitC-1, ...).
 * ============================================================
 */
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_now.h>

#define C5R_FW            "1.2"     // 1.1: ESP-NOW bridge; 1.2: 13 dBm TX, reset reason in HELLO
#ifndef LINK_RX
#define LINK_RX           4        // from the Tab5's TX (M5-Bus G47)
#endif
#ifndef LINK_TX
#define LINK_TX           5        // to the Tab5's RX (M5-Bus G48)
#endif
#define LINK_BAUD         921600
#define C5R_COUNTRY       "US"     // changed by the Tab5 ($CC) at start-up
#ifndef SKIRF_C5R_CYD_SCREEN
#define SKIRF_C5R_CYD_SCREEN 1
#endif

#if SKIRF_C5R_CYD_SCREEN
#include "SKIrf_C5_CYD_LGFX.h"
LGFX lcd;
// The CYD's ST7789 shows red and blue swapped (same as SKIRF_PANEL_BGR in the main sketch)
constexpr uint16_t BGR(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((uint16_t)(b & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (r >> 3));
}
#endif

HardwareSerial Link(1);

volatile bool scanDone = false;
bool scanning = false;
bool evtRegistered = false;
unsigned long scanStartMs = 0, lastHostMs = 0, lastDrawMs = 0;
uint32_t sweeps = 0, lastCount = 0, last5 = 0, totalAps = 0, cmdErrors = 0;
char country[4] = C5R_COUNTRY;
char lineBuf[600];

// ---- ESP-NOW bridge ----
#define NOW_CH 6
bool nowOn = false;
uint32_t nowRx = 0, nowTx = 0, nowTxFail = 0;
struct NowFrame { uint8_t mac[6]; int8_t rssi; uint8_t len; uint8_t d[250]; };
QueueHandle_t nowQ = nullptr;      // frames from the Wi-Fi task, printed by loop()
volatile int nowSentPending = 0, nowSentOk = 0;

static void nowOnRecv(const esp_now_recv_info_t* info, const uint8_t* d, int len) {
  if (!nowQ || len <= 0 || len > 250) return;
  NowFrame f;
  memcpy(f.mac, info->src_addr, 6);
  f.rssi = info->rx_ctrl ? (int8_t)info->rx_ctrl->rssi : 0;
  f.len = (uint8_t)len;
  memcpy(f.d, d, len);
  xQueueSend(nowQ, &f, 0);
}
static void nowOnSent(const esp_now_send_info_t*, esp_now_send_status_t st) {
  if (st == ESP_NOW_SEND_SUCCESS) nowSentOk++;
  nowSentPending++;
}
static bool hex2(const char* h, uint8_t* out, int max, int& n) {
  n = 0;
  auto v = [](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : (c >= 'A' && c <= 'F' ? c - 'A' + 10 : (c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1)); };
  while (h[0] && h[1] && n < max) {
    int a = v(h[0]), b = v(h[1]);
    if (a < 0 || b < 0) return false;
    out[n++] = (uint8_t)((a << 4) | b); h += 2;
  }
  return true;
}
void nowStart() {
  if (!nowOn) {
    if (!nowQ) nowQ = xQueueCreate(24, sizeof(NowFrame));
    if (esp_now_init() != ESP_OK) { Link.print("$NIOK,0\n"); return; }
    esp_now_register_recv_cb(nowOnRecv);
    esp_now_register_send_cb(nowOnSent);
    nowOn = true;
  }
  esp_wifi_set_channel(NOW_CH, WIFI_SECOND_CHAN_NONE);
  Link.print("$NIOK,1\n");
}
void nowStop() {
  if (!nowOn) return;
  esp_now_unregister_recv_cb();
  esp_now_unregister_send_cb();
  esp_now_deinit();
  nowOn = false;
}
void nowPump() {
  if (!nowOn) return;
  NowFrame f;
  static char b[20 + 2 * 250 + 2];
  static const char* hx = "0123456789ABCDEF";
  while (nowQ && xQueueReceive(nowQ, &f, 0) == pdTRUE) {
    int k = snprintf(b, sizeof(b), "$NR,%02X%02X%02X%02X%02X%02X,%d,", f.mac[0], f.mac[1], f.mac[2], f.mac[3], f.mac[4], f.mac[5], (int)f.rssi);
    for (int i = 0; i < f.len; i++) { b[k++] = hx[f.d[i] >> 4]; b[k++] = hx[f.d[i] & 15]; }
    b[k++] = '\n'; b[k] = 0;
    Link.print(b);
    nowRx++;
  }
  while (nowSentPending > 0) {
    nowSentPending--;
    bool ok = nowSentOk > 0;
    if (ok) nowSentOk--;
    Link.print(ok ? "$NT,1\n" : "$NT,0\n");
  }
}
int lineLen = 0;
char macStr[18] = "";

static void onScanDone(void*, esp_event_base_t, int32_t, void*) { scanDone = true; }

void sendLine(const char* s) { Link.print(s); Link.print('\n'); }

// Why this board last started (esp_reset_reason(): 9 = brownout), sent in every HELLO/PONG
int bootReason = 0;
void sendHello(const char* tag) {
  char b[64];
  snprintf(b, sizeof(b), "$%s,SKIrf-C5R,%s,%s,%d", tag, C5R_FW, macStr, bootReason);
  sendLine(b);
}

void radioUp() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(50);
  esp_wifi_set_ps(WIFI_PS_NONE);
#if defined(WIFI_BAND_MODE_AUTO)
  WiFi.setBandMode(WIFI_BAND_MODE_AUTO);
#endif
  esp_wifi_set_country_code(country, false);
  // 13 dBm instead of ~20: much smaller current spikes on each probe, so a board fed from
  // the Tab5's 5 V rail does not brown out. Wardriving is mostly listening.
  WiFi.setTxPower(WIFI_POWER_13dBm);
  if (!evtRegistered && esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, &onScanDone, NULL) == ESP_OK)
    evtRegistered = true;
}

void startScan(uint16_t m24, uint32_t m5, int actMin, int actMax, int passive) {
  if (scanning) { esp_wifi_scan_stop(); scanning = false; }
  wifi_scan_config_t c;
  memset(&c, 0, sizeof(c));
  c.show_hidden = true;
  c.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  c.scan_time.active.min = constrain(actMin, 10, 1000);
  c.scan_time.active.max = constrain(actMax, 10, 1500);
  c.scan_time.passive = constrain(passive, 10, 1500);
  c.channel_bitmap.ghz_2_channels = m24;
  c.channel_bitmap.ghz_5_channels = m5;
  scanDone = false;
  esp_err_t e = esp_wifi_scan_start(&c, false);
  if (e != ESP_OK) {
    char b[64];
    snprintf(b, sizeof(b), "$ERR,scan %s", esp_err_to_name(e));
    sendLine(b);
    return;
  }
  scanning = true;
  scanStartMs = millis();
}

void harvest() {
  wifi_ap_record_t r;
  uint32_t n = 0, n5 = 0;
  char b[140];
  while (esp_wifi_scan_get_ap_record(&r) == ESP_OK) {
    char hex[65];
    int k = 0;
    for (int i = 0; i < 32 && r.ssid[i]; i++) k += snprintf(hex + k, sizeof(hex) - k, "%02X", r.ssid[i]);
    hex[k] = 0;
    snprintf(b, sizeof(b), "$AP,%02X:%02X:%02X:%02X:%02X:%02X,%d,%d,%d,%s",
             r.bssid[0], r.bssid[1], r.bssid[2], r.bssid[3], r.bssid[4], r.bssid[5],
             (int)r.rssi, (int)r.primary, (int)r.authmode, hex);
    sendLine(b);
    n++;
    if (r.primary > 14) n5++;
  }
  esp_wifi_clear_ap_list();
  snprintf(b, sizeof(b), "$DONE,%lu", (unsigned long)n);
  sendLine(b);
  sweeps++; lastCount = n; last5 = n5; totalAps += n;
  scanning = false;
  if (nowOn) esp_wifi_set_channel(NOW_CH, WIFI_SECOND_CHAN_NONE);   // back on the cluster channel
}

void handleLine(char* s) {
  if (s[0] != '$') { cmdErrors++; return; }
  lastHostMs = millis();
  if (!strcmp(s, "$PING")) { sendHello("PONG"); return; }
  if (!strcmp(s, "$STOP")) { if (scanning) esp_wifi_scan_stop(); scanning = false; return; }
  if (!strcmp(s, "$NI")) { nowStart(); return; }
  if (!strcmp(s, "$NE")) { nowStop(); return; }
  if (!strncmp(s, "$NP,", 4) || !strncmp(s, "$ND,", 4)) {
    uint8_t m[6]; int n;
    if (!nowOn || !hex2(s + 4, m, 6, n) || n != 6) { cmdErrors++; return; }
    if (s[2] == 'P') {
      if (!esp_now_is_peer_exist(m)) {
        esp_now_peer_info_t p = {};
        memcpy(p.peer_addr, m, 6); p.channel = 0; p.encrypt = false;
        esp_now_add_peer(&p);
      }
    } else esp_now_del_peer(m);
    return;
  }
  if (!strncmp(s, "$NS,", 4)) {
    uint8_t m[6], d[250]; int n, dl;
    char* comma = strchr(s + 4, ',');
    if (!nowOn || !comma) { Link.print("$NT,0\n"); return; }
    *comma = 0;
    if (!hex2(s + 4, m, 6, n) || n != 6 || !hex2(comma + 1, d, 250, dl) || dl == 0) { cmdErrors++; Link.print("$NT,0\n"); return; }
    if (!esp_now_is_peer_exist(m)) { esp_now_peer_info_t p = {}; memcpy(p.peer_addr, m, 6); esp_now_add_peer(&p); }
    if (esp_now_send(m, d, dl) == ESP_OK) nowTx++; else { nowTxFail++; Link.print("$NT,0\n"); }
    return;
  }
  if (!strncmp(s, "$CC,", 4)) {
    strncpy(country, s + 4, 2); country[2] = 0;
    esp_wifi_set_country_code(country, false);
    return;
  }
  if (!strncmp(s, "$SCAN,", 6)) {
    unsigned m24 = 0; unsigned long m5 = 0; int a = 40, b = 90, p = 110;
    if (sscanf(s + 6, "%x,%lx,%d,%d,%d", &m24, &m5, &a, &b, &p) >= 2) startScan((uint16_t)m24, (uint32_t)m5, a, b, p);
    else { cmdErrors++; sendLine("$ERR,bad scan"); }
    return;
  }
  cmdErrors++;
}

#if SKIRF_C5R_CYD_SCREEN
void drawStatus() {
  bool host = lastHostMs && millis() - lastHostMs < 6000;
  lcd.startWrite();
  lcd.fillRect(0, 60, lcd.width(), lcd.height() - 60, TFT_BLACK);
  lcd.setTextDatum(TL_DATUM);
  lcd.setFont(&fonts::FreeSansBold12pt7b);
  lcd.setTextColor(host ? BGR(46, 224, 110) : BGR(255, 168, 0), TFT_BLACK);
  lcd.drawString(host ? "TAB5 LINKED" : "WAITING FOR TAB5", 10, 70);
  lcd.setFont(&fonts::FreeSans9pt7b);
  lcd.setTextColor(TFT_WHITE, TFT_BLACK);
  char b[48];
  snprintf(b, sizeof(b), "%s  sweeps %lu", scanning ? "SWEEPING" : "idle", (unsigned long)sweeps); lcd.drawString(b, 10, 110);
  snprintf(b, sizeof(b), "last %lu APs (%lu on 5 GHz)", (unsigned long)lastCount, (unsigned long)last5); lcd.drawString(b, 10, 136);
  snprintf(b, sizeof(b), "total %lu  country %s", (unsigned long)totalAps, country); lcd.drawString(b, 10, 162);
  snprintf(b, sizeof(b), "link RX%d TX%d  %d baud", LINK_RX, LINK_TX, LINK_BAUD); lcd.drawString(b, 10, 188);
  if (nowOn) { snprintf(b, sizeof(b), "cluster ESP-NOW  rx %lu  tx %lu", (unsigned long)nowRx, (unsigned long)nowTx); lcd.drawString(b, 10, 214); }
  lcd.endWrite();
}
#endif

void setup() {
  Serial.begin(115200);
  bootReason = (int)esp_reset_reason();
  if (bootReason == ESP_RST_BROWNOUT) Serial.println("Last reset: BROWNOUT (power dipped)");
  Link.setRxBufferSize(4096);
  Link.setTxBufferSize(4096);
  Link.begin(LINK_BAUD, SERIAL_8N1, LINK_RX, LINK_TX);
  radioUp();
  uint8_t m[6];
  WiFi.macAddress(m);
  snprintf(macStr, sizeof(macStr), "%02X%02X%02X%02X%02X%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
#if SKIRF_C5R_CYD_SCREEN
  lcd.init();
  lcd.setRotation(1);
  lcd.setBrightness(160);
  lcd.fillScreen(TFT_BLACK);
  lcd.setFont(&fonts::Orbitron_Light_24);
  lcd.setTextColor(BGR(255, 128, 0), TFT_BLACK);
  lcd.drawString("SKIrf C5 RADIO", 10, 14);
  lcd.setFont(&fonts::FreeSans9pt7b);
  lcd.setTextColor(BGR(150, 150, 150), TFT_BLACK);
  lcd.drawString("5 GHz sidecar for the Tab5  fw " C5R_FW, 10, 42);
  drawStatus();
#endif
  sendHello("HELLO");
  Serial.println("SKIrf C5 RADIO ready");
}

void loop() {
  while (Link.available() > 0) {
    int c = Link.read();
    if (c < 0) break;
    if (c == '\r') continue;
    if (c == '\n') { lineBuf[lineLen] = 0; if (lineLen) handleLine(lineBuf); lineLen = 0; continue; }
    if (c == '$') lineLen = 0;
    if (lineLen < (int)sizeof(lineBuf) - 1) lineBuf[lineLen++] = (char)c; else lineLen = 0;
  }
  nowPump();
  if (scanning && scanDone) harvest();
  if (scanning && millis() - scanStartMs > 15000) {   // stuck: give back what there is
    esp_wifi_scan_stop();
    harvest();
  }
#if SKIRF_C5R_CYD_SCREEN
  if (millis() - lastDrawMs > 500) { lastDrawMs = millis(); drawStatus(); }
#endif
  delay(2);
}

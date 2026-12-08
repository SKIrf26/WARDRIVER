#pragma once
// Copyright (C) 2026 SKIrf Labs. Part of SKIrf Wardriver, free software under the GNU GPL v3 or later (see ../../LICENSE).
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Host side of the 5 GHz radio link.
 *
 * The Tab5's own radio (an ESP32-C6) is 2.4 GHz only. For 5 GHz the Tab5 drives an
 * ESP32-C5 running src/SKIrf_C5_RADIO over a 3-wire UART (TX, RX, GND). Any ESP32-C5
 * board works, including the NM-CYD-C5 this project started on.
 *
 * Protocol: text lines at 921600 8N1, every line starts with '$' and ends with '\n'.
 *   Tab5 -> C5   $PING
 *                $CC,<country>                         e.g. $CC,US
 *                $SCAN,<m24 hex>,<m5 hex>,<actMin>,<actMax>,<passive>
 *                      m24 / m5 are ESP-IDF channel bitmaps: 0 = every channel,
 *                      1 = none (bit 0 is not a channel)
 *                $STOP
 *                $NI / $NE                             ESP-NOW on (channel 6) / off
 *                $NP,<mac12> / $ND,<mac12>             add / delete an ESP-NOW peer
 *                $NS,<mac12>,<data hex>                send one ESP-NOW frame
 *   C5 -> Tab5   $HELLO,SKIrf-C5R,<fw>,<mac>[,<reset>] at boot; $PONG,... as the reply to $PING
 *                                                      reset = esp_reset_reason() (9 = brownout)
 *                $AP,<bssid>,<rssi>,<ch>,<auth>,<ssid hex>
 *                $DONE,<count>
 *                $NIOK,<0|1>                           reply to $NI
 *                $NR,<mac12>,<rssi>,<data hex>         ESP-NOW frame received
 *                $NT,<0|1>                             ESP-NOW send result (1 = delivered)
 *                $ERR,<text>
 *
 * The ESP32-P4 has no ESP-NOW (the C6 firmware does not expose it), so cluster mode's
 * ESP-NOW runs on the C5 and the frames cross this link (SKIrf_EspNowBridge.h).
 */
#include <Arduino.h>
#include <HardwareSerial.h>

#ifndef SKIRF_C5_BAUD
#define SKIRF_C5_BAUD 921600
#endif

typedef void (*SkiNowRecvFn)(const uint8_t* mac, int rssi, const uint8_t* data, int len);
typedef void (*SkiNowSentFn)(bool ok);

struct C5Ap { uint8_t bssid[6]; int8_t rssi; uint8_t ch; uint8_t auth; char ssid[33]; };

class SkiC5Link {
public:
  static const int MAX_AP = 320;

  void begin(int rxPin, int txPin) {
    if (!_mux) _mux = xSemaphoreCreateMutex();
    if (!_aps) {
      _aps = (C5Ap*)heap_caps_malloc(sizeof(C5Ap) * MAX_AP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!_aps) _aps = (C5Ap*)malloc(sizeof(C5Ap) * MAX_AP);
    }
    _rx = rxPin; _tx = txPin;
    _ser.setRxBufferSize(16384);
    _ser.begin(SKIRF_C5_BAUD, SERIAL_8N1, rxPin, txPin);
    _swapAt = millis();
    if (!_task) xTaskCreate(taskThunk, "c5link", 4096, this, 4, &_task);
    send("$PING");
  }

  bool linked() const { return _lastHello && (millis() - _lastHello) < 6000; }
  bool everLinked() const { return _lastHello != 0; }
  const char* fw() const { return _fw; }
  bool busy() const { return _scanning; }
  bool done() const { return _done; }
  uint32_t sweeps() const { return _sweeps; }
  uint32_t lastCount() const { return _lastCount; }
  uint32_t badLines() const { return _bad; }
  uint32_t rxBytes() const { return _rxBytes; }
  uint32_t brownouts() const { return _brownouts; }   // C5 restarts from a power dip, this session
  int rxPin() const { return _rx; }
  int txPin() const { return _tx; }
  const char* lastErr() const { return _err; }
  const char* mac() const { return _mac; }          // the C5's MAC: what other cluster units see

  // ---- ESP-NOW bridge (cluster mode) ----
  SkiNowRecvFn nowRecv = nullptr;
  SkiNowSentFn nowSent = nullptr;
  // Blocks up to 800 ms for the C5's answer.
  bool nowInit() {
    if (!linked()) return false;
    _nowAck = -1;
    send("$NI");
    unsigned long t = millis();
    while (_nowAck < 0 && millis() - t < 800) delay(5);
    _nowOn = (_nowAck == 1);
    return _nowOn;
  }
  void nowDeinit() { send("$NE"); _nowOn = false; }
  bool nowOn() const { return _nowOn; }
  void nowPeer(const uint8_t* mac, bool add) {
    char b[24]; snprintf(b, sizeof(b), "$N%c,%02X%02X%02X%02X%02X%02X", add ? 'P' : 'D', mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    send(b);
  }
  bool nowSend(const uint8_t* mac, const uint8_t* d, size_t len) {
    if (!_nowOn || len > 250) return false;
    char b[20 + 2 * 250 + 2];
    int k = snprintf(b, sizeof(b), "$NS,%02X%02X%02X%02X%02X%02X,", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    static const char* hx = "0123456789ABCDEF";
    for (size_t i = 0; i < len; i++) { b[k++] = hx[d[i] >> 4]; b[k++] = hx[d[i] & 15]; }
    b[k] = 0;
    send(b);
    return true;
  }

  void setCountry(const char* cc) { char b[16]; snprintf(b, sizeof(b), "$CC,%s", cc); send(b); }

  bool requestScan(uint16_t m24, uint32_t m5, int actMin, int actMax, int passive) {
    if (!linked() || !_aps) return false;
    lock(); _n = 0; _done = false; _scanning = true; _scanAt = millis(); unlock();
    char b[80];
    snprintf(b, sizeof(b), "$SCAN,%X,%lX,%d,%d,%d", (unsigned)m24, (unsigned long)m5, actMin, actMax, passive);
    send(b);
    return true;
  }
  void stop() { send("$STOP"); lock(); _scanning = false; _done = true; unlock(); }
  unsigned long scanAge() const { return millis() - _scanAt; }

  // Copy out the results of the last sweep (call after done()). Returns the count.
  int take(C5Ap* out, int max) {
    lock();
    int n = _n < max ? _n : max;
    if (out && n > 0) memcpy(out, _aps, sizeof(C5Ap) * n);
    _n = 0; _done = false; _scanning = false;
    unlock();
    return n;
  }
  // Number of results waiting (no copy).
  int pending() const { return _n; }
  const C5Ap* results() const { return _aps; }
  void clear() { lock(); _n = 0; _done = false; _scanning = false; unlock(); }

private:
  HardwareSerial _ser{2};
  SemaphoreHandle_t _mux = nullptr;
  TaskHandle_t _task = nullptr;
  C5Ap* _aps = nullptr;
  volatile int _n = 0;
  volatile bool _done = false, _scanning = false;
  volatile unsigned long _lastHello = 0, _scanAt = 0, _lastPing = 0, _swapAt = 0;
  volatile uint32_t _sweeps = 0, _lastCount = 0, _bad = 0, _rxBytes = 0, _brownouts = 0;
  unsigned long _lastHelloBoot = 0;
  unsigned long _diagAt = 0;
  int _rx = -1, _tx = -1;
  char _fw[24] = "";
  char _err[48] = "";
  char _mac[13] = "";
  volatile int _nowAck = -1;
  volatile bool _nowOn = false;
  uint8_t _nowBuf[256];
  char _line[600];
  int _len = 0;

  void lock() { if (_mux) xSemaphoreTake(_mux, portMAX_DELAY); }
  void unlock() { if (_mux) xSemaphoreGive(_mux); }
  SemaphoreHandle_t _txMux = nullptr;
  void send(const char* s) {
    if (!_txMux) _txMux = xSemaphoreCreateMutex();
    xSemaphoreTake(_txMux, portMAX_DELAY);
    _ser.print(s); _ser.print('\n');
    xSemaphoreGive(_txMux);
  }
  static bool parseMac12(const char* h, uint8_t* m) {
    for (int i = 0; i < 6; i++) {
      int a = hexv(h[2 * i]), b = hexv(h[2 * i + 1]);
      if (a < 0 || b < 0) return false;
      m[i] = (uint8_t)((a << 4) | b);
    }
    return true;
  }

  static void taskThunk(void* p) {
    SkiC5Link* self = (SkiC5Link*)p;
    for (;;) { self->poll(); vTaskDelay(pdMS_TO_TICKS(4)); }
  }

  void poll() {
    while (_ser.available() > 0) {
      int c = _ser.read();
      if (c < 0) break;
      _rxBytes++;
      if (c == '\r') continue;
      if (c == '\n') { _line[_len] = 0; if (_len) handle(_line); _len = 0; continue; }
      if (c == '$') _len = 0;                  // resync on a new sentence
      if (_len < (int)sizeof(_line) - 1) _line[_len++] = (char)c; else _len = 0;
    }
    unsigned long now = millis();
    if (!_scanning && now - _lastPing > 2000) { _lastPing = now; send("$PING"); }
    // Not linked: say what the wires are doing, every 5 s (Serial Monitor)
    if (!linked() && now - _diagAt > 5000) {
      _diagAt = now;
      Serial.printf("C5 link: no answer. RX=G%d TX=G%d, %lu bytes received, %lu bad lines%s\n", _rx, _tx,
                    (unsigned long)_rxBytes, (unsigned long)_bad,
                    _rxBytes == 0 ? " -> nothing arriving: check GND, power, C5 firmware, wires"
                                  : " -> data but no answer: wrong firmware or a bad connection");
    }
    // Nothing heard yet: the two wires may be the other way round. Swap every 3 s until the
    // C5 answers, then keep that order.
    if (!_lastHello && now - _swapAt > 3000) {
      _swapAt = now;
      int t = _rx; _rx = _tx; _tx = t;
      _ser.end();
      _ser.setRxBufferSize(16384);
      _ser.begin(SKIRF_C5_BAUD, SERIAL_8N1, _rx, _tx);
      _len = 0;
      send("$PING");
    }
    if (_scanning && now - _scanAt > 20000) { lock(); _scanning = false; _done = true; unlock(); snprintf(_err, sizeof(_err), "sweep timeout"); }
  }

  static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  }

  void handle(char* s) {
    if (s[0] != '$') { _bad++; return; }
    char* f[8]; int nf = 0;
    for (char* p = s + 1; nf < 8; ) {
      f[nf++] = p;
      char* q = strchr(p, ',');
      if (!q) break;
      *q = 0; p = q + 1;
    }
    if (!strcmp(f[0], "HELLO") || !strcmp(f[0], "PONG")) {
      _lastHello = millis();
      if (nf >= 3) { strncpy(_fw, f[2], sizeof(_fw) - 1); _fw[sizeof(_fw) - 1] = 0; }
      if (nf >= 4) { strncpy(_mac, f[3], sizeof(_mac) - 1); _mac[sizeof(_mac) - 1] = 0; }
      if (!strcmp(f[0], "HELLO")) {           // the C5 just started
        int why = nf >= 5 ? atoi(f[4]) : -1;
        if (why == 9) _brownouts++;
        if (_lastHelloBoot) Serial.printf("C5 radio restarted (reason %d%s), %lu brownouts this session\n", why,
                                         why == 9 ? " = BROWNOUT" : "", (unsigned long)_brownouts);
        _lastHelloBoot = millis();
      }
      return;
    }
    if (!strcmp(f[0], "NR") && nf >= 4) {
      uint8_t m[6];
      if (strlen(f[1]) < 12 || !parseMac12(f[1], m)) { _bad++; return; }
      const char* h = f[3]; int n = 0;
      while (h[0] && h[1] && n < (int)sizeof(_nowBuf)) {
        int a = hexv(h[0]), b = hexv(h[1]);
        if (a < 0 || b < 0) break;
        _nowBuf[n++] = (uint8_t)((a << 4) | b); h += 2;
      }
      _lastHello = millis();
      if (nowRecv && _nowOn) nowRecv(m, atoi(f[2]), _nowBuf, n);
      return;
    }
    if (!strcmp(f[0], "NT")) { if (nowSent) nowSent(nf >= 2 && f[1][0] == '1'); return; }
    if (!strcmp(f[0], "NIOK")) { _nowAck = (nf >= 2 && f[1][0] == '1') ? 1 : 0; return; }
    if (!strcmp(f[0], "AP") && nf >= 6) {
      C5Ap a; memset(&a, 0, sizeof(a));
      unsigned b[6];
      if (sscanf(f[1], "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) { _bad++; return; }
      for (int i = 0; i < 6; i++) a.bssid[i] = (uint8_t)b[i];
      a.rssi = (int8_t)atoi(f[2]);
      a.ch = (uint8_t)atoi(f[3]);
      a.auth = (uint8_t)atoi(f[4]);
      const char* h = f[5]; int k = 0;
      while (h[0] && h[1] && k < 32) {
        int hi = hexv(h[0]), lo = hexv(h[1]);
        if (hi < 0 || lo < 0) break;
        a.ssid[k++] = (char)((hi << 4) | lo); h += 2;
      }
      a.ssid[k] = 0;
      lock();
      if (_n < MAX_AP && _aps) _aps[_n++] = a;
      unlock();
      _lastHello = millis();
      return;
    }
    if (!strcmp(f[0], "DONE")) {
      lock(); _done = true; _scanning = false; unlock();
      _sweeps++; _lastCount = nf >= 2 ? (uint32_t)atoi(f[1]) : 0;
      _lastHello = millis();
      return;
    }
    if (!strcmp(f[0], "ERR")) {
      strncpy(_err, nf >= 2 ? f[1] : "error", sizeof(_err) - 1);
      lock(); if (_scanning) { _scanning = false; _done = true; } unlock();
      return;
    }
    _bad++;
  }
};

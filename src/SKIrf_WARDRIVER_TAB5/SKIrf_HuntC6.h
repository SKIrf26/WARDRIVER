#pragma once
// Copyright (C) 2026 SKIrf Labs. Part of SKIrf Wardriver, free software under the GNU GPL v3 or later (see ../../LICENSE).
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Bluetooth through HUNTR/SEEKR's C6 radio firmware.
 *
 * HUNTR/SEEKR replaces the Tab5's C6 firmware with an ESP-Hosted build that runs its own radio
 * engine (hunt_radio.c) and has Bluetooth pass-through switched OFF (CONFIG_ESP_HOSTED_CP_BT
 * not set). With that firmware the wardriver's normal Bluetooth (NimBLE on the P4 over ESP-Hosted)
 * cannot start. Wi-Fi still works the normal way: the engine leaves Wi-Fi alone unless asked.
 *
 * So, when that firmware answers, the wardriver asks the engine to scan Bluetooth (HL_MSG_CFG with
 * HL_EN_BLE only) and reads the advertisements it sends back (HL_MSG_DATA, HL_REC_BLE records).
 * With the stock C6 firmware nothing answers and the normal Bluetooth path is used, unchanged.
 *
 * Message layout: hunt_link.h, shared with HUNTR/SEEKR (same author, GPL-3.0-or-later).
 */
#include <Arduino.h>
#include "esp32-hal-hosted.h"
extern "C" {
#include "esp_hosted_misc.h"
}
#include "hunt_link.h"

struct HuntBle {
  uint8_t mac[6];      // printed order
  uint8_t atype;       // 0 public, 1 random, ...
  int8_t rssi;
  int16_t mfgr;        // company id from the manufacturer data, -1 = none
  char name[30];
};

class SkiHuntC6 {
public:
  static const int RING = 384;

  // Call once the C6 link is up (after the first WiFi.mode()). Safe to call again; it pings until the
  // engine answers or ~20 s have passed.
  void begin() {
    if (_registered || !hostedIsInitialized()) return;
    if (!_ring) {
      _ring = (HuntBle*)heap_caps_malloc(sizeof(HuntBle) * RING, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!_ring) _ring = (HuntBle*)malloc(sizeof(HuntBle) * RING);
      if (!_ring) return;
    }
    esp_hosted_register_custom_callback(HL_MSG_STAT, onStat, this);
    esp_hosted_register_custom_callback(HL_MSG_DATA, onData, this);
    _registered = true;
    _pingFrom = millis();
    ping();
  }
  // Call from loop(): keeps pinging for a while after boot, and refreshes the BLE config.
  void tick() {
    if (!_registered) { begin(); return; }
    unsigned long now = millis();
    if (!_present && now - _pingFrom < 20000 && now - _pingAt > 2000) ping();
    if (_present && _bleOn && now - _cfgAt > 5000) sendCfg();   // the engine ignores repeats; covers a C6 restart
  }

  bool present() const { return _present; }

  // Before a run: make sure we know which C6 firmware this is. Pings and waits up to `ms` for the
  // engine's answer; after one unanswered probe (stock firmware) it returns at once from then on.
  bool probe(uint32_t ms = 800) {
    if (_present || _gaveUp) return _present;
    if (!hostedIsInitialized()) hostedInitWiFi();
    begin();
    if (!_registered) return false;
    ping();
    unsigned long t = millis();
    while (!_present && millis() - t < ms) delay(10);
    if (!_present) _gaveUp = true;
    return _present;
  }
  uint16_t fw() const { return _fw; }
  bool bleRunning() const { return _running & HL_EN_BLE; }
  int16_t bleErr() const { return _bleErr; }
  uint32_t records() const { return _recs; }
  uint32_t dropped() const { return _drop; }

  // Bluetooth scanning on the C6 on / off. active = ask for scan responses (more names).
  void setBle(bool on, bool active) {
    _bleOn = on;
    _active = active;
    if (!on) clear();
    if (_present) sendCfg();
  }

  // Take the next advertisement; false when there are none.
  bool pop(HuntBle& out) {
    bool ok = false;
    portENTER_CRITICAL(&_mux);
    if (_ring && _tail != _head) { out = _ring[_tail]; _tail = (_tail + 1) % RING; ok = true; }
    portEXIT_CRITICAL(&_mux);
    return ok;
  }
  void clear() { portENTER_CRITICAL(&_mux); _tail = _head; portEXIT_CRITICAL(&_mux); }

private:
  bool _registered = false, _gaveUp = false;
  volatile bool _present = false;
  volatile uint16_t _fw = 0;
  volatile uint8_t _running = 0;
  volatile int16_t _bleErr = 0;
  volatile uint32_t _recs = 0, _drop = 0;
  unsigned long _pingFrom = 0, _pingAt = 0, _cfgAt = 0;
  bool _bleOn = false, _active = true;
  HuntBle* _ring = nullptr;   // PSRAM
  volatile int _head = 0, _tail = 0;
  portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;

  void ping() {
    _pingAt = millis();
    hl_cmd_t c = { HL_VER, HL_CMD_PING, 0 };
    esp_hosted_send_custom_data(HL_MSG_CMD, (const uint8_t*)&c, sizeof(c));
  }
  void sendCfg() {
    _cfgAt = millis();
    hl_cfg_t c;
    memset(&c, 0, sizeof(c));
    c.ver = HL_VER;
    c.enable = _bleOn ? HL_EN_BLE : 0;      // never HL_EN_WIFI: the wardriver scans Wi-Fi the normal way
    c.ble_active = _active ? 1 : 0;
    c.ble_itvl = 160;                        // 100 ms
    c.ble_win = 144;                         // 90 ms: most of the time listening
    c.ble_gap_ms = 1000;                     // each advertiser at most once a second
    esp_hosted_send_custom_data(HL_MSG_CFG, (const uint8_t*)&c, sizeof(c));
  }

  // ---- link callbacks: ESP-Hosted RPC thread, keep them short ----
  static void onStat(uint32_t, const uint8_t* d, size_t n, void* ctx) {
    SkiHuntC6* self = (SkiHuntC6*)ctx;
    if (!self || !d || n < sizeof(hl_stat_t) || d[0] != HL_VER) return;
    const hl_stat_t* s = (const hl_stat_t*)d;
    bool was = self->_present;
    self->_fw = s->fw;
    self->_running = s->running;
    self->_bleErr = s->ble_err;
    self->_present = true;
    if (!was) Serial.printf("C6: HUNTR/SEEKR radio firmware %u found: Bluetooth comes from its radio engine\n", (unsigned)s->fw);
  }

  static int16_t adMfgr(const uint8_t* ad, int n) {
    for (int i = 0; i + 1 < n; ) {
      int l = ad[i];
      if (l == 0 || i + 1 + l > n) break;
      if (ad[i + 1] == 0xFF && l >= 3) return (int16_t)(ad[i + 2] | (ad[i + 3] << 8));
      i += 1 + l;
    }
    return -1;
  }
  static void adName(const uint8_t* ad, int n, char* out, int outLen) {
    out[0] = 0;
    for (int i = 0; i + 1 < n; ) {
      int l = ad[i];
      if (l == 0 || i + 1 + l > n) break;
      uint8_t t = ad[i + 1];
      if ((t == 0x09 || (t == 0x08 && !out[0])) && l > 1) {
        int k = 0;
        for (int j = 0; j < l - 1 && k < outLen - 1; j++) {
          char c = (char)ad[i + 2 + j];
          out[k++] = (c >= 32 && c < 127 && c != ',' && c != '"') ? c : '_';
        }
        out[k] = 0;
        if (t == 0x09) return;
      }
      i += 1 + l;
    }
  }

  static void onData(uint32_t, const uint8_t* d, size_t n, void* ctx) {
    SkiHuntC6* self = (SkiHuntC6*)ctx;
    if (!self || !d || n < sizeof(hl_batch_t) || d[0] != HL_VER) return;
    const hl_batch_t* b = (const hl_batch_t*)d;
    self->_present = true;
    size_t off = sizeof(hl_batch_t), end = sizeof(hl_batch_t) + b->used;
    if (end > n) end = n;
    for (int r = 0; r < b->count && off + sizeof(hl_rec_t) <= end; r++) {
      const hl_rec_t* h = (const hl_rec_t*)(d + off);
      const uint8_t* pl = d + off + sizeof(hl_rec_t);
      off += sizeof(hl_rec_t) + h->cap;
      if (off > end) break;
      if (h->type != HL_REC_BLE || h->cap < 8) continue;
      HuntBle e;
      memcpy(e.mac, pl, 6);
      e.atype = pl[6];
      e.rssi = h->rssi;
      int adn = h->cap - 8;
      e.mfgr = adMfgr(pl + 8, adn);
      adName(pl + 8, adn, e.name, sizeof(e.name));
      self->_recs++;
      portENTER_CRITICAL(&self->_mux);
      int nx = (self->_head + 1) % RING;
      if (!self->_ring || nx == self->_tail) self->_drop++;
      else { self->_ring[self->_head] = e; self->_head = nx; }
      portEXIT_CRITICAL(&self->_mux);
    }
  }
};

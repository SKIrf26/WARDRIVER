#pragma once
// Copyright (C) 2026 SKIrf Labs. Part of SKIrf Wardriver, free software under the GNU GPL v3 or later (see ../../LICENSE).
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * M5Stack Tab5 display + touch for the SKIrf Wardriver.
 *
 * The CYD user interface is laid out for a 320 x 240 panel. Rather than rewrite ~8,000
 * lines of layout, the sketch keeps drawing into a 320 x 240 (or 240 x 320) canvas in
 * PSRAM, and a small task copies that canvas onto the Tab5's 1280 x 720 MIPI-DSI panel at
 * exactly 3x (960 x 720 landscape, 720 x 960 portrait). Only rows that changed since the
 * last frame are copied. The space left over (320 px) holds a native-resolution side panel
 * that the sketch draws through skiPanelDraw (dual-band status, GPS, battery).
 *
 * Touch is the Tab5's GT911 (capacitive), read through M5GFX and divided by 3, so the
 * sketch's touch code sees the same 320 x 240 coordinates it always has. Capacitive touch
 * needs no calibration; the calibration entry points are kept as no-ops.
 *
 * Libraries: M5Unified + M5GFX (Library Manager, by M5Stack). Do NOT also install
 * LovyanGFX for this sketch: both define the lgfx namespace.
 */
#include <M5Unified.h>

#ifndef SKIRF_TAB5_SCALE
#define SKIRF_TAB5_SCALE 3
#endif

class SkiTab5Canvas;
// The sketch sets this to draw the native-resolution side panel (called from the present task).
extern void (*skiPanelDraw)(M5Canvas& g, int w, int h);

class SkiTab5Canvas : public M5Canvas {
public:
  SkiTab5Canvas() : M5Canvas() { setPsram(true); setColorDepth(16); }

  void init() {
    if (!_mux) _mux = xSemaphoreCreateMutex();
    setRotation(0);
    if (!_task) xTaskCreatePinnedToCore(presentTaskThunk, "skiPresent", 6144, this, 2, &_task, 0);
  }

  // CYD rotations: 0/2 portrait (240 x 320), 1/3 landscape (320 x 240)
  void setRotation(int r) {
    r &= 3;
    if (_mux) xSemaphoreTake(_mux, portMAX_DELAY);
    _rot = r;
    int w = (r & 1) ? 320 : 240, h = (r & 1) ? 240 : 320;
    if (!getBuffer() || width() != w || height() != h) {
      deleteSprite();
      setPsram(true);
      setColorDepth(16);
      createSprite(w, h);
      fillScreen(TFT_BLACK);
    }
    // Make the panel's orientation match the canvas, whatever M5GFX calls rotation 0 on
    // this Tab5 revision (the GT911 and ST7123 panels differ).
    M5.Display.setRotation(r);
    if ((M5.Display.width() > M5.Display.height()) != (w > h)) M5.Display.setRotation((r + 1) & 3);
    M5.Display.fillScreen(TFT_BLACK);
    memset(_rowHash, 0xA5, sizeof(_rowHash));   // force a full first copy
    _panelDue = 0;
    if (_mux) xSemaphoreGive(_mux);
  }
  uint8_t getRotation() const { return (uint8_t)_rot; }

  void setBrightness(uint8_t b) { M5.Display.setBrightness(b); }

  // Touch in canvas coordinates. Taps on the side panel are not reported.
  bool getTouch(uint16_t* x, uint16_t* y) {
    lgfx::touch_point_t tp;
    if (M5.Display.getTouch(&tp, 1) < 1) return false;
    int cx = tp.x / SKIRF_TAB5_SCALE, cy = tp.y / SKIRF_TAB5_SCALE;
    if (tp.x < 0 || tp.y < 0 || cx >= width() || cy >= height()) return false;
    if (x) *x = (uint16_t)cx;
    if (y) *y = (uint16_t)cy;
    return true;
  }
  // The CYD code reads "raw" touch for calibration and the hold-to-calibrate gesture.
  // Here raw == mapped canvas coordinates (no calibration needed).
  int getTouchRaw(lgfx::touch_point_t* tp, int n = 1) {
    uint16_t x, y;
    if (!getTouch(&x, &y)) return 0;
    if (tp && n > 0) { tp->x = x; tp->y = y; tp->size = 1; tp->id = 0; }
    return 1;
  }
  void calibrateTouch(uint16_t*, uint32_t, uint32_t, uint8_t) {}
  void setTouchCalibrate(uint16_t*) {}

  // Copy changed rows now (also runs by itself every ~30 ms).
  void present() {
    if (!_mux) return;
    if (xSemaphoreTake(_mux, pdMS_TO_TICKS(50)) != pdTRUE) return;
    presentLocked();
    xSemaphoreGive(_mux);
  }

private:
  SemaphoreHandle_t _mux = nullptr;
  TaskHandle_t _task = nullptr;
  int _rot = 0;
  uint32_t _rowHash[320];
  uint16_t* _line = nullptr;                // 3 scaled rows (up to 960 px each)
  M5Canvas _panel;
  bool _panelOk = false;
  unsigned long _panelDue = 0;

  static void presentTaskThunk(void* p) {
    SkiTab5Canvas* self = (SkiTab5Canvas*)p;
    for (;;) {
      self->present();
      vTaskDelay(pdMS_TO_TICKS(30));
    }
  }

  void presentLocked() {
    const int S = SKIRF_TAB5_SCALE;
    int w = width(), h = height();
    const uint16_t* buf = (const uint16_t*)getBuffer();
    if (!buf || w <= 0 || h <= 0) return;
    if (!_line) {
      _line = (uint16_t*)heap_caps_malloc(320 * S * S * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
      if (!_line) _line = (uint16_t*)malloc(320 * S * S * sizeof(uint16_t));
      if (!_line) return;
    }
    bool any = false;
    for (int y = 0; y < h; y++) {
      const uint16_t* row = buf + y * w;
      uint32_t hs = 2166136261u;
      const uint32_t* r32 = (const uint32_t*)row;
      for (int i = 0; i < w / 2; i++) hs = (hs ^ r32[i]) * 16777619u;
      if (hs == _rowHash[y]) continue;
      _rowHash[y] = hs;
      if (!any) { M5.Display.startWrite(); any = true; }
      uint16_t* d = _line;
      for (int x = 0; x < w; x++) { uint16_t c = row[x]; for (int k = 0; k < S; k++) *d++ = c; }
      for (int k = 1; k < S; k++) memcpy(_line + k * w * S, _line, w * S * sizeof(uint16_t));
      M5.Display.pushImage(0, y * S, w * S, S, (const lgfx::swap565_t*)_line);
    }

    // native-resolution side panel, twice a second
    unsigned long now = millis();
    if (skiPanelDraw && (long)(now - _panelDue) >= 0) {
      _panelDue = now + 500;
      bool land = (_rot & 1);
      int pw = land ? M5.Display.width() - w * S : M5.Display.width();
      int ph = land ? M5.Display.height() : M5.Display.height() - h * S;
      if (pw > 0 && ph > 0) {
        if (!_panelOk || _panel.width() != pw || _panel.height() != ph) {
          _panel.deleteSprite();
          _panel.setPsram(true);
          _panel.setColorDepth(16);
          _panelOk = _panel.createSprite(pw, ph) != nullptr;
        }
        if (_panelOk) {
          skiPanelDraw(_panel, pw, ph);
          if (!any) { M5.Display.startWrite(); any = true; }
          _panel.pushSprite(&M5.Display, land ? w * S : 0, land ? 0 : h * S);
        }
      }
    }
    if (any) { M5.Display.endWrite(); M5.Display.display(); }
  }
};

#pragma once
// Copyright (C) 2026 SKIrf Labs. Part of SKIrf Wardriver, free software under the GNU GPL v3 or later (see ../../LICENSE).
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * M5Stack Tab5 display + touch for the SKIrf Wardriver.
 *
 * The CYD user interface is laid out for a 320 x 240 panel. The Tab5 keeps those layouts,
 * but draws them at the panel's own resolution: every coordinate is multiplied by 3
 * (960 x 720 landscape, 720 x 960 portrait), and:
 *   - text uses fonts rendered for the Tab5 (SKIrf_Tab5Native.h), a little smaller than 3x
 *     so labels have room inside their buttons;
 *   - icons are native-resolution masks of the same Material Design glyphs;
 *   - rounded rectangles, circles and lines are anti-aliased; 1 px rules become 2 px.
 * Pixel-art vehicles are still drawn at exactly 3x.
 *
 * SkiGfx is the drawing interface the sketch uses (it replaces LovyanGFX& in the CYD code),
 * SkiCanvas replaces LGFX_Sprite, and SkiTab5Canvas (the global `tft`) draws into a full-screen
 * PSRAM canvas and tracks what changed. A small task copies the changed area to the glass at up
 * to 60 fps and redraws
 * the native-resolution side panel (skiPanelDraw) in the 320 px the UI leaves free.
 *
 * Touch is the Tab5's GT911 (capacitive), read through M5GFX and divided by 3, so the
 * sketch's touch code sees the same 320 x 240 coordinates it always has. Capacitive touch
 * needs no calibration; the calibration entry points are kept as no-ops.
 *
 * Libraries: M5Unified + M5GFX (by M5Stack). Do NOT also install LovyanGFX for this sketch:
 * both define the lgfx namespace.
 */
#include <M5Unified.h>
#include "SKIrf_Icons.h"
#include "SKIrf_Tab5Native.h"

extern void (*skiPanelDraw)(M5Canvas& g, int w, int h);

// ---------------------------------------------------------------------------------------------
// Fonts: each CYD font is paired with a native one. The sketch registers the pairs at boot.
struct SkiFontPair {
  const lgfx::IFont* logical;
  const lgfx::IFont* native;
  int hL, hN;            // line heights (CYD px, Tab5 px)
};
static SkiFontPair skiFonts[12];
static int skiFontN = 0;

static int skiFontHeight(const lgfx::IFont* f) {
  if (!f) return 0;
  lgfx::FontMetrics m;
  f->getDefaultMetric(&m);
  return m.height;
}
static void skiFontPair(const lgfx::IFont* logical, const lgfx::IFont* native) {
  if (skiFontN >= (int)(sizeof(skiFonts) / sizeof(skiFonts[0]))) return;
  skiFonts[skiFontN++] = { logical, native, skiFontHeight(logical), skiFontHeight(native) };
}
static const SkiFontPair* skiFontFind(const lgfx::IFont* f) {
  for (int i = 0; i < skiFontN; i++) if (skiFonts[i].logical == f) return &skiFonts[i];
  return nullptr;
}
// The native font for a CYD font (for the side panel). Falls back to the font itself.
static const lgfx::IFont* skiNative(const lgfx::IFont* f) {
  const SkiFontPair* p = skiFontFind(f);
  return p ? p->native : f;
}

static SemaphoreHandle_t skiDispMux = nullptr;

// ---------------------------------------------------------------------------------------------
class SkiGfx {
public:
  static constexpr int K = 3;

  int width() const { return _lw; }
  int height() const { return _lh; }

  // ---- text ----
  void setFont(const lgfx::IFont* f) { _font = f; }
  void setTextDatum(uint8_t d) { _datum = d; }
  void setTextColor(uint16_t fg) { _fg = fg; _hasBg = false; }
  void setTextColor(uint16_t fg, uint16_t bg) { _fg = fg; _bg = bg; _hasBg = true; }
  void setTextSize(float s) { _ts = s; }
  int fontHeight() { const SkiFontPair* p = skiFontFind(_font); return p ? p->hL : skiFontHeight(_font) * (int)_ts; }

  int drawString(const char* s, int x, int y) {
    if (!_d || !s) return 0;
    lock();
    int yoff = applyFont();
    _d->setTextDatum((lgfx::textdatum_t)_datum);
    if (_hasBg) _d->setTextColor(_fg, _bg); else _d->setTextColor(_fg);
    int X = _ox + x * K + K / 2, Y = _oy + y * K + yoff;
    int w = _d->drawString(s, X, Y);
    if (_dirty) {
      int h = _d->fontHeight();
      int hx = _datum & 3, vy = _datum & 0x1C;
      int x0 = hx == 1 ? X - w / 2 : (hx == 2 ? X - w : X);
      int y0 = vy == 0 ? Y : (vy == 4 ? Y - h / 2 : Y - h);
      mark(x0 - 6, y0 - 6, w + 12, h + 12 + (vy == 16 ? h / 2 : 0));
    }
    unlock();
    return (w + K - 1) / K;
  }
  int drawString(const String& s, int x, int y) { return drawString(s.c_str(), x, y); }
  int textWidth(const char* s) {
    if (!_d || !s) return 0;
    lock();
    applyFont();
    int w = _d->textWidth(s);
    unlock();
    return (w + K - 1) / K;
  }
  int textWidth(const String& s) { return textWidth(s.c_str()); }

  // ---- shapes (CYD coordinates) ----
  void fillScreen(uint16_t c) { if (!_d) return; lock(); _d->fillRect(_ox, _oy, _lw * K, _lh * K, c); mark(_ox, _oy, _lw * K, _lh * K); unlock(); }
  void fillRect(int x, int y, int w, int h, uint16_t c) {
    if (!_d || w <= 0 || h <= 0) return;
    lock(); _d->fillRect(_ox + x * K, _oy + y * K, w * K, h * K, c); markL(x, y, w, h); unlock();
  }
  void drawRect(int x, int y, int w, int h, uint16_t c) {
    if (!_d || w <= 0 || h <= 0) return;
    lock();
    _d->drawRect(_ox + x * K, _oy + y * K, w * K, h * K, c);
    _d->drawRect(_ox + x * K + 1, _oy + y * K + 1, w * K - 2, h * K - 2, c);
    markL(x, y, w, h);
    unlock();
  }
  void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
    if (!_d || w <= 0 || h <= 0) return;
    lock(); _d->fillSmoothRoundRect(_ox + x * K, _oy + y * K, w * K, h * K, r * K, c); markL(x, y, w, h); unlock();
  }
  void drawRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
    if (!_d || w <= 0 || h <= 0) return;
    lock();
    int X = _ox + x * K, Y = _oy + y * K, W = w * K, H = h * K, R = r * K;
    _d->drawRoundRect(X, Y, W, H, R, c);
    _d->drawRoundRect(X + 1, Y + 1, W - 2, H - 2, R > 1 ? R - 1 : R, c);
    markL(x, y, w, h);
    unlock();
  }
  void fillCircle(int x, int y, int r, uint16_t c) {
    if (!_d) return;
    lock(); _d->fillSmoothCircle(cx(x), cy(y), r * K + 1, c); markL(x - r - 1, y - r - 1, 2 * r + 3, 2 * r + 3); unlock();
  }
  void drawCircle(int x, int y, int r, uint16_t c) {
    if (!_d) return;
    lock(); _d->fillArc(cx(x), cy(y), r * K, r * K + 1, 0, 360, c); markL(x - r - 1, y - r - 1, 2 * r + 3, 2 * r + 3); unlock();
  }
  void fillArc(int x, int y, int r0, int r1, float a0, float a1, uint16_t c) {
    if (!_d) return;
    lock(); _d->fillArc(cx(x), cy(y), r0 * K + 1, r1 * K + 1, a0, a1, c);
    { int r = r0 > r1 ? r0 : r1; markL(x - r - 1, y - r - 1, 2 * r + 3, 2 * r + 3); }
    unlock();
  }
  void drawLine(int x0, int y0, int x1, int y1, uint16_t c) {
    if (!_d) return;
    lock(); _d->drawWideLine(cx(x0), cy(y0), cx(x1), cy(y1), 1.0f, c);
    markL(min(x0, x1), min(y0, y1), abs(x1 - x0) + 1, abs(y1 - y0) + 1);
    unlock();
  }
  // 1 px CYD rules become 2 px (lighter than an exact 3 px)
  void drawFastHLine(int x, int y, int w, uint16_t c) {
    if (!_d || w <= 0) return;
    lock(); _d->fillRect(_ox + x * K, _oy + y * K, w * K, 2, c); markL(x, y, w, 1); unlock();
  }
  void drawFastVLine(int x, int y, int h, uint16_t c) {
    if (!_d || h <= 0) return;
    lock(); _d->fillRect(_ox + x * K, _oy + y * K, 2, h * K, c); markL(x, y, 1, h); unlock();
  }
  void drawPixel(int x, int y, uint16_t c) { fillRect(x, y, 1, 1, c); }
  void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c) {
    if (!_d) return;
    lock(); _d->fillTriangle(cx(x0), cy(y0), cx(x1), cy(y1), cx(x2), cy(y2), c);
    { int a = min(x0, min(x1, x2)), b = min(y0, min(y1, y2));
      markL(a, b, max(x0, max(x1, x2)) - a + 1, max(y0, max(y1, y2)) - b + 1); }
    unlock();
  }

  // Material icon `id` whose CYD box is `n` px at x,y, drawn from the native masks.
  void drawIconMask(int id, int n, int x, int y, uint16_t fg, uint16_t bg) {
    if (!_d || id < 0 || id >= ICON_COUNT) return;
    const SkiIcon* set = n >= 26 ? ICONSN_26 : (n >= 20 ? ICONSN_20 : ICONSN_14);
    int box = (n >= 26 ? 26 : (n >= 20 ? 20 : 14)) * K;
    const SkiIcon& ic = set[id];
    int N = ic.n;
    int X = _ox + x * K + (box - N) / 2, Y = _oy + y * K + (box - N) / 2;
    uint16_t lut[16];
    uint8_t br = (bg >> 11) & 31, bgc = (bg >> 5) & 63, bb = bg & 31;
    uint8_t fr = (fg >> 11) & 31, fgc = (fg >> 5) & 63, fb = fg & 31;
    for (int a = 0; a < 16; a++) {
      lut[a] = (uint16_t)(((br + (fr - br) * a / 15) << 11) | ((bgc + (fgc - bgc) * a / 15) << 5) | (bb + (fb - bb) * a / 15));
    }
    lock();
    _d->startWrite();
    for (int j = 0; j < N; j++) {
      int runStart = -1; uint16_t runCol = 0;
      for (int i = 0; i <= N; i++) {
        uint8_t a = 0;
        if (i < N) { int k = j * N + i; uint8_t b = ic.a[k >> 1]; a = (k & 1) ? (b & 0x0F) : (b >> 4); }
        uint16_t col = a ? lut[a] : 0;
        bool on = a != 0;
        if (runStart >= 0 && (!on || col != runCol)) { _d->writeFastHLine(X + runStart, Y + j, i - runStart, runCol); runStart = -1; }
        if (on && runStart < 0) { runStart = i; runCol = col; }
      }
    }
    _d->endWrite();
    mark(X, Y, N, N);
    unlock();
  }

  void startWrite() { if (_d) { lock(); _d->startWrite(); unlock(); } }
  void endWrite() { if (_d) { lock(); _d->endWrite(); unlock(); } }
  void waitDMA() {}

protected:
  LovyanGFX* _d = nullptr;   // native target
  int _ox = 0, _oy = 0;      // native offset of CYD (0,0)
  int _lw = 0, _lh = 0;      // size in CYD px
  bool _lock = false;        // target is the shared display
  const lgfx::IFont* _font = nullptr;
  uint8_t _datum = 0;
  uint16_t _fg = 0xFFFF, _bg = 0;
  bool _hasBg = false;
  float _ts = 1;

  // Changed-area tracking (only the screen canvas uses it: _dirty set by SkiTab5Canvas)
  struct DirtyRect { int x0, y0, x1, y1; };
  DirtyRect* _dirty = nullptr;
  void mark(int x, int y, int w, int h) {
    if (!_dirty || w <= 0 || h <= 0) return;
    if (x < _dirty->x0) _dirty->x0 = x;
    if (y < _dirty->y0) _dirty->y0 = y;
    if (x + w > _dirty->x1) _dirty->x1 = x + w;
    if (y + h > _dirty->y1) _dirty->y1 = y + h;
  }
  void markL(int x, int y, int w, int h) { mark(_ox + x * K - 2, _oy + y * K - 2, w * K + 4, h * K + 4); }

  int cx(int x) const { return _ox + x * K + K / 2; }
  int cy(int y) const { return _oy + y * K + K / 2; }
  void lock() { if (_lock && skiDispMux) xSemaphoreTakeRecursive(skiDispMux, portMAX_DELAY); }
  void unlock() { if (_lock && skiDispMux) xSemaphoreGiveRecursive(skiDispMux); }

  // Select the native font; returns the y shift that keeps top / bottom aligned text where
  // the CYD put it (native text is a little smaller than 3x).
  int applyFont() {
    const SkiFontPair* p = skiFontFind(_font);
    if (p) {
      _d->setFont(p->native);
      _d->setTextSize(_ts);
      int slack = (p->hL * K - p->hN) / 2;
      uint8_t v = _datum & 0x1C;
      if (v == 0) return slack;          // top_*
      if (v == 8) return -slack;         // bottom_*
      return 0;                          // middle_* / baseline_*
    }
    _d->setFont(_font ? _font : &fonts::Font0);
    _d->setTextSize(_ts * K);
    return 0;
  }
  friend class SkiCanvas;
};

// ---------------------------------------------------------------------------------------------
// Off-screen canvas (replaces LGFX_Sprite(&tft) in the CYD code). Sizes are in CYD px; the
// pixels are native, kept in PSRAM.
class SkiCanvas : public SkiGfx {
public:
  explicit SkiCanvas(SkiGfx* parent) : _parent(parent) { _spr.setPsram(true); _spr.setColorDepth(16); _d = &_spr; }
  void setPsram(bool) { _spr.setPsram(true); }
  void setColorDepth(int d) { _spr.setColorDepth(d); }
  void* createSprite(int w, int h) {
    _lw = _lh = 0;
    if (w <= 0 || h <= 0) return nullptr;
    void* p = _spr.createSprite(w * K, h * K);
    if (p) { _lw = w; _lh = h; }
    return p;
  }
  void deleteSprite() { _spr.deleteSprite(); _lw = _lh = 0; }
  void* getBuffer() { return _spr.getBuffer(); }
  void pushSprite(int x, int y) {
    if (!_parent || !_parent->_d || !_spr.getBuffer()) return;
    _parent->lock();
    _spr.pushSprite(_parent->_d, _parent->_ox + x * K, _parent->_oy + y * K);
    _parent->mark(_parent->_ox + x * K, _parent->_oy + y * K, _spr.width(), _spr.height());
    _parent->unlock();
  }
private:
  SkiGfx* _parent;
  M5Canvas _spr;
};

// ---------------------------------------------------------------------------------------------
// The panel itself (the sketch's `tft`).
//
// Everything is drawn into _fb, a full-screen canvas in PSRAM in the screen's current orientation:
// fills, text blending and anti-aliasing are plain memory work there, with no rotation per pixel.
// Each drawing call records the area it touched. A 60 fps task copies just that area onto the
// panel (one rotated copy, done by M5GFX) and writes it back from the cache. The side panel is
// drawn into _fb as well.
class SkiTab5Canvas : public SkiGfx {
public:
  void init() {
    if (!skiDispMux) skiDispMux = xSemaphoreCreateRecursiveMutex();
    _lock = true;
    _dirty = &_dr;
    clearDirty();
    // M5GFX's frame-buffer panel defaults to "auto display" (a cache write-back after every call).
    // Only the present task writes to the panel, once per frame.
    M5.Display.setAutoDisplay(false);
    setRotation(0);
    if (!_task) xTaskCreatePinnedToCore(taskThunk, "skiPresent", 6144, this, 3, &_task, 0);
  }

  // CYD rotations: 0/2 portrait (240 x 320), 1/3 landscape (320 x 240)
  void setRotation(int r) {
    r &= 3;
    lock();
    _rot = r;
    int w = (r & 1) ? 320 : 240, h = (r & 1) ? 240 : 320;
    // Match the panel's orientation to the layout, whatever M5GFX calls rotation 0 on this
    // Tab5 revision (the GT911 and ST7123 panels differ).
    M5.Display.setRotation(r);
    if ((M5.Display.width() > M5.Display.height()) != (w > h)) M5.Display.setRotation((r + 1) & 3);
    int dw = M5.Display.width(), dh = M5.Display.height();
    if (!_fb.getBuffer() || _fb.width() != dw || _fb.height() != dh) {
      _fb.deleteSprite();
      _fb.setPsram(true);
      _fb.setColorDepth(16);
      _fb.createSprite(dw, dh);
    }
    _d = _fb.getBuffer() ? (LovyanGFX*)&_fb : (LovyanGFX*)&M5.Display;   // no PSRAM: draw straight to the panel
    _d->fillScreen(TFT_BLACK);
    _lw = w; _lh = h; _ox = 0; _oy = 0;
    _panelDue = 0;
    _panelHash = 0;
    mark(0, 0, dw, dh);
    unlock();
  }
  uint8_t getRotation() const { return (uint8_t)_rot; }

  void setBrightness(uint8_t b) { M5.Display.setBrightness(b); }

  // Touch in CYD coordinates. Taps on the side panel are not reported.
  bool getTouch(uint16_t* x, uint16_t* y) {
    lgfx::touch_point_t tp;
    if (M5.Display.getTouch(&tp, 1) < 1) return false;
    if (tp.x < 0 || tp.y < 0) return false;
    int lx = tp.x / K, ly = tp.y / K;
    if (lx >= _lw || ly >= _lh) return false;
    if (x) *x = (uint16_t)lx;
    if (y) *y = (uint16_t)ly;
    return true;
  }
  int getTouchRaw(lgfx::touch_point_t* tp, int n = 1) {
    uint16_t x, y;
    if (!getTouch(&x, &y)) return 0;
    if (tp && n > 0) { tp->x = x; tp->y = y; tp->size = 1; tp->id = 0; }
    return 1;
  }
  void calibrateTouch(uint16_t*, uint32_t, uint32_t, uint8_t) {}
  void setTouchCalibrate(uint16_t*) {}

  // Copy what has changed to the glass now (also happens by itself at up to 60 fps).
  void present() { lock(); presentLocked(); unlock(); }

private:
  TaskHandle_t _task = nullptr;
  int _rot = 0;
  M5Canvas _fb;
  DirtyRect _dr;
  M5Canvas _panel;
  bool _panelOk = false;
  unsigned long _panelDue = 0;
  uint32_t _panelHash = 0;

  void clearDirty() { _dr.x0 = _dr.y0 = 1 << 30; _dr.x1 = _dr.y1 = -(1 << 30); }

  static void taskThunk(void* p) {
    SkiTab5Canvas* self = (SkiTab5Canvas*)p;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
      self->tick();
      vTaskDelayUntil(&last, pdMS_TO_TICKS(16));
    }
  }

  void presentLocked() {
    if (_dr.x1 <= _dr.x0 || _dr.y1 <= _dr.y0) return;
    if (_d == (LovyanGFX*)&_fb) {
      int fw = (int)_fb.width(), fh = (int)_fb.height();
      int ax = _dr.x0 > 0 ? _dr.x0 : 0, ay = _dr.y0 > 0 ? _dr.y0 : 0;
      int bx = _dr.x1 < fw ? _dr.x1 : fw, by = _dr.y1 < fh ? _dr.y1 : fh;
      if (bx > ax && by > ay) {
        M5.Display.setClipRect(ax, ay, bx - ax, by - ay);
        _fb.pushSprite(&M5.Display, 0, 0);
        M5.Display.clearClipRect();
      }
    }
    M5.Display.display();
    clearDirty();
  }

  void tick() {
    unsigned long now = millis();
    if (skiPanelDraw && (long)(now - _panelDue) >= 0) {
      _panelDue = now + 500;
      bool land = (_rot & 1);
      int pw = land ? M5.Display.width() - _lw * K : M5.Display.width();
      int ph = land ? M5.Display.height() : M5.Display.height() - _lh * K;
      if (pw > 0 && ph > 0) {
        if (!_panelOk || _panel.width() != pw || _panel.height() != ph) {
          _panel.deleteSprite();
          _panel.setPsram(true);
          _panel.setColorDepth(16);
          _panelOk = _panel.createSprite(pw, ph) != nullptr;
        }
        if (_panelOk) {
          skiPanelDraw(_panel, pw, ph);          // own canvas: no lock needed
          uint32_t hs = 2166136261u;
          const uint32_t* p32 = (const uint32_t*)_panel.getBuffer();
          size_t n32 = (size_t)pw * ph / 2;
          for (size_t i = 0; i < n32; i++) hs = (hs ^ p32[i]) * 16777619u;
          if (hs != _panelHash) {
            _panelHash = hs;
            int px = land ? _lw * K : 0, py = land ? 0 : _lh * K;
            lock();
            _panel.pushSprite(_d, px, py);
            mark(px, py, pw, ph);
            unlock();
          }
        }
      }
    }
    lock();
    presentLocked();
    unlock();
  }
};

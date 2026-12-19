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
#include <driver/ppa.h>
#include <lgfx/v1/platforms/esp32p4/Panel_DSI.hpp>
#include <esp_cache.h>
#include <esp_heap_caps.h>
#include "SKIrf_Icons.h"
#include "SKIrf_Tab5Native.h"

extern void (*skiPanelDraw)(M5Canvas& g, int w, int h);

// ---------------------------------------------------------------------------------------------
// Fonts: each CYD font is paired with a native one. The sketch registers the pairs at boot.
struct SkiFontPair {
  const lgfx::IFont* logical;
  const lgfx::IFont* native;
  int hL, hN;            // line heights (CYD px, Tab5 px)
  bool glow;             // gets the HUD halo (titles, big numbers)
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
  skiFonts[skiFontN++] = { logical, native, skiFontHeight(logical), skiFontHeight(native), false };
}
// Swap the native face behind a CYD font (theme fonts), and mark fonts that glow.
static void skiFontSet(const lgfx::IFont* logical, const lgfx::IFont* native, bool glow) {
  for (int i = 0; i < skiFontN; i++) if (skiFonts[i].logical == logical) {
    skiFonts[i].native = native; skiFonts[i].hN = skiFontHeight(native); skiFonts[i].glow = glow;
  }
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
// HUD theme (set by the sketch from its SkiTheme). While on:
//  - "black" (TFT_BLACK) fills paint the theme background and its grid instead, so every screen
//    that clears to black gets the HUD backdrop, and text that clears its own background keeps it;
//  - cards and buttons can be drawn as chamfered panels (hudPanel);
//  - fonts flagged as glowing (titles, big numbers) get a halo in their own colour.
// Everything is drawn once when it changes; nothing here costs anything per frame.
struct SkiHud {
  bool on = false;
  uint16_t bg = 0, grid = 0;    // background and grid-line colour
  int gridSize = 0;             // native px, 0 = no grid
  int cut = 19, lw = 2;         // chamfer and outline width, native px
  int radius = 0;               // with cut 0: rounded corners (native px), else square
  uint8_t glow = 0;             // 0..255
  uint8_t tex = 1;              // backdrop texture: 0 none, 1 grid, 2 carbon fibre
  uint16_t* carbon = nullptr;   // carbon weave tile (gridSize x gridSize), PSRAM
  int carbonN = 0;
};
static SkiHud skiHud;
static void (*skiClearHook)() = nullptr;   // called when the whole screen is cleared (new page)

static inline uint16_t skiBlend565(uint16_t a, uint16_t b, uint8_t t) {
  uint32_t hi = ((a >> 11) * (255 - t) + (b >> 11) * t + 127) / 255;
  uint32_t mi = (((a >> 5) & 63) * (255 - t) + ((b >> 5) & 63) * t + 127) / 255;
  uint32_t lo = ((a & 31) * (255 - t) + (b & 31) * t + 127) / 255;
  return (uint16_t)((hi << 11) | (mi << 5) | lo);
}
// Carbon fibre: a 2 x 2 twill cell of fibre bundles (horizontal / vertical), each lit across its
// width; built once per theme, then repeated like the grid.
static void skiCarbonBuild(int n, uint8_t strength) {
  static int lastN = 0; static uint8_t lastS = 0; static uint16_t lastBg = 0;
  if (n < 8) n = 8;
  if (skiHud.carbon && n == lastN && strength == lastS && skiHud.bg == lastBg) return;
  if (skiHud.carbon && n != lastN) { heap_caps_free(skiHud.carbon); skiHud.carbon = nullptr; }
  if (!skiHud.carbon) skiHud.carbon = (uint16_t*)heap_caps_malloc((size_t)n * n * 2, MALLOC_CAP_SPIRAM);
  if (!skiHud.carbon) { skiHud.carbonN = 0; return; }
  lastN = n; lastS = strength; lastBg = skiHud.bg;
  int h = n / 2;
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++) {
      bool horiz = ((x >= h) ^ (y >= h));
      int lx = x % h, ly = y % h;
      float t = (horiz ? ly : lx) / (float)(h - 1);          // across the bundle
      float along = (horiz ? lx : ly) / (float)(h - 1);      // along it: twill shading
      float b = sinf(t * 3.14159f);                          // lit middle, dark seams
      float lvl = (0.18f + 0.62f * b * b) * (0.75f + 0.25f * along);
      uint8_t k = (uint8_t)min(255.0f, strength * 1.4f * lvl);
      skiHud.carbon[y * n + x] = skiBlend565(skiHud.bg, 0xFFFF, k);
    }
  skiHud.carbonN = n;
}

// Background (+ texture aligned to the screen: gox/goy = native screen position of this target's 0,0)
static void skiBgFill(LovyanGFX* d, int X, int Y, int W, int H, int gox, int goy, bool grid) {
  if (W <= 0 || H <= 0) return;
  if (skiHud.tex == 2 && skiHud.carbon && skiHud.carbonN) {
    int n = skiHud.carbonN;
    d->setClipRect(X, Y, W, H);
    int x0 = X - (((X + gox) % n) + n) % n, y0 = Y - (((Y + goy) % n) + n) % n;
    for (int ty = y0; ty < Y + H; ty += n)
      for (int tx = x0; tx < X + W; tx += n) d->pushImage(tx, ty, n, n, (const lgfx::rgb565_t*)skiHud.carbon);
    d->clearClipRect();
    return;
  }
  d->fillRect(X, Y, W, H, skiHud.bg);
  int gs = skiHud.gridSize;
  if (skiHud.tex != 1 || !grid || gs <= 4 || skiHud.grid == skiHud.bg) return;
  int x = X + (gs - (((X + gox) % gs) + gs) % gs) % gs;
  for (; x < X + W; x += gs) d->drawFastVLine(x, Y, H, skiHud.grid);
  int y = Y + (gs - (((Y + goy) % gs) + gs) % gs) % gs;
  for (; y < Y + H; y += gs) d->drawFastHLine(X, y, W, skiHud.grid);
}
// Chamfered panel (top-left and bottom-right corners cut), native coordinates
static void skiChamferFill(LovyanGFX* d, int X, int Y, int W, int H, int c, uint16_t col) {
  if (c * 2 > H) c = H / 2;
  if (c * 2 > W) c = W / 2;
  if (c <= 1) { d->fillRect(X, Y, W, H, col); return; }
  d->fillRect(X, Y + c, W, H - 2 * c, col);
  d->fillRect(X + c, Y, W - c, c, col);
  d->fillRect(X, Y + H - c, W - c, c, col);
  d->fillTriangle(X, Y + c, X + c, Y, X + c, Y + c, col);
  d->fillTriangle(X + W - c, Y + H - c, X + W - 1, Y + H - c, X + W - c, Y + H - 1, col);
}
// Rounded variant (theme radius, used when the theme has no chamfer)
static void skiRoundFill(LovyanGFX* d, int X, int Y, int W, int H, int r, uint16_t col) {
  if (r > H / 2) r = H / 2;
  if (r > W / 2) r = W / 2;
  if (r <= 1) d->fillRect(X, Y, W, H, col); else d->fillSmoothRoundRect(X, Y, W, H, r, col);
}
static void skiRoundLine(LovyanGFX* d, int X, int Y, int W, int H, int r, int lw, uint16_t col) {
  if (r > H / 2) r = H / 2;
  if (r > W / 2) r = W / 2;
  for (int i = 0; i < lw; i++) {
    int rr = r - i;
    if (rr > 1) d->drawRoundRect(X + i, Y + i, W - 2 * i, H - 2 * i, rr, col);
    else d->drawRect(X + i, Y + i, W - 2 * i, H - 2 * i, col);
  }
}
static void skiChamferLine(LovyanGFX* d, int X, int Y, int W, int H, int c, int lw, uint16_t col) {
  if (c * 2 > H) c = H / 2;
  if (c * 2 > W) c = W / 2;
  if (c < 0) c = 0;
  if (lw < 1) lw = 1;
  d->fillRect(X + c, Y, W - c, lw, col);              // top
  d->fillRect(X + W - lw, Y, lw, H - c, col);         // right
  d->fillRect(X, Y + H - lw, W - c, lw, col);         // bottom
  d->fillRect(X, Y + c, lw, H - c, col);              // left
  if (c > 1) {
    float h = lw / 2.0f;
    d->drawWideLine(X + h, Y + c, X + c, Y + h, h, col);
    d->drawWideLine(X + W - h, Y + H - c, X + W - c, Y + H - h, h, col);
  }
}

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
    int X = _ox + x * K + K / 2, Y = _oy + y * K + yoff;
    const SkiFontPair* fp = skiFontFind(_font);
    bool bgKey = skiHud.on && _hasBg && _bg == 0x0000;               // "black" = HUD backdrop
    bool glow = skiHud.on && skiHud.glow && fp && fp->glow;
    int w;
    if (bgKey || glow) {
      // clear the text box ourselves (backdrop, or the given colour), then draw see-through text
      int tw = _d->textWidth(s), th = _d->fontHeight();
      int hx = _datum & 3, vy = _datum & 0x1C;
      int x0 = hx == 1 ? X - tw / 2 : (hx == 2 ? X - tw : X);
      int y0 = vy == 0 ? Y : (vy == 4 ? Y - th / 2 : Y - th);
      int pad = glow ? 4 : 0;
      if (bgKey) skiBgFill(_d, x0 - pad, y0 - pad, tw + 2 * pad, th + 2 * pad, _gox, _goy, _grid);
      else if (_hasBg) _d->fillRect(x0 - pad, y0 - pad, tw + 2 * pad, th + 2 * pad, _bg);
      if (glow) {
        uint16_t under = (bgKey || !_hasBg) ? skiHud.bg : _bg;
        uint16_t g1 = skiBlend565(under, _fg, (uint8_t)(skiHud.glow * 30 / 255));
        uint16_t g2 = skiBlend565(under, _fg, (uint8_t)(skiHud.glow * 75 / 255));
        static const int8_t o1[8][2] = { {-3,0},{3,0},{0,-3},{0,3},{-2,-2},{2,-2},{-2,2},{2,2} };
        _d->setTextColor(g1);
        for (auto& o : o1) _d->drawString(s, X + o[0], Y + o[1]);
        static const int8_t o2[4][2] = { {-1,0},{1,0},{0,-1},{0,1} };
        _d->setTextColor(g2);
        for (auto& o : o2) _d->drawString(s, X + o[0], Y + o[1]);
      }
      _d->setTextColor(_fg);
      w = _d->drawString(s, X, Y);
      if (_dirty) mark(x0 - pad - 4, y0 - pad - 4, tw + 2 * pad + 8, th + 2 * pad + 8);
    } else {
      if (_hasBg) _d->setTextColor(_fg, _bg); else _d->setTextColor(_fg);
      w = _d->drawString(s, X, Y);
      if (_dirty) {
        int h = _d->fontHeight();
        int hx = _datum & 3, vy = _datum & 0x1C;
        int x0 = hx == 1 ? X - w / 2 : (hx == 2 ? X - w : X);
        int y0 = vy == 0 ? Y : (vy == 4 ? Y - h / 2 : Y - h);
        mark(x0 - 6, y0 - 6, w + 12, h + 12 + (vy == 16 ? h / 2 : 0));
      }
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
  void fillScreen(uint16_t c) {
    if (!_d) return;
    if (_dirty && skiClearHook) skiClearHook();   // the screen itself, not an off-screen canvas
    lock();
    if (skiHud.on && c == 0x0000) skiBgFill(_d, _ox, _oy, _lw * K, _lh * K, _gox, _goy, _grid);
    else _d->fillRect(_ox, _oy, _lw * K, _lh * K, c);
    mark(_ox, _oy, _lw * K, _lh * K);
    unlock();
  }
  void fillRect(int x, int y, int w, int h, uint16_t c) {
    if (!_d || w <= 0 || h <= 0) return;
    lock();
    if (skiHud.on && c == 0x0000) skiBgFill(_d, _ox + x * K, _oy + y * K, w * K, h * K, _gox, _goy, _grid);
    else _d->fillRect(_ox + x * K, _oy + y * K, w * K, h * K, c);
    markL(x, y, w, h);
    unlock();
  }
  // HUD panel in CYD coordinates: chamfered fill (skip with fill == 0x0000: backdrop shows)
  // and an outline (skip with line == fill). cut < 0: the theme's chamfer.
  void hudPanel(int x, int y, int w, int h, uint16_t fill, uint16_t line, int cut = -1) {
    if (!_d || w <= 0 || h <= 0) return;
    lock();
    int X = _ox + x * K, Y = _oy + y * K, W = w * K, H = h * K;
    int c = cut < 0 ? skiHud.cut : cut;
    if (c > H / 3) c = H / 3;
    if (skiHud.cut == 0 && skiHud.radius > 0) {          // rounded theme (Race)
      int rr = skiHud.radius;
      if (fill != 0x0000) skiRoundFill(_d, X, Y, W, H, rr, fill);
      if (line != fill) skiRoundLine(_d, X, Y, W, H, rr, skiHud.lw, line);
    } else {
      if (skiHud.cut == 0) c = 0;                          // square theme (Cockpit)
      if (fill != 0x0000) skiChamferFill(_d, X, Y, W, H, c, fill);
      if (line != fill) skiChamferLine(_d, X, Y, W, H, c, skiHud.lw, line);
    }
    markL(x, y, w, h);
    unlock();
  }
  // Background grid origin for an off-screen canvas that will be pushed at x,y (CYD px)
  void setGridOrigin(int x, int y) { _grid = true; _gox = x * K; _goy = y * K; }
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
    if (skiHud.on && c == 0x0000) { fillRect(x, y, w, h, c); return; }
    if (skiHud.on) {             // HUD: rounded shapes become chamfered (small radii: square)
      lock();
      int H = h * K, cut = r >= 4 ? (skiHud.cut < H / 3 ? skiHud.cut : H / 3) : 0;
      if (skiHud.cut == 0 && skiHud.radius > 0 && r >= 4) skiRoundFill(_d, _ox + x * K, _oy + y * K, w * K, H, skiHud.radius, c);
      else skiChamferFill(_d, _ox + x * K, _oy + y * K, w * K, H, cut, c);
      markL(x, y, w, h);
      unlock();
      return;
    }
    lock(); _d->fillSmoothRoundRect(_ox + x * K, _oy + y * K, w * K, h * K, r * K, c); markL(x, y, w, h); unlock();
  }
  void drawRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
    if (!_d || w <= 0 || h <= 0) return;
    if (skiHud.on) {
      lock();
      int H = h * K, cut = r >= 4 ? (skiHud.cut < H / 3 ? skiHud.cut : H / 3) : 0;
      if (skiHud.cut == 0 && skiHud.radius > 0 && r >= 4) skiRoundLine(_d, _ox + x * K, _oy + y * K, w * K, H, skiHud.radius, skiHud.lw, c);
      else skiChamferLine(_d, _ox + x * K, _oy + y * K, w * K, H, cut, skiHud.lw, c);
      markL(x, y, w, h);
      unlock();
      return;
    }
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
  bool _grid = false;        // draw the HUD grid in backdrop fills (screen, or canvases with an origin)
  int _gox = 0, _goy = 0;    // native screen position of this target's 0,0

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
// Everything is drawn into _fb, a full-screen canvas in PSRAM in the layout's orientation. Each
// drawing call records the area it touched. A 60 fps task hands that area to the P4's PPA
// (hardware scale-rotate-mirror, DMA), which rotates it straight into the DSI frame buffer: the
// CPU never does the per-pixel rotation. The PPA's rotation / mirror / byte order are found by a
// self-test at start-up against what M5GFX itself writes, so any Tab5 panel revision works.
// If the PPA or the test fails, drawing goes straight onto the panel instead (no canvas).
class SkiTab5Canvas : public SkiGfx {
public:
  void init() {
    if (!skiDispMux) skiDispMux = xSemaphoreCreateRecursiveMutex();
    _lock = true;
    _dirty = &_dr;
    clearDirty();
    // M5GFX's frame-buffer panel defaults to "auto display" (a cache write-back after every call).
    M5.Display.setAutoDisplay(false);
    if (!_ppa) {
      ppa_client_config_t cc = {};
      cc.oper_type = PPA_OPERATION_SRM;
      cc.max_pending_trans_num = 1;
      if (ppa_register_client(&cc, &_ppa) != ESP_OK) _ppa = nullptr;
      if (_ppa) {
        _ppaDone = xSemaphoreCreateBinary();
        ppa_event_callbacks_t cb = {};
        cb.on_trans_done = ppaDoneIsr;
        if (!_ppaDone || ppa_client_register_event_callbacks(_ppa, &cb) != ESP_OK) {
          ppa_unregister_client(_ppa);
          _ppa = nullptr;
        }
      }
    }
    setRotation(0);
    if (!_task) xTaskCreatePinnedToCore(taskThunk, "skiPresent", 16384, this, 3, &_task, 0);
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
    _hw = _ppa && !_ppaStuck && ppaSetup(dw, dh);
    if (_hw) {
      _d = &_fb;
    } else {
      _d = &M5.Display;          // fallback: draw straight onto the panel
    }
    Serial.printf("[TAB5] display: %s\n", _hw ? "PPA hardware rotate" : "direct to panel (no PPA)");
    _grid = true; _gox = 0; _goy = 0;
    _d->fillScreen(TFT_BLACK);
    _lw = w; _lh = h; _ox = 0; _oy = 0;
    _wide = false;
    _panelDue = 0;
    _panelHash = 0;
    mark(0, 0, dw, dh);
    unlock();
  }
  // Full-width page (landscape only): the layout gets all 1280 px and the side panel steps
  // aside. Turning it off brings the panel straight back.
  void setWide(bool on) {
    if (!(_rot & 1)) on = false;
    if (on == _wide) return;
    lock();
    _wide = on;
    _lw = on ? M5.Display.width() / K : 320;
    if (!on) { _panelHash = 0; _panelDue = 0; }
    unlock();
  }
  bool isWide() const { return _wide; }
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
  bool _wide = false;
  M5Canvas _fb;
  uint16_t* _fbMem = nullptr;
  int _fbW = 0, _fbH = 0;
  DirtyRect _dr;
  M5Canvas _panel;
  bool _panelOk = false;
  unsigned long _panelDue = 0;
  uint32_t _panelHash = 0;

  // PPA (hardware rotate) state
  ppa_client_handle_t _ppa = nullptr;
  bool _hw = false;
  uint16_t* _nat = nullptr;                // DSI frame buffer (native portrait)
  uint32_t _natLen = 0;
  int _nw = 0, _nh = 0;                    // native size
  int _ox0 = 0, _oy0 = 0;                  // native position of logical (0,0)
  int _xdx = 0, _xdy = 0, _ydx = 0, _ydy = 0;   // native step per logical x / y
  ppa_srm_rotation_angle_t _ang = PPA_SRM_ROTATION_ANGLE_0;
  SemaphoreHandle_t _ppaDone = nullptr;
  static bool ppaDoneIsr(ppa_client_handle_t, ppa_event_data_t*, void* user) {
    BaseType_t woke = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)user, &woke);
    return woke == pdTRUE;
  }
  // Run one PPA job; give up after 250 ms instead of waiting for ever
  bool ppaRun(ppa_srm_oper_config_t& c) {
    c.mode = PPA_TRANS_MODE_NON_BLOCKING;
    c.user_data = _ppaDone;
    xSemaphoreTake(_ppaDone, 0);
    if (ppa_do_scale_rotate_mirror(_ppa, &c) != ESP_OK) return false;
    if (xSemaphoreTake(_ppaDone, pdMS_TO_TICKS(250)) != pdTRUE) {
      Serial.println("[TAB5] PPA job timed out");
      _ppaStuck = true;
      return false;
    }
    return true;
  }
  bool _ppaStuck = false;
  bool _mx = false, _swap = true;

  void clearDirty() { _dr.x0 = _dr.y0 = 1 << 30; _dr.x1 = _dr.y1 = -(1 << 30); }

  static void taskThunk(void* p) {
    SkiTab5Canvas* self = (SkiTab5Canvas*)p;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
      self->tick();
      vTaskDelayUntil(&last, pdMS_TO_TICKS(16));
    }
  }

  // Find where M5GFX puts logical pixels in the frame buffer, then find the PPA settings that
  // reproduce that from a canvas. Returns false (use direct drawing) if anything is off.
  bool ppaSetup(int dw, int dh) {
    auto* pnl = M5.Display.getPanel();
    if (!pnl) return false;
    auto* dsi = static_cast<lgfx::Panel_DSI*>(pnl);
    if (!dsi->getBusDSI()) return false;
    _nat = (uint16_t*)dsi->config_detail().buffer;
    _nw = pnl->config().memory_width; _nh = pnl->config().memory_height;
    _natLen = (uint32_t)_nw * _nh * 2;
    if (!_nat || _nw <= 0 || _nh <= 0 || ((uintptr_t)_nat & 63) || (_natLen & 63)) return false;

    // 1. logical -> native map, from three marker pixels drawn by M5GFX
    M5.Display.fillScreen(TFT_BLACK);
    M5.Display.drawPixel(0, 0, (uint16_t)0xF800);
    M5.Display.drawPixel(1, 0, (uint16_t)0x07E0);
    M5.Display.drawPixel(0, 1, (uint16_t)0x001F);
    M5.Display.display();
    int pos[3] = { -1, -1, -1 };
    const uint16_t mk[3] = { 0xF800, 0x07E0, 0x001F };
    for (uint32_t i = 0, n = (uint32_t)_nw * _nh; i < n; i++) {
      uint16_t v = _nat[i];
      if (!v) continue;
      for (int k = 0; k < 3; k++) if (v == mk[k] && pos[k] < 0) pos[k] = (int)i;
    }
    M5.Display.fillScreen(TFT_BLACK);
    M5.Display.display();
    if (pos[0] < 0 || pos[1] < 0 || pos[2] < 0) return false;
    _ox0 = pos[0] % _nw; _oy0 = pos[0] / _nw;
    _xdx = pos[1] % _nw - _ox0; _xdy = pos[1] / _nw - _oy0;
    _ydx = pos[2] % _nw - _ox0; _ydy = pos[2] / _nw - _oy0;
    if (abs(_xdx) + abs(_xdy) != 1 || abs(_ydx) + abs(_ydy) != 1 || (_xdx != 0) == (_ydx != 0)) return false;

    // 2. canvas the size of the screen, cache-line aligned for the DMA
    if (!_fbMem || _fbW != dw || _fbH != dh) {
      if (_fbMem) { heap_caps_free(_fbMem); _fbMem = nullptr; }
      _fbMem = (uint16_t*)heap_caps_aligned_calloc(128, 1, (size_t)dw * dh * 2, MALLOC_CAP_SPIRAM);
      if (!_fbMem) return false;
      _fbW = dw; _fbH = dh;
      _fb.setBuffer(_fbMem, dw, dh, 16);
    }

    // 3. self-test the PPA on a small pattern drawn the same way (same pixel format)
    const int TW = 8, TH = 4;
    M5Canvas t;
    t.setPsram(true);
    t.setColorDepth(16);
    if (!t.createSprite(TW, TH)) return false;
    for (int y = 0; y < TH; y++) for (int x = 0; x < TW; x++) t.drawPixel(x, y, (uint16_t)((y * TW + x + 1) * 0x0421));
    const bool xAlongNx = (_xdx != 0);
    const int ow = xAlongNx ? TW : TH, oh = xAlongNx ? TH : TW;
    const size_t OSZ = 1024;
    uint16_t* o = (uint16_t*)heap_caps_aligned_calloc(128, 1, OSZ, MALLOC_CAP_SPIRAM);
    if (!o) return false;
    const int sx = _xdx + _ydx, sy = _xdy + _ydy;     // -1 means that native axis runs backwards
    const int bx = sx < 0 ? ow - 1 : 0, by = sy < 0 ? oh - 1 : 0;
    bool found = false;
    for (int sw = 0; sw < 2 && !found; sw++)
      for (int an = 0; an < 4 && !found; an++)
        for (int mx = 0; mx < 2 && !found; mx++) {
          memset(o, 0, OSZ);
          esp_cache_msync(o, OSZ, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
          ppa_srm_oper_config_t c = {};
          c.in.buffer = t.getBuffer(); c.in.pic_w = TW; c.in.pic_h = TH;
          c.in.block_w = TW; c.in.block_h = TH; c.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
          c.out.buffer = o; c.out.buffer_size = OSZ; c.out.pic_w = ow; c.out.pic_h = oh;
          c.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
          c.rotation_angle = (ppa_srm_rotation_angle_t)an;
          c.scale_x = 1.0f; c.scale_y = 1.0f;
          c.mirror_x = mx; c.byte_swap = (sw == 0);
          if (!ppaRun(c)) { if (_ppaStuck) return false; continue; }
          esp_cache_msync(o, OSZ, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
          bool ok = true;
          for (int y = 0; y < TH && ok; y++) for (int x = 0; x < TW && ok; x++) {
            int nx = bx + x * _xdx + y * _ydx, ny = by + x * _xdy + y * _ydy;
            if (o[ny * ow + nx] != (uint16_t)((y * TW + x + 1) * 0x0421)) ok = false;
          }
          if (ok) { found = true; _ang = c.rotation_angle; _mx = mx; _swap = c.byte_swap; }
        }
    heap_caps_free(o);
    t.deleteSprite();
    Serial.printf("[TAB5] PPA self-test: %s (native %dx%d, angle %d, mirror %d, swap %d)\n",
                  found ? "ok" : "FAILED", _nw, _nh, (int)_ang * 90, (int)_mx, (int)_swap);
    return found;
  }

  bool ppaBlit(int ax, int ay, int bx, int by) {
    // native rectangle covered by the logical one
    int n1x = _ox0 + ax * _xdx + ay * _ydx, n1y = _oy0 + ax * _xdy + ay * _ydy;
    int n2x = _ox0 + (bx - 1) * _xdx + (by - 1) * _ydx, n2y = _oy0 + (bx - 1) * _xdy + (by - 1) * _ydy;
    // make sure the CPU's drawing of those rows has left the cache before the DMA reads it
    uintptr_t r0 = (uintptr_t)(_fbMem + (size_t)ay * _fbW) & ~(uintptr_t)127;
    uintptr_t r1 = ((uintptr_t)(_fbMem + (size_t)by * _fbW) + 127) & ~(uintptr_t)127;
    esp_cache_msync((void*)r0, r1 - r0, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    ppa_srm_oper_config_t c = {};
    c.in.buffer = _fbMem; c.in.pic_w = _fbW; c.in.pic_h = _fbH;
    c.in.block_w = bx - ax; c.in.block_h = by - ay;
    c.in.block_offset_x = ax; c.in.block_offset_y = ay;
    c.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    c.out.buffer = _nat; c.out.buffer_size = _natLen;
    c.out.pic_w = _nw; c.out.pic_h = _nh;
    c.out.block_offset_x = n1x < n2x ? n1x : n2x;
    c.out.block_offset_y = n1y < n2y ? n1y : n2y;
    c.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    c.rotation_angle = _ang;
    c.scale_x = 1.0f; c.scale_y = 1.0f;
    c.mirror_x = _mx; c.byte_swap = _swap;
    return ppaRun(c);
  }

  void presentLocked() {
    if (_dr.x1 <= _dr.x0 || _dr.y1 <= _dr.y0) return;
    if (_hw) {
      int ax = _dr.x0 > 0 ? _dr.x0 : 0, ay = _dr.y0 > 0 ? _dr.y0 : 0;
      int bx = _dr.x1 < _fbW ? _dr.x1 : _fbW, by = _dr.y1 < _fbH ? _dr.y1 : _fbH;
      clearDirty();
      if (bx > ax && by > ay && !ppaBlit(ax, ay, bx, by)) {
        // PPA refused: put the canvas up once in software and draw directly from now on
        Serial.println("[TAB5] PPA blit failed; drawing directly");
        _hw = false;
        _fb.pushSprite(&M5.Display, 0, 0);
        _d = &M5.Display;
        M5.Display.display();
      }
      return;
    }
    M5.Display.display();
    clearDirty();
  }

  void tick() {
    unsigned long now = millis();
    if (skiPanelDraw && !_wide && (long)(now - _panelDue) >= 0) {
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
          // Under the lock: the panel has its own canvas, but the VLW fonts are shared with the
          // main screen and keep a read position, so two tasks drawing text at once corrupt it.
          lock();
          skiPanelDraw(_panel, pw, ph);
          unlock();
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

// Copyright (C) 2026 SKIrf Labs. Part of SKIrf Wardriver, free software under the GNU GPL v3 or later (see ../../LICENSE).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Cockpit and Race themes: their own full-width home, live-run and settings pages (landscape).
// Designed in the Tab5 theme studio. Everything here draws through the same kit as the rest of
// the app (paintRegion canvases, drawThemedButton, the theme's fonts and colours) and keeps the
// same actions and touch rules; only layout and decoration differ.
//
//   Cockpit (pageStyle 2): fighter MFD. Buttons are labels on the screen edges (option select
//     buttons), heading tape on top, speed and altitude tapes on the sides, a B-scope of contacts.
//   Race (pageStyle 3): race-car dash. Shift lights (satellites at home, sweep progress in a run),
//     a tach with a gear letter, a huge unique count, a timing tower of the strongest catches.

// ---------- shared ----------
SkiCanvas wideCv(&tft);   // one persistent PSRAM canvas for the animated hero (B-scope)
int wideCvW = 0, wideCvH = 0;
SkiCanvas* wideCanvas(int w, int h) {
  if (w != wideCvW || h != wideCvH) {
    wideCv.deleteSprite();
    wideCv.setColorDepth(16);
    wideCv.setPsram(true);
    if (!wideCv.createSprite(w, h)) { wideCvW = wideCvH = 0; return nullptr; }
    wideCvW = w; wideCvH = h;
  }
  return &wideCv;
}

// Sweep progress 0..1 (1 between sweeps), or -1 when not recording / waiting for GPS
float wdSweepFrac() {
  if (!wardriveActive || wdWaitingGps) return -1;
  unsigned long now = millis();
  if (scanPhase == 1) {
    unsigned long est = wdLastSweepMs ? (unsigned long)(wdLastSweepMs * 0.75f) : 3000UL;
    return min(1.0f, (now - wdPhaseStartMs) / (float)max(500UL, est)) * 0.75f;
  }
  if (scanPhase == 3) {
    unsigned long bl = (unsigned long)(proMode ? 2 : wdBleSec) * 1000UL;
    return 0.75f + min(1.0f, (now - wdPhaseStartMs) / (float)bl) * 0.25f;
  }
  return 1.0f;
}

static const char* const CK_PROF[3] = { "CAR", "MOTO", "WALK" };

// ======================= COCKPIT =======================
// Edge button (OSB) slots in CYD px on the 426 x 240 page: 't' / 'b' rows of 5, 'l' 5, 'r' 4
Rect ckOsbRect(char edge, int i) {
  int W = tft.width(), H = tft.height();
  switch (edge) {
    case 't': { int w = 58, g = 8, x0 = (W - (5 * w + 4 * g)) / 2; return { x0 + i * (w + g), 4, w, 24 }; }
    case 'b': { int w = 58, g = 8, x0 = (W - (5 * w + 4 * g)) / 2; return { x0 + i * (w + g), H - 28, w, 24 }; }
    case 'l': return { 4, 40 + i * 34, 50, 26 };
    default:  return { W - 54, 46 + i * 40, 50, 26 };
  }
}

void ckOsb(const Rect &r, const char* t, bool on, uint16_t col, char edge) {
  tapZone(r.x, r.y, r.w, r.h);
  tft.fillRect(r.x, r.y, r.w, r.h, TFT_BLACK);
  if (on) tft.hudPanel(r.x, r.y, r.w, r.h, 0x0000, col);
  int W = tft.width(), H = tft.height();
  if (edge == 't') tft.fillRect(r.x + r.w / 2, 0, 1, max(1, r.y - 1), UI_LINE);
  else if (edge == 'b') tft.fillRect(r.x + r.w / 2, r.y + r.h + 1, 1, max(1, H - r.y - r.h - 1), UI_LINE);
  else if (edge == 'l') tft.fillRect(0, r.y + r.h / 2, max(1, r.x - 1), 1, UI_LINE);
  else tft.fillRect(r.x + r.w + 1, r.y + r.h / 2, max(1, W - r.x - r.w - 1), 1, UI_LINE);
  tft.setFont(F_M);
  if (tft.textWidth(t) > r.w - 6) tft.setFont(F_S);
  if (tft.textWidth(t) > r.w - 4) tft.setFont(F_XS);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(col, TFT_BLACK);
  tft.drawString(t, r.x + r.w / 2, r.y + r.h / 2 + 1);
  uiResetFont();
}

// Vertical tape: ticks every `step`, value boxed in the middle
void ckTape(SkiGfx &g, int bx, int by, int w, int h, float v, int step, float pxPerUnit, const char* unit, bool left) {
  g.setFont(F_XS);
  g.setTextColor(UI_MUTE);
  float span = (h / 2) / pxPerUnit;
  for (int u = (int)floorf((v - span) / step) * step; u <= v + span; u += step) {
    int y = by + h / 2 - (int)((u - v) * pxPerUnit);
    if (y < by + 14 || y > by + h - 2) continue;
    char b[8];
    snprintf(b, sizeof(b), "%d", u);
    if (left) { g.drawFastHLine(bx + w - 6, y, 6, UI_MUTE); g.setTextDatum(MR_DATUM); g.drawString(b, bx + w - 9, y); }
    else { g.drawFastHLine(bx, y, 6, UI_MUTE); g.setTextDatum(ML_DATUM); g.drawString(b, bx + 9, y); }
  }
  g.setTextDatum(TC_DATUM);
  g.drawString(unit, bx + w / 2, by + 1);
  int cy = by + h / 2;
  g.fillRect(bx + 2, cy - 9, w - 4, 18, UI_CARD);
  g.drawRect(bx + 2, cy - 9, w - 4, 18, getAccent());
  char vb[8];
  snprintf(vb, sizeof(vb), "%d", (int)lroundf(v));
  g.setFont(F_S);
  g.setTextDatum(MC_DATUM);
  g.setTextColor(getAccent(), UI_CARD);
  g.drawString(vb, bx + w / 2, cy + 1);
}

void ckHeading(SkiGfx &g, int bx, int by, int w, int h, float deg) {
  static const char* const card[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
  int cx = bx + w / 2;
  float pxd = w / 70.0f;
  g.setFont(F_XS);
  g.setTextDatum(BC_DATUM);
  g.setTextColor(UI_MUTE);
  for (int d = (int)deg - 35; d <= (int)deg + 35; d++) {
    int x = cx + (int)((d - deg) * pxd);
    if (x < bx || x > bx + w) continue;
    int dd = ((d % 360) + 360) % 360;
    if (dd % 5 == 0) g.drawFastVLine(x, by + h - (dd % 15 ? 3 : 6), dd % 15 ? 3 : 6, UI_MUTE);
    if (dd % 15 == 0) {
      char b[6];
      if (dd % 45 == 0) snprintf(b, sizeof(b), "%s", card[dd / 45]); else snprintf(b, sizeof(b), "%d", dd);
      g.drawString(b, x, by + h - 6);
    }
  }
  g.fillTriangle(cx - 4, by + h, cx + 4, by + h, cx, by + h - 5, getAccent());
}

// B-scope: azimuth across, range up (strong = close = low). Square 2.4 GHz, diamond 5 GHz, circle BLE.
void ckScope(SkiGfx &g, int w, int h, unsigned long now) {
  uint16_t ln = UI_LINE;
  g.fillScreen(TFT_BLACK);
  for (int k = 1; k < 4; k++) { g.drawFastHLine(0, h * k / 4, w, ln); g.drawFastVLine(w * k / 4, 0, h, ln); }
  g.drawRect(0, 0, w, h, ln);
  g.setFont(F_XS);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(UI_MUTE);
  static const char* const rng[4] = { "FAR", "", "", "NEAR" };
  for (int k = 0; k < 4; k++) if (rng[k][0]) g.drawString(rng[k], 3, h * k / 4 + 2);
  int cx = w / 2;
  g.drawLine(cx - 6, h - 2, cx, h - 9, getAccent());
  g.drawLine(cx, h - 9, cx + 6, h - 2, getAccent());
  int shown = 0;
  for (int i = 0; i < 28; i++) {
    Blip &b = scopeBlips[i];
    if (!b.t) continue;
    unsigned long age = now - b.t;
    if (age > 14000) continue;
    uint8_t lvl = (uint8_t)(255 - age * 200 / 14000);
    uint16_t c = blend565(skiHud.bg, blipColor(b.kind), lvl);
    int x = 6 + b.ang * (w - 12) / 255;
    int y = 8 + b.rad * (h - 20) / 255;
    if (b.kind == 3) g.drawCircle(x, y, 3, c);
    else if (b.kind == 2) { g.drawLine(x, y - 4, x + 4, y, c); g.drawLine(x + 4, y, x, y + 4, c); g.drawLine(x, y + 4, x - 4, y, c); g.drawLine(x - 4, y, x, y - 4, c); }
    else g.drawRect(x - 3, y - 3, 7, 7, c);
    shown++;
  }
  if (!shown) {
    g.setTextDatum(MC_DATUM);
    g.setTextColor(UI_DIM);
    g.drawString(wardriveActive ? "NO CONTACTS YET" : "NO CONTACTS", w / 2, h / 2);
  }
}

void ckDrawScopeAt(const Rect &R) {
  SkiCanvas* cv = wideCanvas(R.w, R.h);
  if (!cv) return;
  ckScope(*cv, R.w, R.h, millis());
  cv->pushSprite(R.x, R.y);
}

void ckDrawTapes(const Rect &hd, const Rect &tl, const Rect &tr) {
  paintRegion(hd.x, hd.y, hd.w, hd.h, [&](SkiGfx &g, int bx, int by) { ckHeading(g, bx, by, hd.w, hd.h, (float)gpsCourse); });
  paintRegion(tl.x, tl.y, tl.w, tl.h, [&](SkiGfx &g, int bx, int by) { ckTape(g, bx, by, tl.w, tl.h, (float)gpsSpeed, 5, 4.0f, "MPH", true); });
  paintRegion(tr.x, tr.y, tr.w, tr.h, [&](SkiGfx &g, int bx, int by) { ckTape(g, bx, by, tr.w, tr.h, (float)(gpsAlt * 3.28084), 50, 0.4f, "FT", false); });
}

// ---- Cockpit home ----
// geometry: hd = heading tape, tl / tr = tapes, scope = B-scope
static Rect ckHd() { return { 107, 32, 212, 14 }; }
static Rect ckTl() { return { 12, 54, 38, 136 }; }
static Rect ckTr() { return { tft.width() - 50, 54, 38, 136 }; }

void ckNav() {
  int W = tft.width();
  bool ok = gpsValid;
  uint16_t c = ok ? getAccent() : C_WARN;
  tft.fillRect(W - 46, 6, 42, 20, TFT_BLACK);
  tft.drawRect(W - 46, 6, 42, 20, c);
  tft.setFont(F_XS);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(c, TFT_BLACK);
  tft.drawString(ok ? "NAV" : "GPS", W - 25, 16);
  uiResetFont();
}

// ======================= RACE =======================
// Shift lights: n LEDs, green / yellow / red; `lit` of them on, or all blue (`flash`)
void raceShift(const Rect &R, int lit, bool flash) {
  paintRegion(R.x, R.y, R.w, R.h, [&](SkiGfx &g, int bx, int by) {
    const int n = 15;
    float slot = R.w / (float)n;
    int rr = min((int)(slot / 2) - 2, R.h / 2 - 1);
    for (int i = 0; i < n; i++) {
      uint16_t c = flash ? C_BLE : (i < 6 ? C_W24 : (i < 11 ? C_W5 : getAccent()));
      int cx = bx + (int)(slot * i + slot / 2), cy = by + R.h / 2;
      bool on = flash || i < lit;
      g.fillCircle(cx, cy, rr, on ? c : blend565(skiHud.bg, c, 40));
      g.drawCircle(cx, cy, rr, blend565(skiHud.bg, c, on ? 255 : 90));
    }
  });
}

// Tach: 0..10 arc, red from 8, needle, gear letter in the middle
void raceTach(const Rect &R, float val, const char* gear, const char* cap) {
  paintRegion(R.x, R.y, R.w, R.h, [&](SkiGfx &g, int bx, int by) {
    int cx = bx + R.w / 2, cy = by + R.h * 56 / 100, rad = min(R.w, R.h) * 46 / 100;
    const float a0 = 144.0f, span = 252.0f;   // LGFX degrees, clockwise from 3 o'clock
    g.fillArc(cx, cy, rad - 7, rad, a0, a0 + span, UI_LINE);
    g.fillArc(cx, cy, rad - 7, rad, a0 + span * 0.8f, a0 + span, getAccent());
    g.setFont(F_S);
    g.setTextDatum(MC_DATUM);
    for (int k = 0; k <= 10; k++) {
      float a = (a0 + span * k / 10) * DEG_TO_RAD;
      uint16_t tc = k >= 8 ? getAccent() : UI_TEXT;
      g.drawLine(cx + (int)((rad - 14) * cosf(a)), cy + (int)((rad - 14) * sinf(a)), cx + (int)((rad - 8) * cosf(a)), cy + (int)((rad - 8) * sinf(a)), tc);
      char b[4];
      snprintf(b, sizeof(b), "%d", k);
      g.setTextColor(UI_MUTE);
      g.drawString(b, cx + (int)((rad - 24) * cosf(a)), cy + (int)((rad - 24) * sinf(a)));
    }
    float an = (a0 + span * constrain(val, 0.0f, 10.0f) / 10) * DEG_TO_RAD;
    int nx = cx + (int)((rad - 10) * cosf(an)), ny = cy + (int)((rad - 10) * sinf(an));
    g.drawLine(cx, cy, nx, ny, getAccent());
    g.drawLine(cx + 1, cy, nx + 1, ny, getAccent());
    g.fillCircle(cx, cy, 4, UI_TEXT);
    g.setFont(F_XL);
    g.setTextDatum(MC_DATUM);
    g.setTextColor(UI_TEXT);
    g.drawString(gear, cx, cy + rad * 55 / 100);
    g.setFont(F_XS);
    g.setTextColor(UI_MUTE);
    g.drawString(cap, cx, by + R.h - 6);
  });
}

static void racePill(int &x, int y, const char* t, uint16_t dot, bool on) {
  tft.setFont(F_XS);
  int w = tft.textWidth(t) + 22;
  if (x + w > tft.width() - 8) return;
  tft.fillRect(x, y, w, 18, TFT_BLACK);
  tft.drawRoundRect(x, y, w, 18, 9, UI_LINE);
  tft.fillCircle(x + 9, y + 9, 3, on ? dot : UI_DIM);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(on ? UI_TEXT : UI_DIM, TFT_BLACK);
  tft.drawString(t, x + 16, y + 10);
  x += w + 6;
}

// ======================= HOME (both) =======================
void studioHomeGeo(HomeGeo &G) {
  int W = tft.width();
  G.land = true;
  G.lane = { 0, 0, 0, 0 };
  if (pageStyle() == 2) {
    G.primary = ckOsbRect('t', 0);
    for (int i = 0; i < 3; i++) G.sec[i] = ckOsbRect('t', i + 1);
    for (int i = 0; i < 3; i++) G.prof[i] = ckOsbRect('b', i + 1);
    G.nprof = 3;
    G.scope = { 62, 52, W - 124, 138 };
  } else {
    G.primary = { W - 12 - 108, 30, 108, 70 };
    for (int i = 0; i < 3; i++) G.sec[i] = { W - 12 - 108, 106 + i * 31, 108, 27 };
    G.scope = { 128, 26, 172, 170 };   // tach
    G.nprof = 0;
  }
}

void studioHomePrimary(const Rect &r) {
  if (pageStyle() == 2) {
    ckOsb(r, wardriveActive ? "REC" : "WDRV", true, wardriveActive ? C_BAD : getAccent(), 't');
    return;
  }
  uint16_t f = wardriveActive ? C_BAD : getAccent(), ink = inkOn(f);
  tapZone(r.x, r.y, r.w, r.h);
  tft.fillRect(r.x, r.y, r.w, r.h, TFT_BLACK);
  tft.hudPanel(r.x, r.y, r.w, r.h, f, f);
  // chequered strip along the top
  for (int x = r.x + 6, k = 0; x < r.x + r.w - 6; x += 4, k++) {
    tft.fillRect(x, r.y + 3, 4, 2, (k & 1) ? ink : f);
    tft.fillRect(x, r.y + 5, 4, 2, (k & 1) ? f : ink);
  }
  tft.setFont(F_L);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(ink, f);
  tft.drawString(wardriveActive ? "Recording" : "Start", r.x + r.w / 2, r.y + r.h / 2 - 2);
  char sub[32], a[16];
  if (wardriveActive) { fmtNum(sessionUnique(), a, sizeof(a)); snprintf(sub, sizeof(sub), "%s unique", a); }
  else snprintf(sub, sizeof(sub), "%s profile", wdTransportLabel(-1));
  tft.setFont(F_XS);
  tft.setTextColor(blend565(f, ink, 200), f);
  tft.drawString(sub, r.x + r.w / 2, r.y + r.h - 10);
  uiResetFont();
}

void studioHomeStatus(const char* c6l, bool wifiOn) {
  int W = tft.width(), H = tft.height();
  if (pageStyle() == 2) {
    ckNav();
    int y = H - 46;
    tft.fillRect(62, y, W - 124, 14, TFT_BLACK);
    tft.setFont(F_XS);
    tft.setTextDatum(ML_DATUM);
    char sat[16], best[16];
    snprintf(sat, sizeof(sat), "%d %s", gpsSats, gpsValid ? "3D" : "--");
    fmtNum(recBestSession, best, sizeof(best));
    struct { const char* k; const char* v; } it[5] = {
      { "SAT", sat },
#if SKIRF_TAB5_5GHZ
      { "C5", c5.linked() ? "LINK" : "OFF" },
#else
      { "", "" },
#endif
      { "C6", c6l }, { "LOG", sdReady ? "SD" : (logUseLittleFS ? "FLASH" : "NONE") }, { "BEST", best } };
    int x = 64;
    for (auto &e : it) {
      if (!e.k[0]) continue;
      tft.setTextColor(UI_MUTE, TFT_BLACK);
      int kw = tft.drawString(e.k, x, y + 7);
      tft.setTextColor(getAccent(), TFT_BLACK);
      int vw = tft.drawString(e.v, x + kw + 4, y + 7);
      x += kw + 4 + vw + 14;
      if (x > W - 70) break;
    }
    uiResetFont();
    return;
  }
  // Race: status pills along the bottom
  int x = 12, y = H - 26;
  tft.fillRect(0, y - 1, W, 20, TFT_BLACK);
  char g[20];
  snprintf(g, sizeof(g), "GPS %s %d", gpsValid ? "3D" : "no fix", gpsSats);
  racePill(x, y, g, C_W24, true);
#if SKIRF_TAB5_5GHZ
  racePill(x, y, "C5 5 GHz", C_W24, c5.linked());
#endif
  char c6[28];
  snprintf(c6, sizeof(c6), "C6 %s", c6l);
  racePill(x, y, c6, C_W24, true);
  racePill(x, y, sdReady ? "SD card" : "Flash", C_W24, sdReady || logUseLittleFS);
  racePill(x, y, "LAN", C_W24, wifiOn);
  uiResetFont();
}

void studioHomeDraw() {
  HomeGeo G; homeGeo(G);
  int W = tft.width();
  if (pageStyle() == 2) {
    studioHomePrimary(G.primary);
    static const char* const sec[3] = { "GPS", "LOG", "SET" };
    for (int i = 0; i < 3; i++) ckOsb(G.sec[i], sec[i], false, getAccent(), 't');
    for (int i = 0; i < 3; i++) ckOsb(G.prof[i], CK_PROF[i], wdTransport == i, getAccent(), 'b');
    tft.drawRect(G.scope.x - 1, G.scope.y - 1, G.scope.w + 2, G.scope.h + 2, UI_LINE);
    drawHomeStatusBar();
    studioHomeTick(true);
    return;
  }
  // Race
  studioHomePrimary(G.primary);
  static const char* const sec[3] = { "GPS", "LOGS", "SETTINGS" };
  for (int i = 0; i < 3; i++) drawThemedButton(G.sec[i].x, G.sec[i].y, G.sec[i].w, G.sec[i].h, sec[i], getBtnFill(), TFT_WHITE);
  Rect L = { 12, 30, 108, 166 };
  paintRegion(L.x, L.y, L.w, L.h, [&](SkiGfx &g, int bx, int by) {
    uint16_t f = uiCardFill();
    uiCardOn(g, bx, by, L.w, L.h, UI_LINE, false, f);
    char a[16];
    struct { const char* k; uint32_t v; uint16_t c; } rows[3] = {
      { "BEST RUN", recBestSession, getAccent() }, { "RUNS", recSessions, UI_TEXT }, { "LIFETIME", recLifetime, UI_TEXT } };
    for (int i = 0; i < 3; i++) {
      int y = by + 8 + i * 52;
      g.setFont(F_XS);
      g.setTextDatum(TL_DATUM);
      g.setTextColor(UI_MUTE, f);
      g.drawString(rows[i].k, bx + 10, y);
      fmtNum(rows[i].v, a, sizeof(a));
      g.setFont(F_L);
      if (g.textWidth(a) > L.w - 20) g.setFont(F_M);
      g.setTextColor(rows[i].c, f);
      g.drawString(a, bx + 10, y + 12);
    }
  });
  (void)W;
  drawHomeStatusBar();
  studioHomeTick(true);
}

// Animated / live parts of the home page (called ~15 x a second from scopeTick)
void studioHomeTick(bool force) {
  static unsigned long lastTapes = 0, lastScope = 0;
  static uint32_t lastSig = 0;
  unsigned long now = millis();
  HomeGeo G; homeGeo(G);
  if (pageStyle() == 2) {
    if (force || now - lastScope > 150) { lastScope = now; ckDrawScopeAt(G.scope); }
    if (force || now - lastTapes > 500) { lastTapes = now; ckDrawTapes(ckHd(), ckTl(), ckTr()); }
    return;
  }
  // Race: shift lights = satellites, tach = new catches per sweep (idle when not recording)
  int sats = gpsSats;
  float tv = wardriveActive ? min(10.0f, (sweepNew24 + sweepNew5 + sweepNewBle) / 10.0f) : 0.6f;
  uint32_t sig = (uint32_t)sats * 131u ^ (uint32_t)(tv * 100) * 7919u ^ (wardriveActive ? 0x55u : 0u);
  if (!force && sig == lastSig) return;
  lastSig = sig;
  int W = tft.width();
  raceShift({ 50, 6, W - 100, 16 }, min(15, sats), false);
  raceTach(G.scope, tv, wardriveActive ? "D" : "N", wardriveActive ? "NEW PER SWEEP x10" : (gpsValid ? "READY" : "WAITING FOR GPS"));
}

// ======================= LIVE RUN (both) =======================
// L.top = status text, L.prog = shift lights (Race) / nothing (Cockpit), L.tile[] = count blocks,
// L.wf = B-scope (Cockpit) / unique card (Race), L.hits = info line (Cockpit) / timing tower (Race),
// L.gps = speed card (Race), L.status = run timer card (Race)
void studioWdLayout(WdLayout &L) {
  int W = tft.width(), H = tft.height();
  for (int i = 0; i < 3; i++) L.band[i] = { 0, 0, 0, 0 };
  L.hero = L.lane = L.side = { 0, 0, 0, 0 };
  if (pageStyle() == 2) {
    L.btnMain = ckOsbRect('t', 0);
    L.btnHome = ckOsbRect('t', 1);
    L.top = { 210, 4, W - 210 - 52, 24 };
    L.prog = { 0, 0, 0, 0 };
    L.tiles = WD_BANDS + 1;
    for (int i = 0; i < 4; i++) L.tile[i] = { 56, 52 + i * 35, 130, 32 };
    L.wf = { 192, 52, W - 192 - 56, 138 };
    L.hits = { 56, H - 36, W - 112, 12 };
    L.status = L.gps = { 0, 0, 0, 0 };
    return;
  }
  L.prog = { 50, 6, W - 100, 16 };
  L.gps = { 12, 28, 96, 112 };
  L.wf = { 114, 28, 154, 112 };
  L.hits = { 274, 28, W - 274 - 12, 164 };
  L.tiles = WD_BANDS;
  int tw = (L.wf.x + L.wf.w - 12 - 8 * (L.tiles - 1)) / L.tiles;
  for (int i = 0; i < 4; i++) L.tile[i] = { 12 + i * (tw + 8), 146, tw, 46 };
  L.status = { 12, H - 40, 254, 34 };
  L.btnHome = { 272, H - 40, 64, 34 };
  L.btnMain = { 342, H - 40, W - 342 - 12, 34 };
  L.top = { 0, 0, 0, 0 };
}

static void ckBlock(SkiGfx &g, int bx, int by, int w, int h, const char* k, long v, const char* d, uint16_t col) {
  g.drawRect(bx, by, w, h, UI_LINE);
  g.setFont(F_XS);
  g.setTextDatum(ML_DATUM);
  g.setTextColor(UI_MUTE);
  g.drawString(k, bx + 5, by + h / 2);
  char a[16];
  fmtNum((uint32_t)v, a, sizeof(a));
  g.setFont(F_L);
  if (g.textWidth(a) > w - 60) g.setFont(F_M);
  g.setTextColor(col);
  g.drawString(a, bx + 30, by + h / 2 + 1);
  g.setFont(F_XS);
  g.setTextDatum(MR_DATUM);
  g.setTextColor(UI_MUTE);
  g.drawString(d, bx + w - 4, by + h / 2);
}

static void raceTower(SkiGfx &g, int bx, int by, int w, int h) {
  uint16_t f = uiCardFill();
  uiCardOn(g, bx, by, w, h, UI_LINE, false, f);
  g.setFont(F_XS);
  g.setTextDatum(TL_DATUM);
  g.setTextColor(UI_MUTE, f);
  g.drawString("POS", bx + 8, by + 5);
  g.drawString("NETWORK", bx + 32, by + 5);
  g.setTextDatum(TR_DATUM);
  g.drawString("DBM", bx + w - 8, by + 5);
  int n = proHitN, idx[PRO_HITS];
  for (int i = 0; i < n; i++) idx[i] = (proHitHead + PRO_HITS - 1 - i) % PRO_HITS;
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && proHits[idx[j]].rssi > proHits[idx[j - 1]].rssi; j--) { int t = idx[j]; idx[j] = idx[j - 1]; idx[j - 1] = t; }
  int rowH = 18, rows = min(n, (h - 20) / rowH);
  if (!n) {
    g.setTextDatum(TL_DATUM);
    g.setTextColor(UI_DIM, f);
    g.drawString("Nothing yet", bx + 8, by + 24);
    return;
  }
  for (int i = 0; i < rows; i++) {
    const ProHit &p = proHits[idx[i]];
    int y = by + 20 + i * rowH;
    g.drawFastHLine(bx + 6, y + rowH - 1, w - 12, UI_LINE);
    char pos[4];
    snprintf(pos, sizeof(pos), "P%d", i + 1);
    g.setFont(F_S);
    g.setTextDatum(ML_DATUM);
    g.setTextColor(i < 3 ? getAccent() : UI_MUTE, f);
    g.drawString(pos, bx + 8, y + rowH / 2);
    uint16_t bc = p.band == 2 ? C_W5 : (p.band == 3 ? C_BLE : C_W24);
    g.fillRect(bx + 30, y + 3, 3, rowH - 6, bc);
    char rs[8];
    snprintf(rs, sizeof(rs), "%d", p.rssi);
    g.setFont(F_XS);
    g.setTextDatum(MR_DATUM);
    g.setTextColor(UI_MUTE, f);
    int rw = g.textWidth(rs);
    g.drawString(rs, bx + w - 8, y + rowH / 2);
    String nm = p.name;
    int room = w - 38 - rw - 14;
    while (nm.length() > 3 && g.textWidth(nm.c_str()) > room) nm = nm.substring(0, nm.length() - 3) + "..";
    g.setTextDatum(ML_DATUM);
    g.setTextColor(UI_TEXT, f);
    g.drawString(nm.c_str(), bx + 38, y + rowH / 2);
  }
}

void studioWdPaint(WdLayout &L, bool all) {
  const char* lab[4] = { "2.4", "5G", "BLE", "TOT" };
  const uint16_t col[4] = { C_W24, C_W5, C_BLE, UI_TEXT };
  long tot[4] = { sessionWifi24Total, sessionWifi5Total, sessionBleTotal, (long)sessionUnique() };
  int nw[3] = { sweepNew24, sweepNew5, sweepNewBle };
  auto di = [&](int i) { return (WD_BANDS == 2 && i >= 1) ? i + 1 : i; };   // no 5 GHz: skip it
  char t[16];
  if (wardriveActive) fmtDur(millis() - wdStartMs, t, sizeof(t)); else snprintf(t, sizeof(t), "--:--");

  if (pageStyle() == 2) {
    // status text + NAV light + tapes (4 x a second)
    paintRegion(L.top.x, L.top.y, L.top.w, L.top.h, [&](SkiGfx &g, int bx, int by) {
      char b[40];
      float fr = wdSweepFrac();
      if (wardriveActive && fr >= 0) snprintf(b, sizeof(b), "REC T+%s  SWP %d%%", t, (int)(fr * 100));
      else if (wardriveActive) snprintf(b, sizeof(b), "REC T+%s  GPS WAIT", t);
      else snprintf(b, sizeof(b), "READY  %s", wdTransportLabel(-1));
      String s2 = b;
      s2.toUpperCase();
      g.setFont(F_S);
      g.setTextDatum(MR_DATUM);
      g.setTextColor(wardriveActive ? getAccent() : UI_MUTE);
      g.drawString(s2.c_str(), bx + L.top.w - 4, by + L.top.h / 2 + 1);
    });
    ckNav();
    static unsigned long lastTapes = 0;
    if (all || millis() - lastTapes > 500) { lastTapes = millis(); ckDrawTapes(ckHd(), ckTl(), ckTr()); }
    static unsigned long lastScope = 0;
    if (all || millis() - lastScope > 400) { lastScope = millis(); ckDrawScopeAt(L.wf); }
    if (!all) return;
    for (int i = 0; i < L.tiles; i++) {
      int k = (i == L.tiles - 1) ? 3 : di(i);
      char d[20];
      if (k < 3) snprintf(d, sizeof(d), nw[k] > 0 ? "+%d" : "", nw[k]); else snprintf(d, sizeof(d), "%lu ROWS", (unsigned long)rowsLogged);
      paintRegion(L.tile[i].x, L.tile[i].y, L.tile[i].w, L.tile[i].h, [&](SkiGfx &g, int bx, int by) { ckBlock(g, bx, by, L.tile[i].w, L.tile[i].h, lab[k], tot[k], d, col[k]); });
    }
    paintRegion(L.hits.x, L.hits.y, L.hits.w, L.hits.h, [&](SkiGfx &g, int bx, int by) {
      char b[80];
      snprintf(b, sizeof(b), "SWP %.1f S   DIST %.1f MI   SAT %d   %s", wdLastSweepMs / 1000.0f, wdDistM / 1609.344, gpsSats, wdTransportLabel(-1));
      String s2 = b;
      s2.toUpperCase();
      g.setFont(F_XS);
      g.setTextDatum(ML_DATUM);
      g.setTextColor(UI_MUTE);
      g.drawString(s2.c_str(), bx, by + L.hits.h / 2);
    });
    return;
  }

  // ---- Race ----
  float fr = wdSweepFrac();
  raceShift(L.prog, fr < 0 ? 0 : (int)(fr * 15 + 0.5f), fr >= 1.0f && scanPhase != 1 && scanPhase != 3);
  paintRegion(L.gps.x, L.gps.y, L.gps.w, L.gps.h, [&](SkiGfx &g, int bx, int by) {
    uint16_t f = uiCardFill();
    uiCardOn(g, bx, by, L.gps.w, L.gps.h, UI_LINE, false, f);
    char sp[8];
    snprintf(sp, sizeof(sp), "%d", gpsValid ? (int)lround(gpsSpeed) : 0);
    g.setFont(F_XL);
    g.setTextDatum(MC_DATUM);
    g.setTextColor(gpsValid ? UI_TEXT : UI_DIM, f);
    g.drawString(sp, bx + L.gps.w / 2, by + L.gps.h / 2 - 8);
    static const char* const card[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
    char u[16];
    snprintf(u, sizeof(u), "MPH  %s", card[((int)((gpsCourse + 22.5) / 45.0)) & 7]);
    g.setFont(F_XS);
    g.setTextColor(UI_MUTE, f);
    g.drawString(u, bx + L.gps.w / 2, by + L.gps.h - 12);
  });
  paintRegion(L.status.x, L.status.y, L.status.w, L.status.h, [&](SkiGfx &g, int bx, int by) {
    uint16_t f = uiCardFill();
    uiCardOn(g, bx, by, L.status.w, L.status.h, UI_LINE, false, f);
    int cy = by + L.status.h / 2;
    g.setFont(F_XS);
    g.setTextDatum(ML_DATUM);
    g.setTextColor(UI_MUTE, f);
    g.drawString("RUN", bx + 10, cy);
    g.setFont(F_L);
    g.setTextColor(wardriveActive ? UI_TEXT : UI_DIM, f);
    g.drawString(t, bx + 36, cy + 1);
    char sw[12];
    snprintf(sw, sizeof(sw), "%.2f", wdLastSweepMs / 1000.0f);
    g.setTextDatum(MR_DATUM);
    g.drawString(sw, bx + L.status.w - 10, cy + 1);
    int sw_w = g.textWidth(sw);
    g.setFont(F_XS);
    g.setTextColor(UI_MUTE, f);
    g.drawString("SWEEP", bx + L.status.w - 16 - sw_w, cy);
  });
  if (!all) return;
  paintRegion(L.wf.x, L.wf.y, L.wf.w, L.wf.h, [&](SkiGfx &g, int bx, int by) {
    uint16_t f = uiCardFill();
    uiCardOn(g, bx, by, L.wf.w, L.wf.h, getAccent(), false, f);
    g.setFont(F_XS);
    g.setTextDatum(TC_DATUM);
    g.setTextColor(UI_MUTE, f);
    g.drawString("UNIQUE", bx + L.wf.w / 2, by + 6);
    char a[16];
    fmtNum(sessionUnique(), a, sizeof(a));
    g.setFont(F_XL);
    if (g.textWidth(a) > L.wf.w - 14) g.setFont(F_L);
    g.setTextDatum(MC_DATUM);
    g.setTextColor(UI_TEXT, f);
    g.drawString(a, bx + L.wf.w / 2, by + L.wf.h / 2 + 2);
    int dn = nw[0] + nw[1] + nw[2];
    char d[12];
    snprintf(d, sizeof(d), "+%d", dn);
    g.setFont(F_S);
    int dw = g.textWidth(d) + 12, dx = bx + L.wf.w / 2 - (dw + 70) / 2, dy = by + L.wf.h - 22;
    g.fillRoundRect(dx, dy, dw, 16, 4, dn > 0 ? C_W24 : UI_LINE);
    g.setTextDatum(MC_DATUM);
    g.setTextColor(dn > 0 ? skiHud.bg : UI_MUTE, dn > 0 ? C_W24 : UI_LINE);
    g.drawString(d, dx + dw / 2, dy + 9);
    g.setFont(F_XS);
    g.setTextDatum(ML_DATUM);
    g.setTextColor(UI_MUTE, f);
    g.drawString("LAST SWEEP", dx + dw + 6, dy + 8);
  });
  for (int i = 0; i < L.tiles; i++) {
    int k = di(i);
    paintRegion(L.tile[i].x, L.tile[i].y, L.tile[i].w, L.tile[i].h, [&](SkiGfx &g, int bx, int by) {
      uint16_t f = uiCardFill();
      uiCardOn(g, bx, by, L.tile[i].w, L.tile[i].h, col[k], false, f);
      static const char* const nm[3] = { "2.4 GHZ", "5 GHZ", "BLE" };
      g.setFont(F_XS);
      g.setTextDatum(TL_DATUM);
      g.setTextColor(col[k], f);
      g.drawString(nm[k], bx + 8, by + 5);
      char a[16];
      fmtNum((uint32_t)tot[k], a, sizeof(a));
      g.setFont(F_L);
      if (g.textWidth(a) > L.tile[i].w - 14) g.setFont(F_M);
      g.setTextDatum(BL_DATUM);
      g.setTextColor(UI_TEXT, f);
      g.drawString(a, bx + 8, by + L.tile[i].h - 4);
    });
  }
  paintRegion(L.hits.x, L.hits.y, L.hits.w, L.hits.h, [&](SkiGfx &g, int bx, int by) { raceTower(g, bx, by, L.hits.w, L.hits.h); });
}

// ======================= COCKPIT SETTINGS: MENU page =======================
struct CkItem { char edge; int8_t slot; const char* lab; int8_t action; };
static const CkItem CK_MENU[] = {
  { 't', 0, "BRT", 0 }, { 't', 1, "THEME", 1 }, { 't', 2, "ORIENT", 2 }, { 't', 3, "PORTAL", 3 }, { 't', 4, "WIFI", 5 },
  { 'b', 0, "HOME", -2 }, { 'b', 1, "LOGS", 4 }, { 'b', 2, "STOR", 11 }, { 'b', 3, "WDGW", 9 }, { 'b', 4, "ABOUT", 6 },
  { 'l', 0, "GPS", 7 }, { 'l', 1, "C6", 8 },
#if SKIRF_TAB5_5GHZ
  { 'l', 2, "C5", 24 },
#endif
  { 'l', 3, "CLSTR", 12 }, { 'l', 4, "PRO", 10 },
  { 'r', 0, "REBOOT", 20 }, { 'r', 1, "RSTRT", 21 }, { 'r', 2, "LNCHR", 22 }, { 'r', 3, "OFF", 23 },
};
static const int CK_MENU_N = sizeof(CK_MENU) / sizeof(CK_MENU[0]);

void ckSettingsDraw() {
  for (int i = 0; i < CK_MENU_N; i++) {
    const CkItem &m = CK_MENU[i];
    uint16_t c = m.edge == 'r' ? (m.action == 23 ? C_BAD : C_WARN) : getAccent();
    ckOsb(ckOsbRect(m.edge, m.slot), m.lab, m.action == -2, c, m.edge);
  }
  int W = tft.width(), H = tft.height();
  Rect P = { 62, 36, W - 124, H - 72 };
  paintRegion(P.x, P.y, P.w, P.h, [&](SkiGfx &g, int bx, int by) {
    g.drawRect(bx, by, P.w, P.h, UI_LINE);
    g.setFont(F_L);
    g.setTextDatum(MC_DATUM);
    g.setTextColor(getAccent());
    g.drawString("MENU", bx + P.w / 2, by + 34);
    g.setFont(F_XS);
    g.setTextColor(UI_MUTE);
    g.drawString("SELECT AN OPTION", bx + P.w / 2, by + 58);
    static const int8_t acts[9] = { 0, 1, 2, 8, 24, 7, 4, 11, 10 };
    static const char* const keys[9] = { "BRT", "THEME", "ORIENT", "C6", "C5", "GPS", "LOG", "STOR", "PRO" };
    int cw = (P.w - 20) / 3;
    int k = 0;
    for (int i = 0; i < 9; i++) {
      if (acts[i] == 24 && !SKIRF_TAB5_5GHZ) continue;
      char v[24];
      settingsValue(acts[i], v, sizeof(v));
      String vs = v;
      vs.toUpperCase();
      int x = bx + 10 + (k % 3) * cw, y = by + 84 + (k / 3) * 20;
      g.setTextDatum(ML_DATUM);
      g.setTextColor(UI_MUTE);
      int kw = g.drawString(keys[i], x, y);
      while (vs.length() > 3 && g.textWidth(vs.c_str()) > cw - kw - 10) vs = vs.substring(0, vs.length() - 3) + "..";
      g.setTextColor(getAccent());
      g.drawString(vs.c_str(), x + kw + 5, y);
      k++;
    }
  });
}

int ckSettingsHit(int tx, int ty) {
  for (int i = 0; i < CK_MENU_N; i++) {
    const CkItem &m = CK_MENU[i];
    if (m.action < 0) continue;   // HOME is handled as the back button
    Rect r = ckOsbRect(m.edge, m.slot);
    if (tx >= r.x - 4 && tx <= r.x + r.w + 4 && ty >= r.y - 4 && ty <= r.y + r.h + 4) return m.action;
  }
  return -1;
}

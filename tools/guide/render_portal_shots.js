// Copyright (C) 2026 SKIrf Labs. GPL-3.0-or-later.
// Renders the web portal pages (with sample data) for the user guide and README.
const { chromium } = require('playwright');
const fs = require('fs');
const path = require('path');
const ROOT = path.join(__dirname, '..', '..');
const OUT = path.join(__dirname, 'shots');
// Portal fonts as WOFF2 (m = Saira Semi Condensed Medium, b = Bold), e.g. converted from android/assets/fonts with fontTools.
const W = (process.env.FONT_DIR || path.join(__dirname, 'fonts')) + '/';
const html = fs.readFileSync(path.join(ROOT, 'tools/web/portal.html'));
const logo = fs.readFileSync(path.join(ROOT, 'tools/web/logo-mark.png'));
const files = [
  ['SKIrf_WD_C_20261122_173412.csv', 412311], ['SKIrf_WD_W_20261121_101530.csv', 96220],
  ['SKIrf_WD_C_20261119_182205.csv', 655104], ['SKIrf_WD_M_20261116_120944.csv', 188032],
  ['SKIrf_WD_C_20261114_090012.csv', 221870]].map(([n, s]) => ({ n, s, w: 0 }));
function status(mesh) {
  return { v: 'Beta 2', ap: true, store: { kind: 'SD', used: 1600000000, total: 31900000000 },
    gps: { fix: true, sats: 15, lat: 30.316012, lng: -97.717533 }, rec: { best: 1342, life: 18877, runs: 23 },
    wifi: { ssid: 'HomeNet-5G', pass: true }, wigle: { name: 'AID0123456789', token: true },
    wdg: { key: true, user: 'skirf' }, mesh, last: null, files };
}
const shots = [
  ['portal_logs', 'logs', { role: 'solo', def: 'both', nodes: [] }, 0],
  ['portal_upload', 'up', { role: 'solo', def: 'both', nodes: [] }, 0],
  ['portal_setup', 'set', { role: 'solo', def: 'both', nodes: [] }, 0],
  ['portal_cluster', 'set', { role: 'core', def: 'both', nodes: [{ m: 'A1B2C3D4E5F6', r: 3 }, { m: '24EC4A0F1B70', r: 1 }, { m: '98A316C2D044', r: 2 }] }, 'meshForm'],
];
(async () => {
  const b = await chromium.launch();
  for (const [name, tab, mesh, anchor] of shots) {
    const p = await b.newPage({ viewport: { width: 390, height: 760 }, deviceScaleFactor: 2 });
    await p.route('**/*', r => {
      const u = new URL(r.request().url()).pathname;
      if (u === '/') return r.fulfill({ body: html, contentType: 'text/html' });
      if (u === '/api/status') return r.fulfill({ body: JSON.stringify(status(mesh)), contentType: 'application/json' });
      if (u === '/logo.png') return r.fulfill({ body: logo, contentType: 'image/png' });
      if (u === '/f/m.woff2') return r.fulfill({ body: fs.readFileSync(W + 'm.woff2'), contentType: 'font/woff2' });
      if (u === '/f/b.woff2') return r.fulfill({ body: fs.readFileSync(W + 'b.woff2'), contentType: 'font/woff2' });
      if (u === '/theme.css') return r.fulfill({ body: '', contentType: 'text/css' });
      return r.fulfill({ status: 404, body: '' });
    });
    await p.goto('http://192.168.4.1/');
    await p.waitForTimeout(600);
    if (tab !== 'logs') await p.click(`#tabs button[data-t=${tab}]`);
    if (name === 'portal_logs') { await p.click('.row >> nth=0').catch(()=>{}); await p.click('.row >> nth=2').catch(()=>{}); }
    await p.evaluate(() => document.fonts.ready);
    await p.waitForTimeout(400);
    if (anchor) await p.evaluate(id => { const e = document.getElementById(id); window.scrollTo(0, e.getBoundingClientRect().top + scrollY - 84); }, anchor);
    await p.waitForTimeout(300);
    await p.screenshot({ path: path.join(OUT, `${name}_raw.png`) });  // then run frame_shots.py
    await p.close();
  }
  await b.close();
})();

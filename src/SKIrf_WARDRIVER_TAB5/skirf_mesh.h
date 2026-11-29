#pragma once
// Copyright (C) 2026 SKIrf Labs. Part of SKIrf Wardriver, free software under the GNU GPL v3 or later (see ../../LICENSE).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// (Shared by the C5 CYD and watch builds; on the ESP32-C5 a Node also forwards its share of 5 GHz.)
//
// Cluster support: this unit can be a CORE (collects what its nodes find and logs it with its own GPS),
// a NODE (scans and forwards what it finds to a Core) or SOLO (the normal single-unit wardriver).
//
// The radio protocol is the ESP-NOW "JCMK" mesh that the Piglet wardriving firmware (drdray1/piglet) speaks, so this unit
// can act as a Core for Piglet nodes (XIAO S3/C5/C6, PigletNode, T-Dongle C5) and as a Node for a Piglet Core.
// It was written from the published protocol description (Piglet docs/PROTOCOL.md) and the frame layouts only; no Piglet
// code is used (Piglet is CC BY-NC 4.0, this project is GPL v3).
//
//   frame  : "ENOW" + type(1) + payload      all frames are 212 bytes except the 11-byte binary admin
//   1 CORE_REQUEST  node -> core, broadcast   2 CORE_REPLY  core -> node
//   3 HEARTBEAT     both ways                 4 TEXT        node -> core   "BSSID,SSID,AUTH,CH,RSSI,W"
//   5 ADMIN         core -> node  (11 bytes: version, node index/count, first/last channel index, role)
//   6 BLE_OBS       node -> core  (Piglet extension: one BLE advertiser)
//  10 CONFIG        core -> node  "channels=1,2,..;dwell=80;role=wifi"  (the other way Piglet Cores hand out the role)
// Everything runs on Wi-Fi channel 6.
//
// This unit does not send the "PIGLET1" marker, so a Piglet peer treats it like a generic JCMK device: nodes send to the
// Core by broadcast (no per-node transmit slots, no link-layer retry) and the Core hands out channels and roles with the
// generic frames. That works with every Piglet build; it just trades a little reliability for compatibility.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_random.h>

enum { UNIT_SOLO = 0, UNIT_CORE = 1, UNIT_NODE = 2 };
enum { NR_BOTH = 0, NR_WIFI = 1, NR_BLE = 2, NR_DEFAULT = 3 };   // NR_DEFAULT only appears in the roster: "use the Core's default"

#define MESH_CH          6
#define MESH_MAX_NODES   12
#define MESH_ROSTER_N    16
#define MESH_TEXT_MAX    200
#define MESH_HB_MS       5000UL
#define MESH_CORE_LOST_MS 30000UL      // a node that hears nothing from its Core this long searches again
#define MESH_NODE_LOST_MS 90000UL      // a Core forgets a node that is silent this long

// Wi-Fi authentication as it travels in the TEXT frames
enum { MA_OPEN = 0, MA_WEP, MA_WPA, MA_WPA2, MA_WPAWPA2, MA_WPA2EAP, MA_WPA3, MA_WPA2WPA3, MA_UNKNOWN };

struct MeshWifiRow { uint8_t bssid[6]; char ssid[33]; uint8_t auth; uint8_t ch; int8_t rssi; };
struct MeshBleRow  { uint8_t bda[6]; uint8_t addrType; uint8_t ch; int8_t rssi; uint16_t mfgr; char name[33]; };

struct MeshNodeInfo {
  bool active;
  bool marker;          // a Piglet node (sends the PIGLET1 marker): gets the binary admin frame
  bool full;            // sends 212-byte frames (Piglet/Biscuit family) as opposed to the short JCMK frames
  uint8_t mac[6];
  uint8_t role;         // NR_BOTH/WIFI/BLE currently assigned
  uint8_t startIdx, endIdx;
  uint32_t lastMs;
  uint32_t wifiRx, bleRx;
};

struct MeshRosterEntry { uint8_t mac[6]; uint8_t role; };   // role: NR_BOTH/WIFI/BLE or NR_DEFAULT

#pragma pack(push, 1)
struct MeshMsgText {
  char magic[4]; uint8_t type; uint32_t counter; uint16_t len; char text[MESH_TEXT_MAX + 1];
};
struct MeshMsgAdmin {
  char magic[4]; uint8_t type; uint8_t ver; uint8_t idx; uint8_t cnt; uint8_t startCh; uint8_t endCh; uint8_t role;
};
struct MeshMsgBle {
  char magic[4]; uint8_t type; uint32_t counter; uint16_t len;
  uint8_t bda[6]; uint8_t addrType; uint8_t channel; int8_t rssi; uint16_t mfgr; uint32_t obsMs;
  char name[33]; char uuids[64]; uint8_t pad[89];
};
#pragma pack(pop)
static_assert(sizeof(MeshMsgText) == 212, "text frame must be 212 bytes");
static_assert(sizeof(MeshMsgAdmin) == 11, "admin frame must be 11 bytes");
static_assert(sizeof(MeshMsgBle) == 212, "BLE frame must be 212 bytes");

// the channel table both ends index into (ADMIN carries indexes into it)
static const uint8_t MESH_CHANNELS[] = {
  1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
  36, 40, 44, 48, 52, 56, 60, 64, 100, 112, 116, 120, 124, 128, 132, 136, 140, 144,
  149, 153, 157, 161, 165, 169, 173, 177 };
#define MESH_NCH ((uint8_t)sizeof(MESH_CHANNELS))

// ---------------------------------------------------------------------------------------------------------------------
// state
static bool      meshOn = false;
static uint8_t   meshUnit = UNIT_SOLO;
static uint8_t   meshDefRole = NR_BOTH;                 // Core: role for a node the roster does not list
static MeshRosterEntry meshRoster[MESH_ROSTER_N];
static uint8_t   meshRosterN = 0;
static volatile bool meshRosterDirty = false;           // roster changed: the sketch should save it

static const uint8_t MESH_BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// receive rings (single producer = Wi-Fi task callback, single consumer = loop)
#define MESH_WQ 128
#define MESH_BQ 24
#define MESH_RQ 16
static MeshWifiRow* meshWq = nullptr; static volatile uint8_t meshWqH = 0, meshWqT = 0;
static MeshBleRow*  meshBq = nullptr; static volatile uint8_t meshBqH = 0, meshBqT = 0;
struct MeshReg { uint8_t mac[6]; bool full; bool marker; bool fromHb; };
static MeshReg meshRq[MESH_RQ]; static volatile uint8_t meshRqH = 0, meshRqT = 0;
static uint32_t meshDropped = 0;                        // frames lost because a ring was full

// Core
static MeshNodeInfo meshNodes[MESH_MAX_NODES];
static uint8_t  meshAssignVer = 0;
static uint32_t meshCoreHbMs = 0, meshCoreHbCtr = 0;
static uint32_t meshCoreWifiRx = 0, meshCoreBleRx = 0;
static volatile bool meshUpgrade = false;

// Node
static volatile bool meshHaveCore = false;
static uint8_t  meshCoreMac[6];
static volatile bool meshReplyPending = false; static uint8_t meshReplyMac[6];
static volatile uint32_t meshCoreSeenMs = 0;
static uint8_t  meshNodeRoleNow = NR_BOTH;
static uint16_t meshChanMask = 0x7FFF;                  // bit n-1 = forward results on 2.4 GHz channel n
static uint32_t meshChan5Mask = 0xFFFFFFFF;             // bit j-14 = forward results on MESH_CHANNELS[j] (5 GHz)
#ifndef MESH_HAS_5G
#if defined(SOC_WIFI_SUPPORT_5G) && SOC_WIFI_SUPPORT_5G
#define MESH_HAS_5G 1                                    // this unit scans 5 GHz too (ESP32-C5)
#else
#define MESH_HAS_5G 0
#endif
#endif
static bool meshHas5G = MESH_HAS_5G;                     // a unit with a 5 GHz helper (Cardputer + C5) sets this at run start
static uint8_t  meshNodeVer = 0;
static uint32_t meshNodeHbMs = 0, meshNodeReqMs = 0, meshNodeReqIv = 300, meshNodeCtr = 0;
static uint32_t meshNodeSentWifi = 0, meshNodeSentBle = 0, meshNodeSendFail = 0, meshNodeDropped = 0;
static volatile bool meshBusy = false;                  // the sketch is scanning: keep off the air
static volatile uint8_t meshLastErr = 0;
// outgoing rings (node)
#define MESH_TXW 160
#define MESH_TXB 32
static MeshWifiRow* meshTxW = nullptr; static uint8_t meshTxWH = 0, meshTxWT = 0;
static MeshBleRow*  meshTxB = nullptr; static uint8_t meshTxBH = 0, meshTxBT = 0;

// ---------------------------------------------------------------------------------------------------------------------
// small helpers
static inline bool meshMagic(const uint8_t* d) { return d[0] == 'E' && d[1] == 'N' && d[2] == 'O' && d[3] == 'W'; }
static const char* meshRoleName(uint8_t r) { return r == NR_WIFI ? "Wi-Fi" : (r == NR_BLE ? "BLE" : (r == NR_DEFAULT ? "Default" : "Both")); }
static const char* meshRoleKey(uint8_t r) { return r == NR_WIFI ? "wifi" : (r == NR_BLE ? "ble" : (r == NR_DEFAULT ? "default" : "both")); }
static uint8_t meshRoleFromKey(const String& s) {
  String k = s; k.toLowerCase(); k.trim();
  if (k.startsWith("wifi")) return NR_WIFI;
  if (k.startsWith("ble")) return NR_BLE;
  if (k.startsWith("both")) return NR_BOTH;
  return NR_DEFAULT;
}
static void meshMacStr(const uint8_t* m, char* out, bool colons = true) {
  if (colons) snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  else snprintf(out, 13, "%02X%02X%02X%02X%02X%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}
static int meshHex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
// "AA:BB:CC:DD:EE:FF" or "AABBCCDDEEFF"
static bool meshParseMac(const char* s, uint8_t* out) {
  int n = 0, hi = -1;
  for (; *s && n < 6; s++) {
    if (*s == ':' || *s == '-' || *s == ' ') continue;
    int v = meshHex(*s);
    if (v < 0) return false;
    if (hi < 0) hi = v; else { out[n++] = (uint8_t)(hi * 16 + v); hi = -1; }
  }
  return n == 6 && hi < 0;
}
static uint8_t meshAuthFromText(const char* t) {
  char u[24]; size_t n = 0;
  for (; *t && n < sizeof(u) - 1; t++) { char c = *t; if (c >= 'a' && c <= 'z') c -= 32; u[n++] = c; }
  u[n] = 0;
  bool wpa3 = strstr(u, "WPA3") || strstr(u, "SAE");
  bool wpa2 = strstr(u, "WPA2");
  if (strstr(u, "EAP") || strstr(u, "ENTERPRISE")) return MA_WPA2EAP;
  if (wpa3 && wpa2) return MA_WPA2WPA3;
  if (wpa3) return MA_WPA3;
  if (wpa2 && strstr(u, "WPA_") ) return MA_WPAWPA2;
  if (strstr(u, "WPAWPA2")) return MA_WPAWPA2;
  if (wpa2) return MA_WPA2;
  if (strstr(u, "WPA")) return MA_WPA;
  if (strstr(u, "WEP")) return MA_WEP;
  if (strstr(u, "OPEN") || strstr(u, "NONE") || (n == 0)) return MA_OPEN;
  return MA_UNKNOWN;
}
static const char* meshAuthToText(uint8_t a) {
  switch (a) {
    case MA_OPEN: return "OPEN"; case MA_WEP: return "WEP"; case MA_WPA: return "WPA"; case MA_WPA2: return "WPA2";
    case MA_WPAWPA2: return "WPAWPA2"; case MA_WPA2EAP: return "WPA2EAP"; case MA_WPA3: return "WPA3";
    case MA_WPA2WPA3: return "WPA2WPA3"; default: return "UNKNOWN";
  }
}
static uint8_t meshAuthFromWifi(wifi_auth_mode_t m) {
  switch (m) {
    case WIFI_AUTH_OPEN: return MA_OPEN; case WIFI_AUTH_WEP: return MA_WEP; case WIFI_AUTH_WPA_PSK: return MA_WPA;
    case WIFI_AUTH_WPA2_PSK: return MA_WPA2; case WIFI_AUTH_WPA_WPA2_PSK: return MA_WPAWPA2;
    case WIFI_AUTH_WPA2_ENTERPRISE: return MA_WPA2EAP; case WIFI_AUTH_WPA3_PSK: return MA_WPA3;
    case WIFI_AUTH_WPA2_WPA3_PSK: return MA_WPA2WPA3; default: return MA_UNKNOWN;
  }
}
static wifi_auth_mode_t meshAuthToWifi(uint8_t a) {
  switch (a) {
    case MA_OPEN: return WIFI_AUTH_OPEN; case MA_WEP: return WIFI_AUTH_WEP; case MA_WPA: return WIFI_AUTH_WPA_PSK;
    case MA_WPA2: return WIFI_AUTH_WPA2_PSK; case MA_WPAWPA2: return WIFI_AUTH_WPA_WPA2_PSK;
    case MA_WPA2EAP: return WIFI_AUTH_WPA2_ENTERPRISE; case MA_WPA3: return WIFI_AUTH_WPA3_PSK;
    case MA_WPA2WPA3: return WIFI_AUTH_WPA2_WPA3_PSK; default: return WIFI_AUTH_WPA2_PSK;
  }
}

// Parse "BSSID,SSID,AUTH,CH,RSSI,W" (read from the right, so a comma inside the SSID cannot shift the fields).
static bool meshParseText(const char* line, MeshWifiRow& r) {
  size_t n = strlen(line);
  if (n < 20) return false;
  const char* c[8]; int nc = 0;
  for (size_t i = 0; i < n && nc < 8; i++) if (line[i] == ',') c[nc++] = line + i;
  if (nc < 4) return false;
  // with the trailing ",W" type field there are five or more commas; without it exactly four
  int a = (nc >= 5 && (line + n - c[nc - 1]) <= 3) ? nc - 4 : nc - 3;   // index of the comma before AUTH
  if (a < 1) a = 1;
  if (a + 2 >= nc) return false;
  const char* c0 = c[0];
  char mac[20]; size_t ml = (size_t)(c0 - line); if (ml >= sizeof(mac)) return false;
  memcpy(mac, line, ml); mac[ml] = 0;
  if (!meshParseMac(mac, r.bssid)) return false;
  memset(r.ssid, 0, sizeof(r.ssid));
  // SSID = everything between the first comma and the comma before AUTH
  const char* sEnd = c[a];                           // comma that ends the SSID
  const char* sBeg = c0 + 1;
  size_t ssl = (size_t)(sEnd - sBeg); if (ssl > 32) ssl = 32;
  memcpy(r.ssid, sBeg, ssl);
  char auth[24]; const char* aBeg = c[a] + 1; size_t al = (size_t)(c[a + 1] - aBeg); if (al >= sizeof(auth)) al = sizeof(auth) - 1;
  memcpy(auth, aBeg, al); auth[al] = 0;
  r.auth = meshAuthFromText(auth);
  r.ch = (uint8_t)atoi(c[a + 1] + 1);
  r.rssi = (int8_t)atoi(c[a + 2] + 1);
  return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// roster (per-node role overrides + the nodes this unit has met)
static int meshRosterFind(const uint8_t* mac) {
  for (uint8_t i = 0; i < meshRosterN; i++) if (!memcmp(meshRoster[i].mac, mac, 6)) return i;
  return -1;
}
static void meshRosterSet(const uint8_t* mac, uint8_t role) {
  int i = meshRosterFind(mac);
  if (i < 0) {
    if (meshRosterN >= MESH_ROSTER_N) { memmove(&meshRoster[0], &meshRoster[1], sizeof(MeshRosterEntry) * (MESH_ROSTER_N - 1)); meshRosterN = MESH_ROSTER_N - 1; }
    i = meshRosterN++;
    memcpy(meshRoster[i].mac, mac, 6);
  } else if (meshRoster[i].role == role) return;
  meshRoster[i].role = role;
  meshRosterDirty = true;
}
static void meshRosterRemove(const uint8_t* mac) {
  int i = meshRosterFind(mac);
  if (i < 0) return;
  for (int k = i; k + 1 < meshRosterN; k++) meshRoster[k] = meshRoster[k + 1];
  meshRosterN--;
  meshRosterDirty = true;
}
static uint8_t meshRoleFor(const uint8_t* mac) {
  int i = meshRosterFind(mac);
  if (i >= 0 && meshRoster[i].role != NR_DEFAULT) return meshRoster[i].role;
  return meshDefRole;
}

// ---------------------------------------------------------------------------------------------------------------------
// radio
static void meshSetChannel() { esp_wifi_set_ps(WIFI_PS_NONE); esp_wifi_set_channel(MESH_CH, WIFI_SECOND_CHAN_NONE); }
static bool meshAddPeer(const uint8_t* mac) {
  if (esp_now_is_peer_exist(mac)) return true;
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, mac, 6);
  p.channel = 0; p.encrypt = false;
  return esp_now_add_peer(&p) == ESP_OK;
}
static void meshFrameInit(MeshMsgText& m, uint8_t type, uint32_t counter) {
  memset(&m, 0, sizeof(m));
  memcpy(m.magic, "ENOW", 4);
  m.type = type; m.counter = counter;
}
static esp_err_t meshSend(const uint8_t* to, const void* data, size_t len) { return esp_now_send(to, (const uint8_t*)data, len); }

static void meshOnSent(const esp_now_send_info_t*, esp_now_send_status_t st) {
  if (st != ESP_NOW_SEND_SUCCESS) meshNodeSendFail++;
}

// ---- Core: assignments ----------------------------------------------------------------------------------------------
static void meshCoreSendReply(const uint8_t* mac) {
  MeshMsgText m; meshFrameInit(m, 2, 0);
  meshSend(mac, &m, sizeof(m));
}
static void meshCoreSendAssign(MeshNodeInfo& n, uint8_t idx, uint8_t cnt) {
  if (n.full && !n.marker) {
    // generic 212-byte node (PigletNode, Biscuit): role frame (type 5 text) then the config string (type 10)
    MeshMsgText r; meshFrameInit(r, 5, 0); r.len = 1; r.text[0] = 1;
    meshSend(n.mac, &r, sizeof(r));
    delay(4);
    MeshMsgText c; meshFrameInit(c, 10, 0);
    String s = "channels=";
    uint8_t e = n.endIdx < MESH_NCH ? n.endIdx : MESH_NCH - 1;
    for (uint8_t j = n.startIdx; j <= e; j++) { if (j > n.startIdx) s += ","; s += String(MESH_CHANNELS[j]); }
    s += ";dwell=80;role="; s += meshRoleKey(n.role);
    c.len = (uint16_t)min((size_t)s.length(), (size_t)MESH_TEXT_MAX);
    memcpy(c.text, s.c_str(), c.len);
    meshSend(n.mac, &c, sizeof(c));
  } else {
    MeshMsgAdmin a;
    memcpy(a.magic, "ENOW", 4); a.type = 5; a.ver = meshAssignVer; a.idx = idx; a.cnt = cnt;
    a.startCh = n.startIdx; a.endCh = n.endIdx; a.role = n.role;
    meshSend(n.mac, &a, sizeof(a));
  }
}
static void meshCoreAssignAll() {
  uint8_t cnt = 0; for (uint8_t i = 0; i < MESH_MAX_NODES; i++) if (meshNodes[i].active) cnt++;
  if (!cnt) return;
  meshAssignVer++;
  uint8_t per = MESH_NCH / cnt, start = 0, k = 0;
  for (uint8_t i = 0; i < MESH_MAX_NODES; i++) {
    if (!meshNodes[i].active) continue;
    meshNodes[i].startIdx = start;
    meshNodes[i].endIdx = (k < cnt - 1) ? (uint8_t)(start + per - 1) : (uint8_t)(MESH_NCH - 1);
    meshNodes[i].role = meshRoleFor(meshNodes[i].mac);
    start += per; k++;
  }
  k = 0;
  for (uint8_t i = 0; i < MESH_MAX_NODES; i++) {
    if (!meshNodes[i].active) continue;
    meshCoreSendAssign(meshNodes[i], k++, cnt);
    delay(8);
  }
}
static void meshCoreAddNode(const MeshReg& r) {
  for (uint8_t i = 0; i < MESH_MAX_NODES; i++) {
    if (meshNodes[i].active && !memcmp(meshNodes[i].mac, r.mac, 6)) {
      meshNodes[i].lastMs = millis();
      if (r.marker && !meshNodes[i].marker) { meshNodes[i].marker = true; meshUpgrade = true; }
      return;
    }
  }
  for (uint8_t i = 0; i < MESH_MAX_NODES; i++) {
    if (meshNodes[i].active) continue;
    memset(&meshNodes[i], 0, sizeof(MeshNodeInfo));
    meshNodes[i].active = true;
    memcpy(meshNodes[i].mac, r.mac, 6);
    meshNodes[i].full = r.full; meshNodes[i].marker = r.marker;
    meshNodes[i].lastMs = millis();
    meshAddPeer(r.mac);
    if (meshRosterFind(r.mac) < 0) meshRosterSet(r.mac, NR_DEFAULT);   // remember it so the web page can list it
    meshCoreSendReply(r.mac);
    meshCoreAssignAll();
    return;
  }
}

// ---- receive callback ------------------------------------------------------------------------------------------------
static bool meshHasMarker(const uint8_t* d, int len) {
  if (len < (int)sizeof(MeshMsgText)) return false;
  uint16_t tl; memcpy(&tl, d + 9, 2);
  return tl >= 7 && memcmp(d + 11, "PIGLET1", 7) == 0;
}
static void meshQueueReg(const uint8_t* mac, bool full, bool marker, bool fromHb) {
  uint8_t nx = (meshRqT + 1) % MESH_RQ;
  if (nx == meshRqH) return;
  memcpy(meshRq[meshRqT].mac, mac, 6);
  meshRq[meshRqT].full = full; meshRq[meshRqT].marker = marker; meshRq[meshRqT].fromHb = fromHb;
  meshRqT = nx;
}
static MeshNodeInfo* meshFindNode(const uint8_t* mac) {
  for (uint8_t i = 0; i < MESH_MAX_NODES; i++) if (meshNodes[i].active && !memcmp(meshNodes[i].mac, mac, 6)) return &meshNodes[i];
  return nullptr;
}
static void meshSetMasks(uint16_t mask, uint32_t mask5) {
  if (meshHas5G) {
    if (!mask && !mask5) { mask = 0x3FFF; mask5 = 0xFFFFFFFF; }   // nothing usable in the range: everything
    meshChanMask = mask; meshChan5Mask = mask5;
  } else {
    meshChanMask = mask ? mask : 0x3FFF;    // nothing on 2.4 GHz in the range (this unit has no 5 GHz): scan all of 2.4
    meshChan5Mask = 0xFFFFFFFF;             // (any 5 GHz row that does turn up is passed on)
  }
}
static void meshApplyChannels(uint8_t s, uint8_t e) {
  uint16_t mask = 0; uint32_t mask5 = 0;
  for (uint8_t j = s; j <= e && j < MESH_NCH; j++) {
    uint8_t c = MESH_CHANNELS[j];
    if (c >= 1 && c <= 14) mask |= (uint16_t)1 << (c - 1);
    else if (j >= 14) mask5 |= 1UL << (j - 14);
  }
  meshSetMasks(mask, mask5);
}
static void meshOnRecv(const esp_now_recv_info_t* info, const uint8_t* d, int len) {
  if (len < 5 || !meshMagic(d)) return;
  uint8_t type = d[4];
  const uint8_t* src = info->src_addr;
  if (meshUnit == UNIT_CORE) {
    bool full = len >= (int)sizeof(MeshMsgText);
    if (type == 1) {
      meshQueueReg(src, full, meshHasMarker(d, len), false);
    } else if (type == 3) {
      MeshNodeInfo* n = meshFindNode(src);
      if (n) { n->lastMs = millis(); if (!n->marker && meshHasMarker(d, len)) { n->marker = true; meshUpgrade = true; } }
      else meshQueueReg(src, full, meshHasMarker(d, len), true);
    } else if (type == 4 && len >= 11) {
      MeshMsgText m; memcpy(&m, d, min(len, (int)sizeof(m)));
      if (m.len > MESH_TEXT_MAX) m.len = MESH_TEXT_MAX;
      m.text[m.len] = 0;
      MeshNodeInfo* n = meshFindNode(src);
      if (n) { n->lastMs = millis(); n->wifiRx++; } else meshQueueReg(src, full, false, false);
      uint8_t nx = (meshWqT + 1) % MESH_WQ;
      MeshWifiRow row;
      if (meshWq && meshParseText(m.text, row)) {
        if (nx != meshWqH) { meshWq[meshWqT] = row; meshWqT = nx; meshCoreWifiRx++; } else meshDropped++;
      }
    } else if (type == 6 && len >= (int)sizeof(MeshMsgBle)) {
      MeshMsgBle b; memcpy(&b, d, sizeof(b));
      MeshNodeInfo* n = meshFindNode(src);
      if (n) { n->lastMs = millis(); n->bleRx++; } else meshQueueReg(src, false, false, false);
      uint8_t nx = (meshBqT + 1) % MESH_BQ;
      if (meshBq && nx != meshBqH) {
        MeshBleRow& r = meshBq[meshBqT];
        memcpy(r.bda, b.bda, 6); r.addrType = b.addrType; r.ch = b.channel; r.rssi = b.rssi; r.mfgr = b.mfgr;
        memcpy(r.name, b.name, 32); r.name[32] = 0;
        meshBqT = nx; meshCoreBleRx++;
      } else meshDropped++;
    }
    return;
  }
  if (meshUnit != UNIT_NODE) return;
  // ---- node ----
  if (type == 2 && !meshHaveCore && !meshReplyPending) {
    memcpy(meshReplyMac, src, 6); meshReplyPending = true;
    return;
  }
  if (!meshHaveCore || memcmp(src, meshCoreMac, 6) != 0) return;
  meshCoreSeenMs = millis();
  if (type == 5 && len >= 10 && len <= (int)sizeof(MeshMsgAdmin)) {
    MeshMsgAdmin a; memset(&a, 0, sizeof(a)); memcpy(&a, d, len);
    if (a.ver != meshNodeVer) { meshNodeVer = a.ver; meshApplyChannels(a.startCh, a.endCh); }
    if (len >= (int)sizeof(MeshMsgAdmin) && a.role <= NR_BLE) meshNodeRoleNow = a.role;
  } else if (type == 10 && len >= (int)sizeof(MeshMsgText)) {
    MeshMsgText m; memcpy(&m, d, sizeof(m));
    if (m.len > MESH_TEXT_MAX) m.len = MESH_TEXT_MAX;
    m.text[m.len] = 0;
    const char* r = strstr(m.text, "role=");
    if (r) { String v = String(r + 5); int e = v.indexOf(';'); if (e >= 0) v = v.substring(0, e); uint8_t rr = meshRoleFromKey(v); if (rr <= NR_BLE) meshNodeRoleNow = rr; }
    if (!strncmp(m.text, "channels=", 9)) {
      uint16_t mask = 0; uint32_t mask5 = 0; const char* p = m.text + 9;
      while (*p && *p != ';') {
        int c = atoi(p);
        if (c >= 1 && c <= 14) mask |= (uint16_t)1 << (c - 1);
        else for (uint8_t j = 14; j < MESH_NCH; j++) if (MESH_CHANNELS[j] == c) mask5 |= 1UL << (j - 14);
        while (*p && *p != ',' && *p != ';') p++; if (*p == ',') p++;
      }
      meshSetMasks(mask, mask5);
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// public API
static bool meshBegin(uint8_t unit) {
  if (meshOn) return true;
  if (unit != UNIT_CORE && unit != UNIT_NODE) return false;
  meshUnit = unit;
  if (unit == UNIT_CORE) {   // written by the Wi-Fi task: must live in internal RAM
    if (!meshWq) meshWq = (MeshWifiRow*)heap_caps_malloc(sizeof(MeshWifiRow) * MESH_WQ, MALLOC_CAP_INTERNAL);
    if (!meshBq) meshBq = (MeshBleRow*)heap_caps_malloc(sizeof(MeshBleRow) * MESH_BQ, MALLOC_CAP_INTERNAL);
  } else {                   // only the main loop touches these: PSRAM keeps the scarce internal RAM free
    if (!meshTxW) meshTxW = (MeshWifiRow*)heap_caps_malloc(sizeof(MeshWifiRow) * MESH_TXW, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!meshTxB) meshTxB = (MeshBleRow*)heap_caps_malloc(sizeof(MeshBleRow) * MESH_TXB, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!meshTxW) meshTxW = (MeshWifiRow*)heap_caps_malloc(sizeof(MeshWifiRow) * MESH_TXW, MALLOC_CAP_INTERNAL);
    if (!meshTxB) meshTxB = (MeshBleRow*)heap_caps_malloc(sizeof(MeshBleRow) * MESH_TXB, MALLOC_CAP_INTERNAL);
  }
  if ((unit == UNIT_CORE && (!meshWq || !meshBq)) || (unit == UNIT_NODE && (!meshTxW || !meshTxB))) { Serial.println("Cluster: out of memory"); return false; }
  meshWqH = meshWqT = meshBqH = meshBqT = meshRqH = meshRqT = 0;
  meshTxWH = meshTxWT = meshTxBH = meshTxBT = 0;
  memset(meshNodes, 0, sizeof(meshNodes));
  meshAssignVer = 0; meshCoreHbMs = millis(); meshCoreHbCtr = 0; meshCoreWifiRx = meshCoreBleRx = 0; meshDropped = 0; meshUpgrade = false;
  meshHaveCore = false; meshReplyPending = false; meshCoreSeenMs = 0; meshNodeRoleNow = NR_BOTH; meshChanMask = 0x3FFF; meshChan5Mask = 0xFFFFFFFF; meshNodeVer = 0;
  meshNodeHbMs = 0; meshNodeReqMs = 0; meshNodeReqIv = 300; meshNodeCtr = 0;
  meshNodeSentWifi = meshNodeSentBle = meshNodeSendFail = meshNodeDropped = 0; meshBusy = false;
  esp_err_t e = esp_now_init();
  if (e != ESP_OK) { Serial.printf("Cluster: esp_now_init failed %d\n", (int)e); return false; }
  esp_now_register_recv_cb(meshOnRecv);
  esp_now_register_send_cb(meshOnSent);
  meshSetChannel();
  meshAddPeer(MESH_BCAST);
  meshOn = true;
  Serial.printf("Cluster: %s on channel %d\n", unit == UNIT_CORE ? "Core" : "Node", MESH_CH);
  return true;
}

static void meshEnd() {
  if (!meshOn) return;
  meshOn = false;
  esp_now_unregister_recv_cb();
  esp_now_unregister_send_cb();
  esp_now_deinit();
  meshHaveCore = false;
  if (meshWq) { heap_caps_free(meshWq); meshWq = nullptr; }
  if (meshBq) { heap_caps_free(meshBq); meshBq = nullptr; }
  if (meshTxW) { heap_caps_free(meshTxW); meshTxW = nullptr; }
  if (meshTxB) { heap_caps_free(meshTxB); meshTxB = nullptr; }
  meshUnit = UNIT_SOLO;
}

// Core: rows the nodes sent (the sketch logs them with this unit's own GPS)
static bool meshPopWifi(MeshWifiRow& r) {
  if (!meshWq || meshWqH == meshWqT) return false;
  r = meshWq[meshWqH]; meshWqH = (meshWqH + 1) % MESH_WQ; return true;
}
static bool meshPopBle(MeshBleRow& r) {
  if (!meshBq || meshBqH == meshBqT) return false;
  r = meshBq[meshBqH]; meshBqH = (meshBqH + 1) % MESH_BQ; return true;
}
static uint8_t meshNodeCount() { uint8_t c = 0; for (uint8_t i = 0; i < MESH_MAX_NODES; i++) if (meshNodes[i].active) c++; return c; }

// Node: what the sketch feeds in
static bool meshNodeLinked() { return meshOn && meshUnit == UNIT_NODE && meshHaveCore; }
static uint8_t meshNodeRole() { return meshNodeRoleNow; }
static bool meshForwardChan(int ch) {
  if (ch >= 1 && ch <= 14) return meshChanMask & (1u << (ch - 1));
  for (uint8_t j = 14; j < MESH_NCH; j++) if (MESH_CHANNELS[j] == ch) return meshChan5Mask & (1UL << (j - 14));
  return true;   // a 5 GHz channel the table does not list: keep it
}
static void meshSetBusy(bool b) { meshBusy = b; }
static void meshReturnHome() { if (meshOn) esp_wifi_set_channel(MESH_CH, WIFI_SECOND_CHAN_NONE); }
static void meshNodePushWifi(const uint8_t* bssid, const char* ssid, wifi_auth_mode_t auth, int ch, int rssi) {
  if (!meshTxW) return;
  uint8_t nx = (meshTxWT + 1) % MESH_TXW;
  if (nx == meshTxWH) { meshNodeDropped++; return; }
  MeshWifiRow& r = meshTxW[meshTxWT];
  memcpy(r.bssid, bssid, 6);
  memset(r.ssid, 0, sizeof(r.ssid)); strncpy(r.ssid, ssid ? ssid : "", 32);
  r.auth = meshAuthFromWifi(auth); r.ch = (uint8_t)ch; r.rssi = (int8_t)rssi;
  meshTxWT = nx;
}
static void meshNodePushBle(const uint8_t* bda, const char* name, uint8_t addrType, int rssi, int mfgr) {
  if (!meshTxB) return;
  uint8_t nx = (meshTxBT + 1) % MESH_TXB;
  if (nx == meshTxBH) { meshNodeDropped++; return; }
  MeshBleRow& r = meshTxB[meshTxBT];
  memcpy(r.bda, bda, 6); r.addrType = addrType; r.ch = 37; r.rssi = (int8_t)rssi; r.mfgr = mfgr < 0 ? 0 : (uint16_t)mfgr;
  memset(r.name, 0, sizeof(r.name)); strncpy(r.name, name ? name : "", 32);
  meshTxBT = nx;
}
static uint16_t meshNodePending() { return (uint16_t)(((meshTxWT + MESH_TXW - meshTxWH) % MESH_TXW) + ((meshTxBT + MESH_TXB - meshTxBH) % MESH_TXB)); }

// call from loop() every pass
static void meshTick() {
  if (!meshOn) return;
  uint32_t now = millis();
  if (meshUnit == UNIT_CORE) {
    while (meshRqH != meshRqT) {
      MeshReg r = meshRq[meshRqH]; meshRqH = (meshRqH + 1) % MESH_RQ;
      meshCoreAddNode(r);
    }
    if (meshUpgrade) { meshUpgrade = false; meshCoreAssignAll(); }
    if (now - meshCoreHbMs >= MESH_HB_MS) {
      meshCoreHbMs = now;
      MeshMsgText hb; meshFrameInit(hb, 3, ++meshCoreHbCtr);
      meshSend(MESH_BCAST, &hb, sizeof(hb));
      for (uint8_t i = 0; i < MESH_MAX_NODES; i++) if (meshNodes[i].active) {
        uint8_t k = 0; for (uint8_t j = 0; j < i; j++) if (meshNodes[j].active) k++;
        meshCoreSendAssign(meshNodes[i], k, meshNodeCount());
        delay(8);
      }
    }
    bool gone = false;
    for (uint8_t i = 0; i < MESH_MAX_NODES; i++)
      if (meshNodes[i].active && now - meshNodes[i].lastMs > MESH_NODE_LOST_MS) {
        esp_now_del_peer(meshNodes[i].mac); memset(&meshNodes[i], 0, sizeof(MeshNodeInfo)); gone = true;
      }
    if (gone) meshCoreAssignAll();
    return;
  }
  // ---- node ----
  if (meshReplyPending) {
    meshReplyPending = false;
    memcpy(meshCoreMac, meshReplyMac, 6);
    meshAddPeer(meshCoreMac);
    meshHaveCore = true; meshCoreSeenMs = now; meshNodeVer = 0; meshNodeHbMs = 0;
    meshNodeReqIv = 300;
    Serial.printf("Cluster: linked to Core %02X:%02X:%02X:%02X:%02X:%02X\n", meshCoreMac[0], meshCoreMac[1], meshCoreMac[2], meshCoreMac[3], meshCoreMac[4], meshCoreMac[5]);
  }
  if (meshHaveCore && now - meshCoreSeenMs > MESH_CORE_LOST_MS) {
    Serial.println("Cluster: Core went quiet, searching again");
    esp_now_del_peer(meshCoreMac);
    meshHaveCore = false; meshNodeVer = 0; meshNodeRoleNow = NR_BOTH; meshChanMask = 0x3FFF;
    meshTxWH = meshTxWT = meshTxBH = meshTxBT = 0;
  }
  if (meshBusy) return;                       // a scan is using the radio
  static uint8_t lastCh = 0; uint8_t pri; wifi_second_chan_t sec;
  if (esp_wifi_get_channel(&pri, &sec) == ESP_OK && pri != MESH_CH) { meshSetChannel(); lastCh = pri; }
  (void)lastCh;
  if (!meshHaveCore) {
    if (now - meshNodeReqMs >= meshNodeReqIv) {
      meshNodeReqMs = now;
      MeshMsgText rq; meshFrameInit(rq, 1, 0);
      meshSend(MESH_BCAST, &rq, sizeof(rq));
      meshNodeReqIv = min<uint32_t>(meshNodeReqIv * 2, 5000);
    }
    return;
  }
  if (now - meshNodeHbMs >= MESH_HB_MS) {
    meshNodeHbMs = now;
    MeshMsgText hb; meshFrameInit(hb, 3, ++meshNodeCtr);
    meshSend(MESH_BCAST, &hb, sizeof(hb));
  }
  // drain the outgoing rings, a few frames per pass so the broadcast queue never overflows
  for (int k = 0; k < 4 && meshTxWH != meshTxWT; k++) {
    MeshWifiRow& r = meshTxW[meshTxWH];
    char mac[18]; meshMacStr(r.bssid, mac);
    char ssid[33]; strncpy(ssid, r.ssid, 32); ssid[32] = 0;
    for (char* p = ssid; *p; p++) if (*p == ',' || (uint8_t)*p < 0x20) *p = ' ';
    MeshMsgText m; meshFrameInit(m, 4, ++meshNodeCtr);
    char line[MESH_TEXT_MAX + 1];
    snprintf(line, sizeof(line), "%s,%s,%s,%u,%d,W", mac, ssid, meshAuthToText(r.auth), r.ch, (int)r.rssi);
    m.len = (uint16_t)strlen(line); memcpy(m.text, line, m.len);
    if (meshSend(MESH_BCAST, &m, sizeof(m)) != ESP_OK) { meshLastErr = 1; break; }
    meshTxWH = (meshTxWH + 1) % MESH_TXW; meshNodeSentWifi++;
  }
  for (int k = 0; k < 2 && meshTxBH != meshTxBT; k++) {
    MeshBleRow& r = meshTxB[meshTxBH];
    MeshMsgBle b; memset(&b, 0, sizeof(b));
    memcpy(b.magic, "ENOW", 4); b.type = 6; b.counter = ++meshNodeCtr; b.len = (uint16_t)(sizeof(b) - sizeof(b.pad));
    memcpy(b.bda, r.bda, 6); b.addrType = r.addrType; b.channel = r.ch; b.rssi = r.rssi; b.mfgr = r.mfgr; b.obsMs = now;
    memcpy(b.name, r.name, 32);
    if (meshSend(MESH_BCAST, &b, sizeof(b)) != ESP_OK) { meshLastErr = 1; break; }
    meshTxBH = (meshTxBH + 1) % MESH_TXB; meshNodeSentBle++;
  }
}

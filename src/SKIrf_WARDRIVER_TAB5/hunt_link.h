/*
 * HUNTR/SEEKR  -  Tab5 <-> ESP32-C6 radio link (shared by the C6 firmware and the Tab5 app)
 * Copyright (C) 2026 SKIrf Labs   (SPDX-License-Identifier: GPL-3.0-or-later)
 *
 * Rides on ESP-Hosted "custom data" messages (ESP_HOSTED 2.12.x): <msg id u32> + payload, up to 8166 bytes.
 * All multi-byte fields are little-endian, structs are packed.  Bump HL_VER on ANY layout change: both sides check it.
 *
 *   Tab5 -> C6   HL_MSG_CFG   hl_cfg_t     what to listen to, channels, dwell times, filters.  Sent whenever anything changes.
 *   Tab5 -> C6   HL_MSG_CMD   hl_cmd_t     small commands (ping / counters / lock a channel)
 *   C6 -> Tab5   HL_MSG_DATA  hl_batch_t   a batch of records, sent every <= 20 ms while there is anything to say
 *   C6 -> Tab5   HL_MSG_STAT  hl_stat_t    once a second (and on request): alive signal, counters, heap, errors
 *   Tab5 -> C6   HL_MSG_RING  hl_ring_t    (fw 3 and later) connect to ONE tracker and ask it to play its sound. This is the only thing in the whole
 *                                          link that transmits to a device; the C6 pauses its Bluetooth scan while it runs.
 *   C6 -> Tab5   HL_MSG_RING_RES hl_ring_res_t   how it went, once, when the attempt is over
 */
#pragma once
#include <stdint.h>

#define HL_VER 1
#define HL_FW_VER 0x0003  // C6 firmware revision (reported in hl_stat_t.fw). 3 = adds RING (tracker sound)

#define HL_MSG_CFG 0x48550001u
#define HL_MSG_CMD 0x48550002u
#define HL_MSG_DATA 0x48550101u
#define HL_MSG_STAT 0x48550102u
#define HL_MSG_RING 0x48550003u
#define HL_MSG_RING_RES 0x48550103u

// hl_cfg_t.enable
#define HL_EN_WIFI 0x01
#define HL_EN_BLE 0x02
#define HL_EN_ZB 0x04
// hl_cfg_t.wifi_filter
#define HL_WF_MGMT 0x01
#define HL_WF_DATA 0x02
// hl_cfg_t.flags
#define HL_CF_LOCK_WIFI 0x01  // stay on wifi_ch[0]
#define HL_CF_LOCK_ZB 0x02    // stay on zb_ch[0]
#define HL_CF_BLE_DUPS 0x04   // report every advertisement (default: the C6 reports each advertiser at most every ble_gap_ms)

typedef struct __attribute__((packed)) {
  uint8_t ver;          // HL_VER
  uint8_t enable;       // HL_EN_*
  uint8_t flags;        // HL_CF_*
  uint8_t wifi_filter;  // HL_WF_*
  uint8_t wifi_n;       // channels in wifi_ch (1..14)
  uint8_t wifi_ch[14];
  uint16_t wifi_dwell_ms;  // time on each Wi-Fi channel (0 -> 330)
  uint16_t wifi_cap;       // bytes of each management frame to send (0 -> 384, max 512)
  uint16_t wifi_cap_data;  // bytes of each data frame to send (0 -> 96)
  uint8_t zb_n;            // 802.15.4 channels in zb_ch (1..16)
  uint8_t zb_ch[16];
  uint16_t zb_dwell_ms;  // 0 -> 330
  uint16_t slice_ms;     // Wi-Fi <-> 802.15.4 slice when both are on (0 -> 210)
  uint8_t ble_active;    // 1 = active scan (asks for scan responses)
  uint16_t ble_itvl;     // 0.625 ms units (0 -> 160 = 100 ms)
  uint16_t ble_win;      // 0.625 ms units (0 -> 80 = 50 ms)
  uint16_t ble_gap_ms;   // per-advertiser quiet time (0 -> 400); ignored with HL_CF_BLE_DUPS
} hl_cfg_t;

#define HL_CMD_PING 1       // answer with a hl_stat_t right now
#define HL_CMD_RESET_CNT 2  // zero the counters
#define HL_CMD_WIFI_CH 3    // arg = channel: park Wi-Fi here now (until the next CFG)
#define HL_CMD_ZB_CH 4      // arg = channel
#define HL_CMD_WIFI_RELEASE 5  // arg = 1: let go of the Wi-Fi driver completely (the Tab5 wants to use the normal Wi-Fi API); arg = 0: take it back
typedef struct __attribute__((packed)) {
  uint8_t ver;
  uint8_t cmd;  // HL_CMD_*
  uint16_t arg;
} hl_cmd_t;

#define HL_REC_WIFI 1  // payload = the 802.11 frame (first cap bytes), len = real length (sig_len)
#define HL_REC_BLE 2   // payload = addr[6] (printed order) + addr_type + evt_type + advertising data; len = data length
#define HL_REC_ZB 3    // payload = length byte + 802.15.4 frame (first 63 bytes)
typedef struct __attribute__((packed)) {
  uint8_t type;  // HL_REC_*
  int8_t rssi;
  uint8_t ch;     // Wi-Fi / 802.15.4 channel (0 for BLE)
  uint8_t flags;  // wifi: bit0 = frame was cut (cap < len); ble: bit0 = scan response
  uint16_t len;   // real length of the thing that was heard
  uint16_t cap;   // bytes of payload that follow this header
} hl_rec_t;

typedef struct __attribute__((packed)) {
  uint8_t ver;
  uint8_t count;    // records in this batch
  uint16_t seq;     // batch counter (gaps = lost batches)
  uint32_t t_ms;    // C6 uptime when the batch was sent
  uint16_t dropped; // records the C6 had to throw away (its queue was full) since the previous batch
  uint16_t used;    // bytes of records that follow this header
} hl_batch_t;       // followed by `count` x (hl_rec_t + payload)

typedef struct __attribute__((packed)) {
  uint8_t ver;
  uint8_t running;  // HL_EN_* actually running now
  uint16_t fw;      // HL_FW_VER
  uint32_t t_ms;
  uint32_t wifi_n, wifi_drop;
  uint32_t ble_n, ble_drop;
  uint32_t zb_n, zb_drop;
  uint32_t heap_free, heap_min;
  uint8_t wifi_ch, zb_ch;
  int16_t wifi_err, ble_err, zb_err;  // last esp_err_t / nimble rc (0 = fine)
  uint16_t batches_sent, batches_failed;
} hl_stat_t;

// ---- RING (HL_FW_VER >= 3) ----
// The three sound services trackers expose, tried in this order (UUIDs and command bytes as documented by the AirGuard project, Apache-2.0):
//   AirTag's own  service 7DFC9000-7D1C-4951-86AA-8D9728F8D66C, characteristic 7DFC9001-...: write 0xAF
//   DULT          service 15190001-12F4-C226-88ED-2AC5579F2A85, control point 8E0C0001-1D68-FB92-BF61-48377421680E: indications on, write 00 03
//   Find My       service 0xFD44, control point 4F860003-943B-49EF-BED4-2F730304427A: indications on, write 01 00 03
// Trackers only obey a stranger while they are away from their owner's phone, so "refused" or "no sound" often means the owner is near.
typedef struct __attribute__((packed)) {
  uint8_t ver;        // HL_VER
  uint8_t addr_type;  // 0 = public, 1 = random (as the advert said); the C6 also tries the other one
  uint8_t addr[6];    // printed order (most significant byte first), as in HL_REC_BLE
} hl_ring_t;

#define HL_RING_RANG 1       // the tracker took the sound command
#define HL_RING_NO_ANSWER 2  // no connection: gone, out of range, or it changed address
#define HL_RING_NO_SOUND 3   // connected, but none of the three sound services
#define HL_RING_REFUSED 4    // a sound service was there and said no (usually: near its owner)
#define HL_RING_BUSY 5       // another ring was still running
#define HL_RING_NO_BLE 6     // the C6 Bluetooth host is not running (Bluetooth listening is off)
#define HL_RING_HOW_AIRTAG 1
#define HL_RING_HOW_DULT 2
#define HL_RING_HOW_FINDMY 3
typedef struct __attribute__((packed)) {
  uint8_t ver;
  uint8_t result;  // HL_RING_*
  uint8_t how;     // HL_RING_HOW_* (0 = none)
  uint8_t stage;   // how far it got: 1 connect, 2 find services, 3 find the control point, 4 indications, 5 write, 6 wait
  int16_t rc;      // last NimBLE status (0 = fine)
  uint16_t ms;     // how long it took (capped at 65 s)
} hl_ring_res_t;

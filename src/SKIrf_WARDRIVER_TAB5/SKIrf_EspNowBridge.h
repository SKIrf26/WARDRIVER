#pragma once
// Copyright (C) 2026 SKIrf Labs. Part of SKIrf Wardriver, free software under the GNU GPL v3 or later (see ../../LICENSE).
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * ESP-NOW for the Tab5, carried by the ESP32-C5 on the link.
 *
 * Espressif's ESP32-P4 libraries declare the ESP-NOW API (esp_now.h) but do not include it:
 * the Tab5's C6 runs ESP-Hosted, which only exposes Wi-Fi and Bluetooth. Cluster mode
 * (skirf_mesh.h) needs ESP-NOW, so this file supplies the esp_now_* functions it calls and
 * forwards each one to the C5 over the UART link. skirf_mesh.h is used unchanged from the
 * CYD build.
 *
 * What other cluster units see is the C5's MAC address (shown on the Cluster screen and
 * in the Tab5 side panel).
 */
#include <esp_now.h>
#include "SKIrf_C5Link.h"

extern SkiC5Link c5;

static esp_now_recv_cb_t skiNowRecvCb = nullptr;
static esp_now_send_cb_t skiNowSendCb = nullptr;
static uint8_t skiNowPeers[ESP_NOW_MAX_TOTAL_PEER_NUM][6];
static int skiNowPeerN = 0;
static bool skiNowUp = false;

static void skiNowOnRecv(const uint8_t* mac, int rssi, const uint8_t* data, int len) {
  (void)rssi;
  if (!skiNowRecvCb) return;
  static uint8_t self[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  esp_now_recv_info_t info;
  memset(&info, 0, sizeof(info));
  info.src_addr = (uint8_t*)mac;
  info.des_addr = self;
  info.rx_ctrl = nullptr;            // skirf_mesh.h does not read it
  skiNowRecvCb(&info, data, len);
}
static void skiNowOnSent(bool ok) {
  if (!skiNowSendCb) return;
  esp_now_send_info_t info;
  memset(&info, 0, sizeof(info));
  skiNowSendCb(&info, ok ? ESP_NOW_SEND_SUCCESS : ESP_NOW_SEND_FAIL);
}
static int skiNowFind(const uint8_t* m) {
  for (int i = 0; i < skiNowPeerN; i++) if (!memcmp(skiNowPeers[i], m, 6)) return i;
  return -1;
}

extern "C" {

esp_err_t esp_now_init(void) {
  if (skiNowUp) return ESP_OK;
  c5.nowRecv = skiNowOnRecv;
  c5.nowSent = skiNowOnSent;
  skiNowPeerN = 0;
  if (!c5.nowInit()) {
    Serial.println(c5.linked() ? "Cluster: the C5 would not start ESP-NOW" : "Cluster: no C5 on the link (ESP-NOW runs on the C5)");
    return ESP_FAIL;
  }
  skiNowUp = true;
  Serial.printf("Cluster: ESP-NOW on the C5, MAC %s\n", c5.mac());
  return ESP_OK;
}
esp_err_t esp_now_deinit(void) {
  if (skiNowUp) c5.nowDeinit();
  skiNowUp = false;
  skiNowPeerN = 0;
  return ESP_OK;
}
esp_err_t esp_now_register_recv_cb(esp_now_recv_cb_t cb) { skiNowRecvCb = cb; return ESP_OK; }
esp_err_t esp_now_unregister_recv_cb(void) { skiNowRecvCb = nullptr; return ESP_OK; }
esp_err_t esp_now_register_send_cb(esp_now_send_cb_t cb) { skiNowSendCb = cb; return ESP_OK; }
esp_err_t esp_now_unregister_send_cb(void) { skiNowSendCb = nullptr; return ESP_OK; }

bool esp_now_is_peer_exist(const uint8_t* peer_addr) { return peer_addr && skiNowFind(peer_addr) >= 0; }

esp_err_t esp_now_add_peer(const esp_now_peer_info_t* peer) {
  if (!skiNowUp) return ESP_ERR_ESPNOW_NOT_INIT;
  if (!peer) return ESP_ERR_ESPNOW_ARG;
  if (skiNowFind(peer->peer_addr) >= 0) return ESP_ERR_ESPNOW_EXIST;
  if (skiNowPeerN >= ESP_NOW_MAX_TOTAL_PEER_NUM) return ESP_ERR_ESPNOW_FULL;
  memcpy(skiNowPeers[skiNowPeerN++], peer->peer_addr, 6);
  c5.nowPeer(peer->peer_addr, true);
  return ESP_OK;
}
esp_err_t esp_now_del_peer(const uint8_t* peer_addr) {
  int i = peer_addr ? skiNowFind(peer_addr) : -1;
  if (i < 0) return ESP_ERR_ESPNOW_NOT_FOUND;
  memmove(skiNowPeers[i], skiNowPeers[i + 1], (skiNowPeerN - i - 1) * 6);
  skiNowPeerN--;
  c5.nowPeer(peer_addr, false);
  return ESP_OK;
}
esp_err_t esp_now_send(const uint8_t* peer_addr, const uint8_t* data, size_t len) {
  if (!skiNowUp) return ESP_ERR_ESPNOW_NOT_INIT;
  if (!peer_addr || !data || len == 0 || len > ESP_NOW_MAX_DATA_LEN) return ESP_ERR_ESPNOW_ARG;
  if (skiNowFind(peer_addr) < 0) return ESP_ERR_ESPNOW_NOT_FOUND;
  return c5.nowSend(peer_addr, data, len) ? ESP_OK : ESP_FAIL;
}

}  // extern "C"

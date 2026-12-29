// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
//
// 電源の部品（AXP2101）で、電池の残量、充電のしかた、画面の明かり、電源を切る
// 処理を扱う。
#include "Power.hpp"
#include "bsp/m5stack_core_s3.h"
#include "driver/i2c_master.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"

namespace {
constexpr int64_t READ_EVERY_US = 5 * 1000000LL;
i2c_master_dev_handle_t chip;

bool read(uint8_t address, uint8_t &value) {
  return i2c_master_transmit_receive(chip, &address, 1, &value, 1, 100) ==
         ESP_OK;
}
// mask のビットだけを書き換える。
bool write(uint8_t address, uint8_t mask, uint8_t value) {
  uint8_t now;
  if (!read(address, now))
    return false;
  const uint8_t data[] = {address, uint8_t((now & ~mask) | value)};
  return i2c_master_transmit(chip, data, sizeof(data), 100) == ESP_OK;
}
} // namespace

void power_init() {
  i2c_device_config_t config{};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = 0x34;
  config.scl_speed_hz = 400000;
  ESP_ERROR_CHECK(
      i2c_master_bus_add_device(bsp_i2c_get_handle(), &config, &chip));

  // はじめの値は本体ごとにちがい、充電が始まらないものや、電圧が正しくない
  // ものがある。そこで、M5Stack公式の M5Unified と同じように決めておく。
  // 電流だけは、LITEの小さい電池（200mAh）に合わせて控えめにする。
  // 最後の2行で充電が始まるので、それまでの行が失敗したらやめる。
  if (!write(0x64, 0x07, 3) ||    // 4.2Vまで
      !write(0x62, 0x1F, 4) ||    // 100mAで
      !write(0x61, 0x0F, 1) ||    // 空に近い間は 25mAで
      !write(0x63, 0x1F, 0x11) || // 25mAまで減ったら終わる
      !write(0x50, 0x10, 0x10) || // 電池に温度計はないので、温度は見ない
      !write(0x18, 0x02, 0x02))   // 充電する
    ESP_LOGW("Power", "Cannot set up charging");
  write(0x68, 0x01, 0x01); // 電池がつながっているかを、いつも調べる

  // 電圧が一瞬下がっただけで電源が切れ、ボタンを押すまで入らなくなるのを防ぐ。
  // これも M5Unified と同じ。
  write(0x23, 0x1F, 0);
}

Battery power_battery() {
  static Battery battery{-1, false, false};
  static int64_t next = 0;
  const int64_t now = esp_timer_get_time();
  if (now >= next) {
    next = now + READ_EVERY_US;
    uint8_t parts, state, percent;
    if (read(0x00, parts) && read(0x01, state) && read(0xA4, percent) &&
        percent <= 100)
      battery = {parts & 0x08 ? percent : -1, (state >> 5 & 3) == 1,
                 bool(parts & 0x20)};
  }
  return battery;
}
void power_light(int level) {
  // 明かりの強さは、部品のつごうで8段階（2.6〜3.3V）に分かれる。
  // この関数には、2.5Vから3.3Vまでの間の割合（%）で渡す。
  bsp_display_brightness_set(level ? level * 25 / 2 + 1 : 0);
}
void power_off() {
  // 切ることを、Wi-Fiの相手にも知らせる。黙って切れると、しばらくの間、
  // つなげる台数に数えられたままになる。
  esp_wifi_disconnect();
  vTaskDelay(pdMS_TO_TICKS(100));
  write(0x10, 0x01, 0x01);
}

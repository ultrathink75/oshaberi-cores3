// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
//
// 本体の中の部品（電源、タッチ、カメラ、音など）との通信が、失敗したときの備え。
// 通信はごくまれに失敗する。公式の部品の処理には、1回の失敗で本体を再起動する
// ものがあるので、会話が途切れないように、少し待ってやり直す。
// CMakeLists.txt の --wrap の指定で、もとの関数の代わりに、ここの関数が呼ばれる。
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" {
decltype(i2c_master_transmit) __real_i2c_master_transmit;
decltype(i2c_master_receive) __real_i2c_master_receive;
decltype(i2c_master_transmit_receive) __real_i2c_master_transmit_receive;
esp_err_t __real_esp_lcd_touch_read_data(void *touch);
}

namespace {
template <auto original, class... Values> esp_err_t retry(Values... values) {
  for (int tries = 1;; ++tries) {
    const auto result = original(values...);
    if (result == ESP_OK || tries == 3)
      return result;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}
} // namespace

extern "C" {
esp_err_t __wrap_i2c_master_transmit(i2c_master_dev_handle_t part,
                                     const uint8_t *data, size_t size,
                                     int limit_ms) {
  return retry<__real_i2c_master_transmit>(part, data, size, limit_ms);
}
esp_err_t __wrap_i2c_master_receive(i2c_master_dev_handle_t part,
                                    uint8_t *answer, size_t size,
                                    int limit_ms) {
  return retry<__real_i2c_master_receive>(part, answer, size, limit_ms);
}
esp_err_t __wrap_i2c_master_transmit_receive(i2c_master_dev_handle_t part,
                                             const uint8_t *data, size_t size,
                                             uint8_t *answer,
                                             size_t answer_size, int limit_ms) {
  return retry<__real_i2c_master_transmit_receive>(part, data, size, answer,
                                                   answer_size, limit_ms);
}
// タッチは、やり直しても失敗したら、触っていないことにする。
esp_err_t __wrap_esp_lcd_touch_read_data(void *touch) {
  __real_esp_lcd_touch_read_data(touch);
  return ESP_OK;
}
}

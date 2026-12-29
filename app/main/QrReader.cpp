// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "QrReader.hpp"
#include "Photo.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "quirc.h"
#include <atomic>
#include <cstring>
#include <mutex>
#include <utility>

using photo::HEIGHT, photo::WIDTH;

namespace {
quirc *finder; // 探す部品
TaskHandle_t task;
std::atomic<bool> busy{false}; // 探している間は true
std::mutex guard;              // text を守る
std::string text;

// 白と黒に分ける。明るさは場所によって違うので、まわりの平均を基準にする。
// inverted なら、白黒が逆のQRコードを探すために、逆に分ける。
void separate(uint8_t *pixels, bool inverted) {
  constexpr int SIZE = 16, ACROSS = WIDTH / SIZE, DOWN = HEIGHT / SIZE;
  constexpr int MARGIN = 6; // 平均との差がこれ以下の点は、ざらつきとみなす
  uint16_t total[DOWN][ACROSS]{}; // 16×16の区画ごとの、明るさの合計
  for (int y = 0; y < int(HEIGHT); ++y)
    for (int x = 0; x < int(WIDTH); ++x)
      total[y / SIZE][x / SIZE] += pixels[y * WIDTH + x];

  const uint8_t black = inverted ? 255 : 0, white = 255 - black;
  for (int down = 0; down < DOWN; ++down)
    for (int across = 0; across < ACROSS; ++across) {
      int sum = 0, count = 0; // まわりの5×5の区画の平均を求める
      for (int y = down - 2; y <= down + 2; ++y)
        for (int x = across - 2; x <= across + 2; ++x)
          if (y >= 0 && y < DOWN && x >= 0 && x < ACROSS) {
            sum += total[y][x];
            ++count;
          }
      const int limit = sum / (count * SIZE * SIZE) - MARGIN;
      auto *row = pixels + (down * WIDTH + across) * SIZE;
      for (int y = 0; y < SIZE; ++y, row += WIDTH)
        for (int x = 0; x < SIZE; ++x)
          row[x] = row[x] < limit ? black : white;
    }
}

void run(void *) {
  auto *code = new quirc_code;
  auto *data = new quirc_data;
  for (unsigned turn = 0;; ++turn) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    separate(quirc_begin(finder, nullptr, nullptr), turn % 4 == 3);
    quirc_end(finder);
    for (int i = 0; i < quirc_count(finder); ++i) {
      quirc_extract(finder, i, code);
      auto error = quirc_decode(code, data);
      if (error == QUIRC_ERROR_DATA_ECC) { // 左右が逆に写っているかもしれない
        quirc_flip(code);
        error = quirc_decode(code, data);
      }
      if (error != QUIRC_SUCCESS)
        continue;
      std::lock_guard lock(guard);
      text.assign(reinterpret_cast<const char *>(data->payload),
                  data->payload_len);
      break;
    }
    busy = false;
  }
}
// 初めて使うときに用意して、そのまま残す。
bool prepare() {
  if (task)
    return true;
  if (!finder)
    finder = quirc_new();
  if (finder && !quirc_resize(finder, WIDTH, HEIGHT) &&
      xTaskCreatePinnedToCoreWithCaps(run, "qr", 16384, nullptr, 2, &task, 0,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) ==
          pdPASS)
    return true;
  ESP_LOGE("QrReader", "Cannot start the reader");
  return false;
}
} // namespace

namespace qr {
void look(const uint8_t *pixels) {
  if (!prepare() || busy.exchange(true))
    return;
  memcpy(quirc_begin(finder, nullptr, nullptr), pixels, photo::BYTES);
  xTaskNotifyGive(task);
}
std::string take_text() {
  std::lock_guard lock(guard);
  return std::exchange(text, {});
}
} // namespace qr

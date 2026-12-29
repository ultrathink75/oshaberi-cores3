// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
//
// M5Stack CoreS3 LITE で、カメラの映像を見せながらGPT-Liveと日本語で話す。
#include "Audio.hpp"
#include "Board.hpp"
#include "Clock.hpp"
#include "Load.hpp"
#include "Power.hpp"
#include "Prompt.hpp"
#include "Screen.hpp"
#include "Settings.hpp"
#include "Sound.hpp"
#include "Talk.hpp"
#include "Tools.hpp"
#include "Video.hpp"
#include "Wifi.hpp"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include <cstdlib>

namespace {
// 会話を進めて、その様子を画面に出す。
void run(void *) {
  // 30秒のあいだ画面を描く処理が進まなければ、固まったとみなして、再起動する。
  // 固まったまま、会話の料金がかかり続けるのを防ぐ。
  esp_task_wdt_add(nullptr);
  for (;;) {
    tools_update();
    screen_update(talk_update(screen_untouched_ms()));
    if (screen_alive())
      esp_task_wdt_reset();
    load_log();
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
} // namespace

extern "C" void app_main() {
  if (nvs_flash_init() != ESP_OK) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    ESP_ERROR_CHECK(nvs_flash_init());
  }
  clock_init();
  // JSONを読み書きする部品は、細かいメモリをたくさん使う。
  // 内蔵のメモリは少ないので、外付けのほうに置く。
  cJSON_Hooks hooks{[](size_t bytes) {
                      return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
                    },
                    free};
  cJSON_InitHooks(&hooks);
  const bool ready = settings_load();
  audio_init();
  power_init();
  screen_init();
  if (!ready) {
    ESP_LOGE("Main", "設定がありません。write.py を実行してください");
    screen_update({});
    return;
  }

  static live_esp32_config_t config{};
  config.api_key = settings.api_key;
  config.model = "gpt-live-1.2";
  config.voice = settings.voice;
  config.before_offer = write_prompt; // AIへの指示は、ここで書く
  // 裏側で働くモデル。ウェブの検索、細かい写真の文字読み、端末の操作をする役。
  config.responses_model = "gpt-6-luna";
  config.responses_web_search = true;
  config.tools_json = TOOLS_JSON;
  config.execute_tool = tool_run;
  config.wake_on_speech = true; // 30秒黙っていると待機し、声で再開する
  config.idle_timeout_s = 30;
  sound_setup(config);
  config.capture_video = stackchan::capture_video;
  config.video_close = stackchan::close_video;
  config.capture_photo = board::capture_photo;
  // 「話す」を押す前に接続を準備しておき、押したらすぐ始める。
  config.instant_connect = true;
  ESP_ERROR_CHECK(live_esp32_init(&config));
  live_esp32_camera(settings.uses_camera());
  talk_init();
  wifi_init();
  // 声の処理で混むコア0を避け、映像より高い優先順位で、字幕を進める。
  ESP_ERROR_CHECK(xTaskCreatePinnedToCore(run, "app", 8192, nullptr, 4, nullptr,
                                          1) == pdPASS
                      ? ESP_OK
                      : ESP_ERR_NO_MEM);
}

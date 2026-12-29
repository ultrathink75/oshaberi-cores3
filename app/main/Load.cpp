// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Load.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "live_esp32.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <utility>

Work load_echo, load_draw, load_video;
std::atomic<uint32_t> load_lost{0};

void Work::add(int64_t started) {
  const uint32_t us = esp_timer_get_time() - started;
  ++count;
  total_us += us;
  max_us = std::max(max_us.load(), us);
}

namespace {
constexpr const char *TAG = "Load";
// 調べる仕事。IDLE は、そのコアが何もしていない時間。
constexpr const char *TASKS[] = {
    "IDLE0",      "IDLE1",      "live_mic", "live_speaker", "live_control",
    "live_tools", "taskLVGL",   "swdraw",   "preview",      "app",
    "tiT",        "esp_timer",  "wifi"};

// 前に出してからの分だけを取り出して、はじめに戻す。
struct Taken {
  unsigned count, average, max;
  explicit Taken(Work &work)
      : count(work.count.exchange(0)),
        average(work.total_us.exchange(0) / std::max(count, 1u)),
        max(work.max_us.exchange(0)) {}
};

struct Sound {
  float quiet = 0, loud = 0; // スピーカーが鳴っていないときの、マイクの音
  unsigned playing = 0, open = 0; // 鳴っていた回数と、そのうち届けた回数
  float mic = 0, heard = 0, left = 0; // 鳴っていたときの合計
  float worst = 0; // 取り除いたあとに、いちばん多く残った割合
} sound;
std::mutex sound_lock;
} // namespace

void load_sound(float mic, float heard, float left, bool open) {
  std::lock_guard lock(sound_lock);
  if (heard > 200) {
    ++sound.playing;
    sound.open += open;
    sound.mic += mic;
    sound.heard += heard;
    sound.left += left;
    if (mic > 100)
      sound.worst = std::max(sound.worst, left / mic);
  } else {
    sound.quiet = sound.loud ? std::min(sound.quiet, mic) : mic;
    sound.loud = std::max(sound.loud, mic);
  }
}

void load_log() {
  static int64_t last = 0;
  static uint32_t used[std::size(TASKS)];
  static live_esp32_status_t before{};
  const int64_t now = esp_timer_get_time();
  if (now - last < 5000000)
    return;
  const float percent = 100.0f / (now - last);
  const float seconds = (now - last) / 1e6f;
  last = now;

  live_esp32_status_t state{};
  live_esp32_status(&state);
  char line[320];
  size_t length = 0;
  for (size_t i = 0; i < std::size(TASKS); ++i) {
    const auto task = xTaskGetHandle(TASKS[i]);
    TaskStatus_t info{};
    if (task)
      vTaskGetInfo(task, &info, pdFALSE, eReady);
    const uint32_t spent = uint32_t(info.ulRunTimeCounter) - used[i];
    used[i] = info.ulRunTimeCounter;
    if (task && spent < 2 * 5000000)
      length += snprintf(line + length, sizeof(line) - length, " %s=%d",
                         TASKS[i], int(spent * percent + 0.5f));
  }
  const Taken echo(load_echo), draw(load_draw), video(load_video);
  const unsigned lost = load_lost.exchange(0);
  // 会話のはじめに数え直される数なので、減っていたら、はじめから数える。
  if (state.sent_packets < before.sent_packets)
    before = {};
  const unsigned sent = state.sent_packets - before.sent_packets;
  const unsigned played = state.played_samples - before.played_samples;
  const unsigned encode = state.encode_total_us - before.encode_total_us;
  const unsigned decode = state.decode_total_us - before.decode_total_us;
  before = state;
  if (!state.active)
    return;
  ESP_LOGI(TAG, "cpu%%%s", line);
  ESP_LOGI(TAG,
           "mic %.1f/s lost %.1f/s encode %u us, decode %u us, echo %.1f/s "
           "%u us max %u, draw %.1f/s %u us max %u, video %.1f/s %u us max %u",
           sent / seconds, lost / seconds, encode / std::max(sent, 1u),
           decode / std::max(played / 480, 1u), echo.count / seconds,
           echo.average, echo.max, draw.count / seconds, draw.average,
           draw.max, video.count / seconds, video.average, video.max);
  Sound heard;
  {
    std::lock_guard lock(sound_lock);
    heard = std::exchange(sound, {});
  }
  const float times = std::max(heard.playing, 1u);
  ESP_LOGI(TAG,
           "sound quiet=%.0f loud=%.0f playing=%u open=%u mic=%.0f heard=%.0f "
           "left=%.0f worst=%.2f",
           heard.quiet, heard.loud, heard.playing, heard.open,
           heard.mic / times, heard.heard / times, heard.left / times,
           heard.worst);
}

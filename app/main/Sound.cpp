// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
//
// AIの声の音量、タイマーの音、AIの声がマイクに回り込むのを防ぐ処理。
#include "Sound.hpp"
#include "AppPolicy.hpp"
#include "Audio.hpp"
#include "Echo.hpp"
#include "Settings.hpp"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>

namespace {
// AIの声が止まってから、マイクを戻すまでの時間。
// スピーカーに残っている音（120ミリ秒）と、部屋の響きの分を待つ。
constexpr int64_t ECHO_US = 300000;
// これより小さい音は、AIが黙っているとみなす（最大は32767）。
constexpr int QUIET = 300;

std::atomic<int64_t> silent_at{0}; // AIの声が消えるはずの時刻

// ── マイクとスピーカーを使い始める、使い終わる ──
// 会話の途中でタイマーが鳴ることも、鳴っている間に会話が始まることもある。
// 使っているものの数を数えて、最後の1つが終わったら閉じる。
std::mutex guard;
int users = 0;
esp_err_t begin_audio() {
  std::lock_guard lock(guard);
  const auto result = users ? ESP_OK : audio_open();
  users += result == ESP_OK;
  return result;
}
void end_audio() {
  std::lock_guard lock(guard);
  if (users && !--users)
    audio_close();
}

// ── スピーカー ──
// 設定の音量を、音にかける数（0〜1）にする。2乗すると、耳の感じ方に近づく。
float volume() { return settings.volume * settings.volume / 10000.0f; }

// タイマーの音を重ねる。「ピピピッ」を1秒ごとに繰り返す。
std::atomic<bool> bell{false};
std::atomic<int> bell_at{0}; // 1秒のうち、どこまで鳴らしたか
void add_bell(int16_t *pcm, size_t samples) {
  constexpr int BEEP = AUDIO_RATE * 8 / 100, NEXT = AUDIO_RATE * 14 / 100;
  // 高さ2000ヘルツの音の、1周期分。
  static constexpr int WAVE[] = {0, 4500,  7794,  9000,  7794,  4500,
                                 0, -4500, -7794, -9000, -7794, -4500};
  int at = bell_at;
  for (size_t i = 0; i < samples; ++i) {
    const int beep = at % NEXT;
    if (at < 3 * NEXT && beep < BEEP) {
      // 急に鳴らすと「プツッ」と聞こえるので、はじめと終わりは小さくする。
      const int level = std::min({beep, BEEP - beep, 100});
      const int sound = pcm[i] + WAVE[beep % 12] * level / 100;
      pcm[i] = std::clamp(sound, -32767, 32767);
    }
    if (++at == AUDIO_RATE)
      at = 0;
  }
  bell_at = at;
}

// 音をスピーカーへ送る。音量は設定に合わせる。タイマーが鳴っていれば重ねる。
esp_err_t play(const int16_t *pcm, size_t samples) {
  const float gain = volume();
  int16_t scaled[AUDIO_CHUNK];
  while (samples) {
    const size_t count = std::min(samples, std::size(scaled));
    std::copy_n(pcm, count, scaled);
    if (bell)
      add_bell(scaled, count);
    int peak = 0;
    for (size_t i = 0; i < count; ++i) {
      peak = std::max(peak, std::abs(int(scaled[i])));
      scaled[i] = int16_t(scaled[i] * gain);
    }
    if (peak > QUIET)
      silent_at = esp_timer_get_time() + ECHO_US;
    const auto result = audio_write(scaled, count);
    if (result != ESP_OK)
      return result;
    pcm += count;
    samples -= count;
  }
  return ESP_OK;
}
// マイクの音を渡す。AIが話している間は、その声を取り除いてから渡す。
// 割り込みを使わない設定のときと、取り除けないときは、無音にする。
// 通訳のときも、無音にする。自分の訳が少しでも聞こえると、それをまた訳して
// しまうため。
esp_err_t listen(void *, int16_t *pcm, size_t samples) {
  int16_t heard[AUDIO_CHUNK];
  const auto result = audio_read(pcm, heard, samples);
  if (result != ESP_OK)
    return result;
  const bool interrupt = settings.interrupt && settings.mode != Mode::INTERPRET;
  const int64_t now = esp_timer_get_time();
  if (interrupt) // 部屋の響きが消えるまで、少し長めに取り除く
    echo_remove(pcm, heard, samples, volume(), now < silent_at + ECHO_US);
  if (!(interrupt && echo_ready()) && now < silent_at)
    memset(pcm, 0, samples * sizeof(*pcm));
  return ESP_OK;
}

// ── 会話の音、確かめる音、タイマーの音 ──
// どれも、これを持っている間だけ、スピーカーへ送る。
std::mutex speaker;
// 「ポン」と0.2秒鳴らす。
void chime() {
  std::lock_guard lock(speaker);
  constexpr int LENGTH = 10 * AUDIO_CHUNK;
  int16_t pcm[AUDIO_CHUNK];
  for (int at = 0; at < LENGTH;) {
    for (auto &sample : pcm) {
      // 急に鳴らすと「プツッ」と聞こえるので、はじめだけなめらかにする。
      const float level = std::min(at / 100.0f, 1 - float(at) / LENGTH);
      sample = int16_t(9000 * level *
                       sinf(at * 2 * float(M_PI) * 880 / AUDIO_RATE));
      ++at;
    }
    play(pcm, AUDIO_CHUNK);
  }
}
std::atomic<int64_t> voice_at{0}; // 会話の音が最後に届いた時刻
esp_err_t play_voice(void *, const int16_t *pcm, size_t samples) {
  voice_at = esp_timer_get_time();
  std::lock_guard lock(speaker);
  return play(pcm, samples);
}
// タイマーの音を、止められるまで鳴らす。
// 会話の音が届いている間は、play() が重ねて鳴らすので、待っているだけでよい。
void ring() {
  static constexpr int16_t NOTHING[AUDIO_CHUNK]{};
  while (bell) {
    bool played = false;
    if (std::unique_lock lock(speaker, std::try_to_lock);
        lock && esp_timer_get_time() - voice_at > 100000)
      played = play(NOTHING, AUDIO_CHUNK) == ESP_OK;
    if (!played)
      vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// 音を鳴らす処理は、別のタスクで動かす。同じものを、重ねては動かさない。
struct Player {
  void (*sound)();
  std::atomic<bool> busy{false};
} chimer{chime}, ringer{ring};
void run(void *arg) {
  auto &player = *static_cast<Player *>(arg);
  if (begin_audio() == ESP_OK) {
    player.sound();
    vTaskDelay(pdMS_TO_TICKS(150)); // スピーカーに残っている音を待つ
    end_audio();
  } else {
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
  player.busy = false;
  vTaskDelete(nullptr);
}
void start(Player &player) {
  if (!player.busy.exchange(true) &&
      xTaskCreatePinnedToCore(run, "sound", 6144, &player, 5, nullptr, 0) !=
          pdPASS)
    player.busy = false;
}
} // namespace

void sound_setup(live_esp32_config_t &config) {
  echo_init();
  config.playout_buffer_ms = stackchan::VOICE_PLAYOUT_MS;
  config.audio_open = [](void *) { return begin_audio(); };
  config.audio_close = [](void *) { end_audio(); };
  config.read = listen;
  config.write = play_voice;
  config.output_starvations = [](void *) { return audio_starvations(); };
}
void sound_check() {
  live_esp32_status_t call{};
  live_esp32_status(&call);
  if (!call.busy && !bell)
    start(chimer);
}
void sound_bell(bool on) {
  if (on && !bell)
    bell_at = 0;
  bell = on;
  if (on)
    start(ringer);
}

// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Echo.hpp"
#include "Audio.hpp"
#include "Load.hpp"
#include "esp_aec.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <utility>

namespace {
// Espressifの部品は1秒に16000個の音を受け取る作りだが、24000個のまま渡す。
// 音の高さが変わって見えるだけで、消える量も、声の残り方も、むしろ良かった。
constexpr int PART_RATE = 16000;
constexpr int FRAME = 512; // 1回に渡す数（約21ミリ秒）
constexpr float FRAME_SECONDS = float(FRAME) / AUDIO_RATE;

aec_handle_t *part;
int16_t *mic_in, *heard_in, *clean; // 1回に渡す分と、取り除いたあとの音
int filled = 0;
float scale;     // スピーカーで鳴った音を、何倍にして部品に渡すか
float ratio = 0; // 渡した音の何倍で、マイクに回り込むか。0 はまだ分からない
int age = 0;     // 部品を用意してから、鳴っている音を渡した回数
std::atomic<bool> ready{false}; // 取り除けるようになったか

// 音の大きさ（二乗の平均の平方根）。
float level(const int16_t *pcm) {
  int64_t sum = 0;
  for (int i = 0; i < FRAME; ++i)
    sum += int32_t(pcm[i]) * pcm[i];
  return std::sqrt(float(sum) / FRAME);
}

// 部品を、何も覚えていないはじめの状態で用意する。
void create(float new_scale) {
  scale = new_scale;
  ratio = age = 0;
  aec_config_t config{};
  config.mic_num = config.ref_num = config.out_num = 1;
  config.filter_length = 2;
  config.sample_rate = PART_RATE;
  config.caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  config.mode = AEC_MODE_FD_LOW_COST; // 両方が同時に話す会話のための設定
  config.nlp_level = AEC_NLP_LEVEL_AGGR;
  part = aec_create_from_config(&config);
  ESP_LOGI("Echo", "scale %.2f", scale);
  if (!part || aec_get_chunksize(part) != FRAME) {
    ESP_LOGE("Echo", "Echo cancellation is not available");
    part = nullptr;
  }
}

// 部品がよく働くのは、スピーカーで鳴った音が、ほどよい大きさのとき。
// 小さいと人の声まで消し、大きいとAIの声を消し残す。そこで、音量（0〜1）に
// 合わせて倍率を決め、鳴った音の大きさを確かめて、機器ごとのちがいを直す。
void fit(float heard, float volume) {
  constexpr float LOWEST = 800, BEST = 2200, HIGHEST = 4500, SCALE_MAX = 16;
  constexpr int SECOND = 1 / FRAME_SECONDS;
  static float full = 1.5f;  // 音量が1のときに、合う倍率
  static bool known = false; // それを、実際に鳴った音で確かめたか
  static float sum = 0;
  static int count = 0, misses = 0, still = 0;

  volume = std::max(volume, 0.01f);
  const float wanted = std::min(full / volume, SCALE_MAX);
  const bool fits = std::abs(std::log2(wanted / scale)) < 0.7f;
  if (heard < 20 * scale) { // 鳴っていない
    // 倍率は、声の切れ目で変える。途中で変えると、部品が慣れるのに時間がかかる。
    if (++still > SECOND / 6 && !fits) {
      aec_destroy(part); // 前の大きさで覚えたことは、じゃまになる
      create(wanted);
    }
    return;
  }
  still = 0;
  ready = ++age > SECOND / 3 && known && fits; // 部品が慣れるまで待つ
  sum += heard * heard;
  if (++count < SECOND) // 鳴っている1秒分ずつ確かめる
    return;
  const float usual = std::sqrt(sum / count);
  sum = count = 0;
  if (usual < HIGHEST && (usual > LOWEST || scale == SCALE_MAX)) {
    known = true;
    misses = 0;
  } else if (!known || ++misses == 2) { // 声の強弱では変えないよう、2回待つ
    full = scale * volume * BEST / usual;
    known = true;
    misses = 0;
  }
}

// 取り除いても、AIの声はわずかに残る。AIがそれを人の声とまちがえないように、
// 残った音が予想より大きくなったとき（＝人が話しているとき）だけ通す。
// 通すなら true を返す。
bool someone_speaks(float mic, float heard, float left) {
  constexpr float SHARE = 0.09f; // 回り込みのうち、残ることがある割合
  constexpr float SMALL = 60;    // これより小さい音は、気にしない
  constexpr float FADE_DB = 150; // 部屋の響きが消える速さ（1秒あたり）
  constexpr int HOLD = 0.4f / FRAME_SECONDS; // 声がとぎれても、通しておく回数
  static const float fade = std::pow(10.0f, -FADE_DB * FRAME_SECONDS / 20);
  static float echo = 0; // 今の回り込みの大きさの予想
  static int streak = 0, open = 0;

  if (heard > 200)
    ratio = ratio ? ratio + 0.05f * (std::min(mic / heard, 2 * ratio) - ratio)
                  : mic / heard;
  echo = std::max(ratio * heard, echo * fade);
  streak = left > SHARE * echo + SMALL ? streak + 1 : 0;
  if (streak >= 2) // 1回だけなら、物音かもしれない
    open = HOLD;
  else if (open)
    --open;
  return open || SHARE * echo < SMALL / 2;
}

void process(float volume, bool playing) {
  const float mic = level(mic_in), heard = level(heard_in);
  if (playing) {
    const int64_t started = esp_timer_get_time();
    aec_process(part, mic_in, heard_in, clean);
    load_echo.add(started);
  } else {
    memcpy(clean, mic_in, FRAME * sizeof(*clean));
  }
  fit(heard, volume);

  // 急に切り替えると「プツッ」と鳴るので、少しずつ変える。
  static float gate = 1;
  const float left = level(clean);
  const float target = someone_speaks(mic, heard, left) ? 1 : 0;
  load_sound(mic, heard, left, target && ready);
  if (gate == 1 && target == 1)
    return;
  for (int i = 0; i < FRAME; ++i) {
    gate += std::clamp(target - gate, -1 / 80.0f, 1 / 80.0f);
    clean[i] = int16_t(clean[i] * gate);
  }
}
} // namespace

void echo_init() {
  for (auto **buffer : {&mic_in, &heard_in, &clean})
    *buffer = static_cast<int16_t *>(heap_caps_aligned_calloc(
        16, FRAME, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (mic_in && heard_in && clean)
    create(1);
}
void echo_remove(int16_t *mic, const int16_t *heard, size_t samples,
                 float volume, bool playing) {
  if (!part)
    return;
  for (size_t i = 0; i < samples; ++i) {
    heard_in[filled] = std::clamp<float>(heard[i] * scale, -32768, 32767);
    mic_in[filled] = std::exchange(mic[i], clean[filled]);
    if (++filled == FRAME) {
      process(volume, playing);
      filled = 0;
    }
  }
}
bool echo_ready() { return part && ready; }

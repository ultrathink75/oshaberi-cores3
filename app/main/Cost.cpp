// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Cost.hpp"
#include "Clock.hpp"
#include "esp_timer.h"
#include "nvs.h"
#include <algorithm>
#include <cstdio>

namespace {
// 料金（ドル）。2026年12月28日時点。
// https://developers.openai.com/api/docs/pricing
constexpr double TALKING = 0.05 / 60, STANDBY = 0.02 / 60; // 1秒あたり
constexpr double VIDEO = 0.02 / 60; // 映像を送っている間、上の料金に加わる
constexpr double LEAST = 15; // つなぐたびに、少なくともこの秒数分がかかる
// 裏側のモデル（gpt-6-luna）の1トークンあたりと、ウェブの検索1回あたり。
constexpr double INPUT = 0.10e-6, CACHED = 0.01e-6, OUTPUT = 0.50e-6;
constexpr double SEARCH = 0.01;

// 今の接続。秒数は本体で数え、裏側の分はOpenAIから届いた数を使う。
struct {
  double talking, standby, video;
  live_usage_t backend;
} now{};
Cost finished; // この会話の、もう終わった接続の分

struct Month {
  int month = 0; // 2026年12月なら 202612
  Cost cost;
} saved;

Cost current() {
  const double seconds = now.talking + now.standby;
  if (!seconds)
    return {};
  const auto &b = now.backend;
  return {seconds,
          (now.talking + std::max(LEAST - seconds, 0.0)) * TALKING +
              now.standby * STANDBY + now.video * VIDEO +
              (b.input_tokens - b.cached_tokens) * INPUT +
              b.cached_tokens * CACHED + b.output_tokens * OUTPUT +
              b.web_searches * SEARCH};
}
Cost operator+(const Cost &a, const Cost &b) {
  return {a.seconds + b.seconds, a.dollars + b.dollars};
}
// 保存してある合計を、はじめの1回だけ読む。月が変わっていたら、0に戻す。
// 今が何月か分かれば true を返す。
bool load_month() {
  static bool loaded = false;
  nvs_handle_t nvs;
  if (!loaded && nvs_open("cost", NVS_READONLY, &nvs) == ESP_OK) {
    size_t size = sizeof(saved);
    if (nvs_get_blob(nvs, "month", &saved, &size) != ESP_OK)
      saved = {};
    nvs_close(nvs);
  }
  loaded = true;
  const int month = clock_month();
  if (month && month != saved.month)
    saved = {month, {}};
  return month;
}
} // namespace

void cost_begin() { finished = {}; }
void cost_count(const live_esp32_status_t &state) {
  static int64_t before = 0;
  const int64_t at = esp_timer_get_time();
  const double passed = std::min((at - before) / 1e6, 1.0);
  before = at;
  if (!state.active)
    return;
  (state.standby ? now.standby : now.talking) += passed;
  if (state.video_active)
    now.video += passed;
  now.backend = state.usage;
}
void cost_finish(const live_esp32_status_t &state) {
  if (!current().seconds)
    return;
  now.backend = state.usage;
  finished = finished + current();
  load_month();
  saved.cost = saved.cost + current();
  now = {};
  nvs_handle_t nvs;
  if (nvs_open("cost", NVS_READWRITE, &nvs) != ESP_OK)
    return;
  nvs_set_blob(nvs, "month", &saved, sizeof(saved));
  nvs_commit(nvs);
  nvs_close(nvs);
}
Cost cost_talk() { return finished + current(); }
Cost cost_month() {
  return load_month() ? saved.cost + current() : Cost{};
}
std::string cost_text(const Cost &cost) {
  char text[32];
  snprintf(text, sizeof(text), "約%.2fドル", cost.dollars);
  return text;
}

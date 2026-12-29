// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Timer.hpp"
#include "Clock.hpp"
#include "Sound.hpp"
#include "esp_timer.h"
#include <mutex>

namespace {
constexpr int64_t SECOND = 1000000;
// だれも止めなければ、この時間で音だけやめる。画面には出したままにする。
constexpr int64_t RING = 60 * SECOND;

std::mutex guard;  // 様子は、AIへの指示を書くタスクからも読まれる
Timer timer;
int64_t due = 0;   // 時間になる時刻（起動してからのマイクロ秒）
std::string when;  // その日時。時計が合っていなければ空
} // namespace

void timer_set(int seconds, const std::string &title,
               const std::string &label) {
  std::lock_guard lock(guard);
  timer = {true, seconds, title, label};
  due = esp_timer_get_time() + seconds * SECOND;
  when = clock_text(seconds);
}
void timer_cancel() {
  std::lock_guard lock(guard);
  timer = {};
}
Timer timer_update() {
  std::lock_guard lock(guard);
  const int64_t left = due - esp_timer_get_time();
  if (timer.on)
    timer.left = left > 0 ? int((left + SECOND - 1) / SECOND) : 0;
  sound_bell(timer.on && left <= 0 && left > -RING);
  return timer;
}
std::string timer_facts() {
  std::lock_guard lock(guard);
  if (!timer.on)
    return "タイマーはかかっていません。";
  const auto name = timer.label.empty() ? "" : "（" + timer.label + "）";
  if (!timer.left)
    return "タイマーの時間になり、音と画面で知らせています" + name + "。";
  return "タイマーは、" + (when.empty() ? "あとで" : when + "に") + "鳴ります" +
         name + "。";
}

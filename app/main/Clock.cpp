// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Clock.hpp"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <sys/time.h>
#include <utility>

namespace {
std::atomic<bool> right{false};      // インターネットで合わせたか
std::atomic<int64_t> give_up_at{0}; // 合うのを、この時刻まで待つ

void set_zone(const char *zone) {
  setenv("TZ", zone, 1);
  tzset();
}
tm local(time_t at) {
  tm parts;
  localtime_r(&at, &parts);
  return parts;
}
} // namespace

// 電源を切ると、時計は止まる。インターネットで合う前でも証明書の期限を
// 確かめられるように、だいたいの日時を入れておく。
void clock_init() {
  const auto *app = esp_app_get_description();
  char built[64];
  snprintf(built, sizeof(built), "%s %s", app->date, app->time);
  struct tm parts{};
  set_zone("UTC0");
  if (strptime(built, "%b %d %Y %H:%M:%S", &parts)) {
    const timeval start{mktime(&parts), 0};
    if (time(nullptr) < start.tv_sec)
      settimeofday(&start, nullptr);
  }
  set_zone("JST-9");
}
void clock_sync() {
  static bool ready = false;
  if (!ready) {
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    config.start = false;
    config.sync_cb = [](timeval *) {
      right = true;
      ESP_LOGI("Clock", "%s", clock_text().c_str());
    };
    ready = esp_netif_sntp_init(&config) == ESP_OK;
  }
  give_up_at = esp_timer_get_time() + 2000000;
  esp_netif_sntp_start(); // もう動いていれば、すぐに合わせ直す
}
void clock_wait() {
  while (!right && esp_timer_get_time() < give_up_at)
    vTaskDelay(pdMS_TO_TICKS(20));
}
std::string clock_text(int ahead) {
  if (!right)
    return "";
  constexpr const char *DAYS[] = {"日", "月", "火", "水", "木", "金", "土"};
  const auto t = local(time(nullptr) + ahead);
  char text[64];
  snprintf(text, sizeof(text), "%d年%d月%d日（%s）%d時%d分", t.tm_year + 1900,
           t.tm_mon + 1, t.tm_mday, DAYS[t.tm_wday], t.tm_hour, t.tm_min);
  return text;
}
int clock_until(int hour, int minute) {
  if (!right)
    return -1;
  constexpr int DAY = 24 * 3600;
  const auto t = local(time(nullptr));
  const int now = t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
  const int left = hour * 3600 + minute * 60 - now;
  return left > 0 ? left : left + DAY; // もう過ぎていれば、明日のその時刻
}
int clock_month() {
  if (!right)
    return 0;
  const auto t = local(time(nullptr));
  return (t.tm_year + 1900) * 100 + t.tm_mon + 1;
}
std::string duration_text(int seconds) {
  const std::pair<int, const char *> parts[] = {
      {seconds / 3600, "時間"}, {seconds / 60 % 60, "分"}, {seconds % 60, "秒"}};
  std::string text;
  for (const auto &[value, unit] : parts)
    if (value)
      text += std::to_string(value) + unit;
  return text.empty() ? "0秒" : text;
}

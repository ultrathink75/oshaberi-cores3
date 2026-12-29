// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Tools.hpp"
#include "Clock.hpp"
#include "Cost.hpp"
#include "Power.hpp"
#include "Settings.hpp"
#include "Talk.hpp"
#include "Timer.hpp"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

const char TOOLS_JSON[] = R"json([
{"type":"function","name":"device_status","description":"この端末の今の様子を調べる。日時、電池の残り、音量、画面の明るさ、カメラ、タイマーの残り時間、この会話と今月の料金の目安。","parameters":{"type":"object","properties":{},"required":[],"additionalProperties":false},"strict":true},
{"type":"function","name":"set_level","description":"音量（0〜100）か、画面の明るさ（1〜8）を変える。toとbyは、どちらか1つだけ入れる。","parameters":{"type":"object","properties":{"target":{"type":"string","enum":["volume","brightness"]},"to":{"type":["integer","null"],"description":"この値にする"},"by":{"type":["integer","null"],"description":"今の値に足す。下げるときは負の数。「大きくして」なら音量は20、「明るくして」なら2"}},"required":["target","to","by"],"additionalProperties":false},"strict":true},
{"type":"function","name":"set_timer","description":"タイマーをかける。時間になると、音と画面で知らせる。かけられるのは1つだけ。secondsとatは、どちらか1つだけ入れる。","parameters":{"type":"object","properties":{"seconds":{"type":["integer","null"],"description":"今から何秒後か"},"at":{"type":["string","null"],"description":"時刻で頼まれたとき。24時間の書き方で、19時5分なら 19:05"},"label":{"type":"string","description":"何の時間かを表す、10文字までの言葉。なければ空"}},"required":["seconds","at","label"],"additionalProperties":false},"strict":true},
{"type":"function","name":"device_action","description":"相手がはっきり頼んだときだけ使う。cancel_timerは、タイマーを取り消す。鳴っている音も止まる。camera_offは、カメラを切る。入れるのは、画面のボタンでしかできない。pause_talkは、会話を止める。会話を終わるように頼まれたときも、これを使う。","parameters":{"type":"object","properties":{"action":{"type":"string","enum":["cancel_timer","camera_off","pause_talk"]}},"required":["action"],"additionalProperties":false},"strict":true}
])json";

namespace {
constexpr int DAY = 24 * 3600;
constexpr size_t LABEL_BYTES = 60;

// 行ったこと、または、できなかった理由。AIはこれを読んで答える。
struct Result {
  bool ok;
  std::string text;
};

// 整数が入っていれば value に入れて、true を返す。
bool get(const cJSON *arguments, const char *name, int &value) {
  const auto *item = cJSON_GetObjectItemCaseSensitive(arguments, name);
  if (cJSON_IsNumber(item))
    value = item->valueint;
  return cJSON_IsNumber(item);
}
// 文字列が入っていなければ、空の文字列を返す。
std::string get(const cJSON *arguments, const char *name) {
  const char *text = cJSON_GetStringValue(
      cJSON_GetObjectItemCaseSensitive(arguments, name));
  return text ? text : "";
}

Result device_status() {
  const auto now = clock_text();
  const auto battery = power_battery();
  const auto timer = timer_update();
  const auto talk = cost_talk(), month = cost_month();
  std::string text = "今の日時：" + (now.empty() ? "分からない" : now);
  text += "\n電池：";
  text += battery.percent < 0 ? "つながっていない"
                              : "残り" + std::to_string(battery.percent) + "%";
  text += battery.charging ? "、充電中"
          : battery.usb    ? "、USBにつないである"
                           : "、USBにつないでいない";
  text += "\n音量：" + std::to_string(settings.volume) + "（0〜100）";
  text += "\n画面の明るさ：" + std::to_string(settings.brightness) + "（1〜8）";
  text += settings.camera ? "\nカメラ：入っている" : "\nカメラ：切れている";
  text += "\n" + timer_facts();
  if (timer.left)
    text += "残りは" + duration_text(timer.left) + "。";
  text += "\nこの会話：" + duration_text(talk.seconds) + "、" + cost_text(talk);
  if (month.seconds)
    text += "\n今月の合計：" + duration_text(month.seconds) + "、" +
            cost_text(month);
  return {true, text + "\n料金は目安。"};
}

Result set_level(const cJSON *arguments) {
  const bool volume = get(arguments, "target") == "volume";
  int &level = volume ? settings.volume : settings.brightness;
  // 画面のつまみと、同じ範囲、同じ刻みにする。
  const int low = volume ? 0 : 1, high = volume ? 100 : 8;
  const int step = volume ? 5 : 1;
  const int before = level;
  int to = 0, by = 0;
  if (get(arguments, "to", to)) {
    to = (std::clamp(to, low, high) + step / 2) / step * step;
  } else if (get(arguments, "by", by)) {
    by = std::clamp(by, low - high, high - low);
    // 少しだけ変えるように頼まれても、1つは動くようにする。
    to = before + (by + (by > 0 ? step - 1 : 1 - step)) / step * step;
  } else {
    return {false, "toかbyのどちらかに、数を入れてください。"};
  }
  level = std::clamp(to, low, high);
  settings_save();
  const std::string name = volume ? "音量" : "画面の明るさ";
  const auto range =
      "（" + std::to_string(low) + "〜" + std::to_string(high) + "）";
  if (level == before)
    return {true, name + "は、もう" + std::to_string(level) + "です" + range +
                      "。変えていません。"};
  return {true, name + "を" + std::to_string(before) + "から" +
                    std::to_string(level) + "に変えました" + range + "。"};
}

Result set_timer(const cJSON *arguments) {
  const auto at = get(arguments, "at");
  auto label = get(arguments, "label");
  std::string title;
  int seconds = 0, hour = 0, minute = 0;
  if (get(arguments, "seconds", seconds)) {
    if (seconds < 1 || seconds > DAY)
      return {false, "かけられるのは、1秒から24時間までです。"};
    title = duration_text(seconds) + "たちました";
  } else if (sscanf(at.c_str(), "%d:%d", &hour, &minute) == 2 && hour >= 0 &&
             hour < 24 && minute >= 0 && minute < 60) {
    seconds = clock_until(hour, minute);
    if (seconds < 0)
      return {false, "本体の時計が合っていません。何分後かで頼んでもらって"
                     "ください。"};
    title = std::to_string(hour) + "時" +
            (minute ? std::to_string(minute) + "分" : "") + "になりました";
  } else {
    return {false, "secondsかatのどちらかを、正しく入れてください。"};
  }
  if (label.size() > LABEL_BYTES) {
    size_t end = LABEL_BYTES;
    while ((label[end] & 0xC0) == 0x80) // 文字の途中では切らない
      --end;
    label.resize(end);
  }
  const auto before = timer_update();
  timer_set(seconds, title, label);
  std::string text = "タイマーをかけました。" + duration_text(seconds) + "後";
  const auto when = clock_text(seconds);
  text += when.empty() ? "に鳴ります。" : "の" + when + "に鳴ります。";
  if (before.left)
    text += "前のタイマー（残り" + duration_text(before.left) +
            "）は取り消しました。";
  if (seconds > 3600 && !power_battery().usb)
    text += "電池だけでは、鳴る前に電源が切れるかもしれません。USBにつなぐように"
            "伝えてください。";
  return {true, text};
}

Result device_action(const cJSON *arguments) {
  const auto action = get(arguments, "action");
  if (action == "cancel_timer") {
    const bool on = timer_update().on;
    timer_cancel();
    return {true, on ? "タイマーを止めました。"
                     : "タイマーはかかっていませんでした。"};
  }
  if (action == "camera_off") {
    if (!settings.camera)
      return {true, "カメラは、もう切れています。"};
    settings.camera = false;
    settings_save();
    return {true, "カメラを切りました。入れるときは、画面の上のカメラのボタンを"
                  "押してもらってください。"};
  }
  if (action == "pause_talk") {
    talk_pause();
    return {true, "会話を止めます。"};
  }
  return {false, "その操作はありません。"};
}

Result run(const char *name, const char *text) {
  auto *arguments = cJSON_Parse(text);
  const std::string tool = name;
  const Result result = tool == "device_status"   ? device_status()
                        : tool == "set_level"     ? set_level(arguments)
                        : tool == "set_timer"     ? set_timer(arguments)
                        : tool == "device_action" ? device_action(arguments)
                                                  : Result{false, "ない道具です。"};
  cJSON_Delete(arguments);
  return result;
}

// 道具は、画面や会話を進めるのと同じタスクで動かす。ほかの処理とぶつからず、
// 設定の保存もできる（SDKのタスクは、外付けのメモリを使うので保存できない）。
struct Job {
  const char *name, *arguments;
  Result result{};
  std::atomic<bool> done{false};
};
std::atomic<Job *> waiting{nullptr};
} // namespace

esp_err_t tool_run(void *, const char *name, const char *arguments,
                   char *result, size_t capacity, bool (*cancelled)(void *),
                   void *context) {
  Job job{name, arguments};
  waiting = &job;
  while (!job.done) {
    Job *mine = &job; // まだ始まっていなければ、取り消せる
    if (cancelled(context) && waiting.compare_exchange_strong(mine, nullptr)) {
      job.result.text = "取り消されました。";
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  snprintf(result, capacity, "%s", job.result.text.c_str());
  return job.result.ok ? ESP_OK : ESP_FAIL;
}
void tools_update() {
  if (auto *job = waiting.exchange(nullptr)) {
    job->result = run(job->name, job->arguments);
    job->done = true; // このあと、job はなくなる
  }
}

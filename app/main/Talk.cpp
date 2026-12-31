// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Talk.hpp"
#include "Clock.hpp"
#include "Cost.hpp"
#include "History.hpp"
#include "Settings.hpp"
#include "Timer.hpp"
#include "Wifi.hpp"
#include "esp_system.h"
#include "esp_timer.h"
#include "live_esp32.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace {
constexpr int64_t SECOND = 1000000;
// 置き忘れても料金がかかり続けないように、次のどちらかで、自動で止める。
// だれも話しかけないまま、この時間がたった（待機中も料金がかかる）。
constexpr int64_t SILENCE_LIMIT = 3 * 60 * SECOND;
// だれも画面にさわらないまま、この時間がたった（テレビの声などがあると、
// 待機に入らない）。1分前から、画面で知らせておく。
constexpr uint32_t UNTOUCHED_LIMIT_MS = 30 * 60000, NOTICE_MS = 60000;
// つなぎ直せないまま、この時間がたったら、あきらめる。
constexpr int64_t RECONNECT_LIMIT = 2 * 60 * SECOND;
// つなぎ直したあと、この時間切れなければ、もう大丈夫とみなす。
constexpr int64_t STABLE = 10 * SECOND;
// 「再開しました」と出しておく時間。
constexpr int64_t RESUMED = 3 * SECOND;
// 相手からは、だれも話していなくても、6秒に1回は何かが届く。
// この時間、何も届かなければ、その接続はもう使えないとみなす。
constexpr int64_t DEAD = 15 * SECOND;
// Wi-Fiが戻ったときは、1秒ごとに確かめているので、早く分かる。
constexpr int64_t DEAD_AFTER_WIFI = 3 * SECOND;

enum class Phase {
  NONE,    // 会話の接続がない。話していないか、止めている
  TALKING, // 会話の接続がある。つなぐ途中も含む
  WAITING, // 切れたので、つなぎ直す時を待っている
  CLOSING, // 接続を終わらせている
};
Phase phase = Phase::NONE;
std::atomic<bool> wanted{false};  // 「話す」「続ける」から、止めるまで true
std::atomic<bool> dropped{false}; // 「終わる」が押された
std::atomic<bool> resting{false}; // 画面が消えている
std::atomic<int> picked{-1}; // 選ばれたモードの番号。もう替えたら -1
bool talked = false; // 1度でも話せるようになった会話が、続いているか
Talk talk{};

// ここから下の時刻は、起動してからのマイクロ秒。まだなら 0。
int64_t offline_at = 0;   // Wi-Fiが、最後に切れていた
int64_t connected_at = 0; // 今の接続で、話せるようになった
int64_t standby_at = 0;   // 待機に入った
int64_t lost_at = 0;      // 通信が切れた。つなぎ直して安定したら 0 に戻す
int64_t next_try = 0;     // 次につなぎ直す
int tries = 0;            // つなぎ直した回数
bool second = false;      // はじめの接続を、もう一度だけやり直しているか
bool forget = false;      // 前の会話を渡せないので、渡さずにつなぎ直す

// ── 会話が止まった理由 ──
constexpr const char *LOST = "通信が切れました。";
constexpr const char *BLOCKED =
    "会話を始められません。\n別のWi-Fiで試してください。";
struct Reason {
  const char *part; // SDKの状態（英語）の一部
  const char *text; // 画面に出す文。なければ nullptr
  bool retry;       // 会話の途中なら、つなぎ直す
};
constexpr Reason REASONS[] = { // 上から順に探す
    {"ended: expired", "会話の長さの上限に\n達しました。", false},
    {"ended: content", "OpenAIの安全の仕組みで、\n会話が終わりました。", false},
    {"ended: close_requested", nullptr, false},
    {"ended", LOST, true},
    {"did not start", BLOCKED, true},
    {"HTTP 400", "この声を使えないようです。\n歯車から選び直してください。", false},
    {"HTTP 401", "APIキーが正しくありません。", false},
    {"HTTP 403", "このAPIキーでは、\nGPT-Liveを使えません。", false},
    {"HTTP 429", "OpenAIの利用上限か、\n残高不足です。", false},
    {"HTTP 5", "OpenAIが混み合っています。\n少し待ってください。", true},
    {"HTTP 0", "OpenAIにつながりません。\nWi-Fiを確認してください。", true},
    {"model access", "このAPIキーでは、\nGPT-Liveを使えません。", false},
    {"timed out", BLOCKED, true},
    {"disconnected", LOST, true},
    {"channel closed", LOST, true},
    // 切れたという知らせがないまま、終わったとき。
    {"Preparing", LOST, true},
    {"Creating", LOST, true},
    {"Connecting", LOST, true},
    {"Listening", LOST, true},
    {"Standby", LOST, true},
};
Reason explain(const char *status) {
  for (auto reason : REASONS)
    if (strstr(status, reason.part)) {
      // 始まる前に切れたなら、そのWi-Fiが会話の通信を通していないとみなす。
      if (reason.text == LOST && !talked)
        reason.text = BLOCKED;
      return reason;
    }
  // 知らないエラーは原文のまま出す（調べる手がかりになる）。
  static char other[200];
  snprintf(other, sizeof(other), "うまくいきませんでした。\n%s", status);
  return {"", other, true};
}

void stop(const char *message) {
  wanted = false;
  talk.message = message;
}
// 準備しておいた接続には、前の声やモードが入っている。捨てて、作り直す。
void prepare_again() {
  live_esp32_preconnect(false);
  live_esp32_preconnect(true);
}
void start() {
  cost_begin();
  talk.message = nullptr;
  connected_at = standby_at = lost_at = 0;
  tries = 0;
  second = forget = false;
  if (live_esp32_start() == ESP_OK)
    phase = Phase::TALKING;
  else
    stop(nullptr);
}
// 止めた会話を、続きから始める。切れたときと同じように、つなぎ直す。
void resume(int64_t now) {
  talk.message = nullptr;
  connected_at = standby_at = 0;
  tries = 0;
  forget = false;
  lost_at = next_try = now;
  phase = Phase::WAITING;
}

// 最後に何かが届いた時刻。
int64_t heard_at(const live_esp32_status_t &state, int64_t now) {
  return now - state.silent_ms * 1000LL;
}
// Wi-Fiが切れたあと、まだ何も届いていなければ、つながっているかどうか
// 分からないので、切れているとみなす。
bool is_cut(const live_esp32_status_t &state, int64_t now) {
  return heard_at(state, now) <= offline_at;
}

// 日時（分まで）、カメラ、タイマーの様子が変わるたびに、AIに知らせる。
void tell(const live_esp32_status_t &state) {
  static std::string told;
  if (!state.active || state.standby) {
    told.clear(); // 待機中は届かない。声で再開したら、すぐに知らせる
  } else if (const auto facts = talk_facts(); facts != told) {
    live_esp32_note(facts.c_str());
    told = facts;
  }
}
// 会話の接続がある間、切れていないかを見張る。
void watch(const live_esp32_status_t &state, int64_t now) {
  history_update(state.transcript_revision);
  cost_count(state);
  tell(state);
  const bool wifi = wifi_ready();
  if (!state.active) { // つなぐ途中
    if (!wifi)
      live_esp32_abort();
    return;
  }
  talked = true;

  const bool cut = is_cut(state, now);
  if (cut) {
    connected_at = 0;
    if (!lost_at)
      lost_at = now;
  } else if (!connected_at) {
    connected_at = now;
  } else if (now - connected_at > STABLE) {
    lost_at = tries = 0;
    forget = false;
  }
  const bool dead = cut ? wifi && now - offline_at > DEAD_AFTER_WIFI
                        : now - heard_at(state, now) > DEAD;
  // 裏側に頼んでも、もう断られるだけになったときも、新しくつなぎ直す。
  if (dead || (state.backend_broken && settings.avoid_error))
    live_esp32_abort();

  if (!state.standby)
    standby_at = 0;
  else if (!standby_at)
    standby_at = now;
}
// 会話の接続を終わらせる。終わるまで、続けて呼ぶ。
// 頼んだときから、マイクの音も映像も送られず、AIの声も止まる。
void close(const live_esp32_status_t &state, int64_t now) {
  phase = Phase::CLOSING;
  history_update(state.transcript_revision);
  connected_at = 0;
  lost_at = now;
  // 終わりのあいさつが届かないときと、すぐにまた話すときは、待たずにやめる。
  if (wanted || is_cut(state, now) || now - heard_at(state, now) > DEAD)
    live_esp32_abort();
  else
    live_esp32_stop();
}
// 会話の接続がひとりでに終わったとき、次にどうするかを決める。
void ended(const live_esp32_status_t &state, int64_t now) {
  phase = Phase::NONE;
  history_update(state.transcript_revision);
  cost_finish(state);
  connected_at = 0;
  if (!wanted)
    return;
  auto reason = explain(state.status);
  if (!talked) {
    // 先に準備しておいた接続が、使えなかっただけのことがある。
    // そのときは、ふつうのつなぎ方で、もう一度だけ始める。
    if (!second && strstr(state.status, "did not start") &&
        live_esp32_start() == ESP_OK) {
      second = true;
      phase = Phase::TALKING;
    } else {
      stop(wifi_ready() ? reason.text : nullptr);
    }
    return;
  }
  if (!forget && strstr(state.status, "HTTP 400"))
    forget = reason.retry = true; // 渡した会話が受け付けられなかった
  if (!reason.retry)
    return stop(reason.text);
  phase = Phase::WAITING;
  if (!lost_at)
    lost_at = now;
  next_try = now + std::min(3 * tries, 10) * SECOND; // はじめは、すぐに試す
  ++tries;
}
} // namespace

void talk_init() {
  switch (esp_reset_reason()) {
  case ESP_RST_BROWNOUT:
  case ESP_RST_PWR_GLITCH:
    talk.message = "電気が足りず再起動しました。\nUSBにつないでください。";
    break;
  case ESP_RST_PANIC:
  case ESP_RST_INT_WDT:
  case ESP_RST_TASK_WDT:
  case ESP_RST_WDT:
  case ESP_RST_CPU_LOCKUP:
    talk.message = "思わぬ不具合で、\n再起動しました。";
    break;
  default: // 電源を入れたとき、リセットボタンを押したときなど
    break;
  }
}
void talk_start() { wanted = true; }
void talk_pause() { wanted = false; }
void talk_end() { dropped = true; }
void talk_mode(Mode mode) {
  if (!wanted) // 続けて「話す」を押したときは、先に替えてから始める
    picked = int(mode);
}
void talk_rest(bool on) { resting = on; }
void talk_settings_changed() {
  if (phase == Phase::NONE && !talked) // そうでなければ、次につなぐときに変わる
    prepare_again();
}
std::string talk_facts() {
  if (settings.mode == Mode::INTERPRET)
    return "";
  const auto now = clock_text();
  return (now.empty() ? "今の日時は分かりません。" : "今は" + now + "です。") +
         (settings.camera ? "カメラは入っています。"
                          : "カメラは切られています。") +
         timer_facts();
}

Talk talk_update(uint32_t untouched_ms) {
  live_esp32_status_t state{};
  live_esp32_status(&state);
  const int64_t now = esp_timer_get_time();
  if (!wifi_ready())
    offline_at = now;
  if (dropped.exchange(false)) {
    talked = false;
    talk.message = nullptr;
  }
  if (const int mode = picked.exchange(-1); mode >= 0 && !talked) {
    talk.message = nullptr;
    if (settings.mode != Mode(mode)) {
      settings.mode = Mode(mode);
      settings_save();
      prepare_again();
    }
  }
  if (wanted && (phase == Phase::TALKING || phase == Phase::WAITING)) {
    if (standby_at && now - standby_at > SILENCE_LIMIT)
      stop("3分間、声がなかったので\n止めました。");
    else if (untouched_ms > UNTOUCHED_LIMIT_MS)
      stop("30分さわらなかったので、\n止めました。");
  }

  // 同意しても、しばらくすると、また同意が要るようになるWi-Fiがある。
  // 同意には時間がかかるので、つなぎ直しを続けずに、いったん止める。
  char name[33];
  if (wanted && wifi_state(name) == WifiState::CONSENT)
    stop(talked ? "Wi-Fiの同意が切れたので、\n会話を止めていました。" : nullptr);

  switch (phase) {
  case Phase::NONE:
    if (wanted)
      talked ? resume(now) : start();
    break;
  case Phase::TALKING:
    if (!state.busy)
      ended(state, now);
    else if (wanted)
      watch(state, now);
    else
      close(state, now);
    break;
  case Phase::WAITING:
    if (!wanted) {
      phase = Phase::NONE;
    } else if (now - lost_at > RECONNECT_LIMIT) {
      phase = Phase::NONE;
      stop("通信が切れました。\nつなぎ直せませんでした。");
    } else if (wifi_ready() && now >= next_try &&
               (forget ? live_esp32_start()
                       : live_esp32_resume(history_json().c_str())) == ESP_OK) {
      phase = Phase::TALKING;
    }
    break;
  case Phase::CLOSING:
    if (state.busy) {
      close(state, now);
    } else {
      cost_finish(state);
      phase = Phase::NONE;
    }
    break;
  }

  // 「話す」を押したら、すぐ始められるように、接続を準備しておく。
  // 続きから始めるときには使えないので、止めている間はしない。
  static bool prepared = false;
  if (const bool prepare = !talked && !resting; prepare != prepared)
    live_esp32_preconnect(prepared = prepare);

  talk.on = wanted;
  talk.paused = !talk.on && talked;
  talk.reconnecting = talk.on && talked && lost_at && !connected_at;
  talk.open = talk.reconnecting ||
              (talk.on && phase == Phase::TALKING && state.active);
  talk.resumed =
      talk.on && lost_at && connected_at && now - connected_at < RESUMED;
  talk.stopping_soon =
      talk.on && untouched_ms > UNTOUCHED_LIMIT_MS - NOTICE_MS;
  return talk;
}

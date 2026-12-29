// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "Settings.hpp"
#include <cstdint>
#include <string>

// 会話の始まりから終わりまでを受け持つ。
// 通信が切れたら、それまでの内容をAIに渡して、自動でつなぎ直す。
// 途中で止めることもできる。止めている間はOpenAIとの接続がないので、
// 音も映像も送らず、料金もかからない。
struct Talk {
  bool on;             // 話すときの画面にする
  bool open;           // 映像と字幕を出す。つなぎ直している間も true
  bool paused;         // 止めている。続きから話せる
  bool reconnecting;   // つなぎ直している
  bool resumed;        // つなぎ直したばかり
  bool stopping_soon;  // 長くさわっていないので、もうすぐ止める
  const char *message; // 会話が止まった理由など。なければ nullptr
};

// 起動したときに1回だけ呼ぶ。本体がひとりでに再起動していたら、その理由を、
// はじめの message にする。
void talk_init();
// 「話す」「続ける」を押したときに呼ぶ。止めている会話があれば、続きから始める。
void talk_start();
// 音も映像も止める。まだ話せるようになっていなければ、会話をやめる。
void talk_pause();
// 止めている会話を、終わりにする。
void talk_end();
// はじめの画面で、モードを選んだときに呼ぶ。次の会話から、そのモードになる。
void talk_mode(Mode mode);
// 画面を消したとき、点けたときに呼ぶ。消えている間は、接続の準備もやめておく。
void talk_rest(bool on);
// つなぐときにAIに渡す設定（声など）を変えたあとに呼ぶ。準備しておいた接続には
// 前の設定が入っているので、作り直す。話している間なら、次につないだときから変わる。
void talk_settings_changed();
// AIに知らせる、今の日時、カメラ、タイマーの様子。通訳では、何も知らせない。
std::string talk_facts();
// 会話を進めて、今の状態を返す。1秒に20回ほど呼ぶ。
// untouched_ms は、最後に画面にさわってからの時間。
Talk talk_update(uint32_t untouched_ms);

// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <vector>

// Wi-Fiを探してつなぎ、つながった相手を本体に覚えておく。

enum class WifiState {
  SEARCHING, // 覚えているWi-Fiを探している
  JOINING,   // つないでいる途中
  ONLINE,    // つながっている
  CONSENT,   // つながったが、使うには画面での同意が要る
  OFFLINE,   // つなげるWi-Fiが見つからない
};
enum class JoinResult { WAITING, OK, BAD_PASSWORD, NOT_FOUND, FULL, FAILED };

struct WifiNearby {
  char name[33];
  bool open;  // パスワードがいらない
  bool saved; // 前につないだことがある
  int channel; // 使っているチャンネル
};

void wifi_init();
// つながっていて、インターネットを使えるか。同意がまだなら false になる。
bool wifi_ready();
// 画面を消している間は true にする。電力を抑え、切れても探し直さない。
void wifi_rest(bool on);
// 今の状態を返す。name には、つながっている（つなごうとしている）相手が入る。
WifiState wifi_state(char (&name)[33]);
// 最後につなごうとしたとき、つなげる台数がいっぱいだと断られたか。
bool wifi_full();

// ── ここから下は、Wi-Fiを選ぶ画面が使う ──
// 画面を開いている間は、覚えているWi-Fiへ自動ではつながない。
void wifi_manual(bool on);
// 近くのWi-Fiを探す。終わると、wifi_nearby() が true と一覧を返す。
void wifi_search();
bool wifi_nearby(std::vector<WifiNearby> &list);
// つなぐ。つながったら覚える。password が nullptr なら、覚えているものを使う。
void wifi_join(const char *name, const char *password);
JoinResult wifi_join_result();
void wifi_cancel();
// 同意の画面をスマートフォンで開けるように、本体のWi-Fiを出して中継する。
void wifi_relay(bool on);

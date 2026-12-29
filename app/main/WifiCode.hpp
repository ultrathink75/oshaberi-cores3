// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <string>

// Wi-FiのQRコードの中身。
struct WifiCode {
  char name[33];
  char password[65]; // 空なら、パスワードのいらないWi-Fi
};
enum class CodeKind {
  WIFI,
  UNUSABLE, // Wi-Fi用だが、この本体ではつなげない方式
  OTHER,    // Wi-Fi用ではない
};
// 「WIFI:S:名前;T:方式;P:パスワード;;」という文字から、名前とパスワードを取り出す。
CodeKind read_wifi_code(const std::string &text, WifiCode &code);

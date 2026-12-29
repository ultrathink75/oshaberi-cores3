// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "WifiCode.hpp"
#include <cstdint>
#include <cstring>
#include <strings.h>

namespace {
bool is_utf8(const std::string &text) {
  int more = 0; // 今の文字の、残りのバイト数
  for (const uint8_t byte : text)
    if (more) {
      if ((byte & 0xC0) != 0x80)
        return false;
      --more;
    } else if (byte >= 0x80) {
      if (byte < 0xC2 || byte > 0xF4)
        return false;
      more = byte >= 0xF0 ? 3 : byte >= 0xE0 ? 2 : 1;
    }
  return !more;
}
// Androidは、「é」などを1バイトの文字（ISO 8859-1）で書くことがある。
std::string to_utf8(const std::string &text) {
  if (is_utf8(text))
    return text;
  std::string out;
  for (const uint8_t byte : text)
    if (byte < 0x80)
      out += char(byte);
    else
      (out += char(0xC0 | byte >> 6)) += char(0x80 | (byte & 0x3F));
  return out;
}
} // namespace

CodeKind read_wifi_code(const std::string &text, WifiCode &code) {
  if (strncasecmp(text.c_str(), "WIFI:", 5))
    return CodeKind::OTHER;
  const std::string all = to_utf8(text);
  std::string name, type, password;
  for (size_t at = 5; at < all.size(); ++at) {
    std::string key, value;
    for (; at < all.size() && all[at] != ':' && all[at] != ';'; ++at)
      key += all[at];
    if (at < all.size() && all[at] == ':')
      for (++at; at < all.size() && all[at] != ';'; ++at) {
        if (all[at] == '\\' && at + 1 < all.size())
          ++at; // 記号の前に付く印。次の文字を、そのまま使う
        value += all[at];
      }
    if (key == "S")
      name = value;
    else if (key == "T")
      type = value;
    else if (key == "P")
      password = value;
  }
  if (name.empty() || name.size() >= sizeof(code.name))
    return CodeKind::OTHER;
  if (type == "nopass")
    password.clear();
  if (type == "WEP" || type.find("EAP") != std::string::npos ||
      (!password.empty() && password.size() < 8) ||
      password.size() >= sizeof(code.password))
    return CodeKind::UNUSABLE;
  strcpy(code.name, name.c_str());
  strcpy(code.password, password.c_str());
  return CodeKind::WIFI;
}

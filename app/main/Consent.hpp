// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_netif.h"
#include <string>

// お店の無料Wi-Fiのように、画面での同意が要るWi-Fiのための処理。
// 本体にはブラウザーがないので、同意の画面はスマートフォンで開く。
// 同意のボタンは、使う人が自分で押す。本体が代わりに押すことはしない。

enum class Internet {
  OPEN,    // 使える
  CONSENT, // 同意の画面に回された
  UNKNOWN, // 返事がなくて、分からない
};
// 確認用のページを読んで、インターネットが使えるかを調べる。
// 返事がないときは、終わるまで何秒もかかる。
Internet internet_check();

// 本体のWi-Fiを出し、つないだスマートフォンの通信を、shop に中継する。
// shop から見ると、どの通信も本体のものなので、同意したことは本体に付く。
void relay_start(esp_netif_t *shop);
// 本体のWi-Fiだけを止める。shop とは、つながったままになる。
void relay_stop();
// 本体のWi-FiのQRコードに入れる文字。まだ出していなければ、空にする。
std::string relay_code();
// スマートフォンが、本体のWi-Fiにつながっているか。
bool relay_used();

// 本体のWi-Fiの番地を選ぶ。shop の番地やDNSサーバーと重ならないものにする。
esp_ip4_addr_t relay_address(const esp_netif_ip_info_t &shop,
                             esp_ip4_addr_t dns);

// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once

// Wi-Fiを選んで、名前とパスワードを入れる画面。話していないときに開く。
void wifi_pages_open();
// 画面での同意が要るWi-Fiで、同意の画面をスマートフォンで開くための画面。
void wifi_pages_consent();
// 今の状態に合わせて描き直す。画面が開いていれば true を返す。
bool wifi_pages_update();

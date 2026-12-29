// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "lvgl.h"

// カメラの映像を、画面に映しながら、AIにも送る。

// 映像を出す部品（320×240）を渡して、準備する。
void preview_init(lv_obj_t *area);
// 画面に映す、やめる。
void preview_show(bool on);
// 映像が画面に出ているか。始めてから1枚目が出るまで、1秒ほどかかる。
bool preview_ready();

// QRコードを読むために、細かい白黒の映像を area（320×240）に映す。
// 写ったものは、qr::look() に渡し続ける。話していないときに使う。
void scan_start(lv_obj_t *area);
// やめる。area を片付ける前に呼ぶ。どちらも、画面の鍵を持って呼ぶ。
void scan_stop();

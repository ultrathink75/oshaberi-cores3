// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "lvgl.h"
#include <string>

// 画面の部品を作る、共通の関数。
namespace ui {
constexpr uint32_t WHITE = 0xE5E9EB, GRAY = 0x9DAAB3, GREEN = 0x37D995,
                   RED = 0xFF607B, BLUE = 0x3CD9F0, YELLOW = 0xFFBF50;
constexpr int LINE_HEIGHT = 27;
extern lv_font_t font; // Noto Sans JP Medium、22px

void show(lv_obj_t *object, bool visible);
void set_text(lv_obj_t *label, const char *value);
void set_color(lv_obj_t *label, uint32_t color);
// 押せる部品の、枠と地の色。
void set_button_color(lv_obj_t *button, uint32_t color);

lv_obj_t *new_area(lv_obj_t *parent, int x, int y, int w, int h);
lv_obj_t *new_label(lv_obj_t *parent, uint32_t color, const char *text = "");
// 歯車や電池などの絵。LVGLの LV_SYMBOL_〜 を渡す。
lv_obj_t *new_icon(lv_obj_t *parent, uint32_t color, const char *symbol = "");
// 幅からはみ出す分を「…」にする、1行の文字。
lv_obj_t *new_line(lv_obj_t *parent, int x, int y, int w, uint32_t color,
                   const char *text = "");
lv_obj_t *new_button(lv_obj_t *parent, int x, int y, int w, int h,
                     uint32_t color, lv_event_cb_t pressed,
                     const char *text = nullptr, void *data = nullptr);

// 電波で届いた名前は、何が入っているか分からない。
// 表示できない文字や、こわれた文字を「?」に変える。
std::string printable(const char *text);
} // namespace ui

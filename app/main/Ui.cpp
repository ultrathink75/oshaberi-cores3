// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "Ui.hpp"
#include <cstring>

namespace ui {
lv_font_t font;

void show(lv_obj_t *object, bool visible) {
  lv_obj_set_hidden(object, !visible);
}
void set_text(lv_obj_t *label, const char *value) {
  if (strcmp(lv_label_get_text(label), value))
    lv_label_set_text(label, value);
}
void set_color(lv_obj_t *label, uint32_t color) {
  // 同じ色を設定しても描き直しになるので、変わるときだけにする。
  if (!lv_color_eq(lv_obj_get_style_text_color(label, LV_PART_MAIN),
                   lv_color_hex(color)))
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
}
void set_button_color(lv_obj_t *button, uint32_t color) {
  const auto value = lv_color_hex(color);
  const auto black = lv_color_black();
  lv_obj_set_style_border_color(button, value, 0);
  lv_obj_set_style_text_color(button, value, 0);
  lv_obj_set_style_bg_color(button, lv_color_mix(value, black, 40), 0);
  lv_obj_set_style_bg_color(button, lv_color_mix(value, black, 110),
                            LV_STATE_PRESSED);
}

lv_obj_t *new_area(lv_obj_t *parent, int x, int y, int w, int h) {
  auto *area = lv_obj_create(parent);
  lv_obj_remove_style_all(area);
  lv_obj_set_pos(area, x, y);
  lv_obj_set_size(area, w, h);
  lv_obj_set_scrollable(area, false);
  lv_obj_set_clickable(area, false);
  return area;
}
lv_obj_t *new_label(lv_obj_t *parent, uint32_t color, const char *text) {
  auto *label = lv_label_create(parent);
  // LVGLは、スクロールできる部品を描くたびに、中身の大きさを測り直す。
  // 「…」にした文字は、測る間だけ元に戻るので、同時に描いている側が
  // 文字の終わりを見失い、画面が固まることがある。測らせない。
  lv_obj_set_scrollable(label, false);
  set_color(label, color);
  lv_label_set_text(label, text);
  return label;
}
lv_obj_t *new_icon(lv_obj_t *parent, uint32_t color, const char *symbol) {
  auto *icon = new_label(parent, color, symbol);
  lv_obj_set_style_text_font(icon, &lv_font_montserrat_24, 0);
  return icon;
}
lv_obj_t *new_line(lv_obj_t *parent, int x, int y, int w, uint32_t color,
                   const char *text) {
  auto *label = new_label(parent, color, text);
  lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_pos(label, x, y);
  lv_obj_set_size(label, w, LINE_HEIGHT);
  return label;
}
lv_obj_t *new_button(lv_obj_t *parent, int x, int y, int w, int h,
                     uint32_t color, lv_event_cb_t pressed, const char *text,
                     void *data) {
  auto *button = lv_button_create(parent);
  lv_obj_remove_style_all(button);
  lv_obj_set_pos(button, x, y);
  lv_obj_set_size(button, w, h);
  lv_obj_set_style_radius(button, 8, 0);
  lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(button, 1, 0);
  set_button_color(button, color);
  lv_obj_add_event_cb(button, pressed, LV_EVENT_CLICKED, data);
  if (text) {
    auto *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_center(label);
  }
  return button;
}

std::string printable(const char *text) {
  std::string out;
  for (auto *p = reinterpret_cast<const uint8_t *>(text); *p;) {
    // 先頭のバイトから、この文字の続きのバイト数を決める（UTF-8）。
    const int more = *p < 0x80                 ? 0
                     : *p >= 0xC2 && *p < 0xE0 ? 1
                     : (*p & 0xF0) == 0xE0     ? 2
                     : *p >= 0xF0 && *p < 0xF5 ? 3
                                               : -1;
    uint32_t c = more > 0 ? *p & (0x3F >> more) : *p;
    int length = 1;
    for (; length <= more && (p[length] & 0xC0) == 0x80; ++length)
      c = c << 6 | (p[length] & 0x3F);
    lv_font_glyph_dsc_t glyph{};
    if (length == more + 1 && lv_font_get_glyph_dsc(&font, &glyph, c, 0) &&
        !glyph.is_placeholder)
      out.append(reinterpret_cast<const char *>(p), length);
    else
      out += '?';
    p += length;
  }
  return out;
}
} // namespace ui

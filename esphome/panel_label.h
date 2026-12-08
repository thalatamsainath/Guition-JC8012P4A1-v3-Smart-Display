// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <cstring>
#include <string>

#include "lvgl.h"

namespace panel_label {

inline void set_text(lv_obj_t *label, const char *text) {
  if (label == nullptr || text == nullptr) return;
  const char *current = lv_label_get_text(label);
  if (current == nullptr || std::strcmp(current, text) != 0) lv_label_set_text(label, text);
}

inline void set_text(lv_obj_t *label, const std::string &text) { set_text(label, text.c_str()); }

inline void set_text_color(lv_obj_t *obj, lv_color_t next) {
  if (obj == nullptr) return;
  if (!lv_color_eq(lv_obj_get_style_text_color(obj, LV_PART_MAIN), next)) {
    lv_obj_set_style_text_color(obj, next, 0);
  }
}

inline void set_text_color(lv_obj_t *obj, uint32_t hex) { set_text_color(obj, lv_color_hex(hex)); }

inline void set_bg_color(lv_obj_t *obj, lv_color_t next) {
  if (obj == nullptr) return;
  if (!lv_color_eq(lv_obj_get_style_bg_color(obj, LV_PART_MAIN), next)) {
    lv_obj_set_style_bg_color(obj, next, 0);
  }
}

inline void set_bg_color(lv_obj_t *obj, uint32_t hex) { set_bg_color(obj, lv_color_hex(hex)); }

inline void set_opa(lv_obj_t *obj, lv_opa_t opa) {
  if (obj == nullptr) return;
  if (lv_obj_get_style_opa(obj, LV_PART_MAIN) != opa) lv_obj_set_style_opa(obj, opa, 0);
}

inline void set_bg_opa(lv_obj_t *obj, lv_opa_t opa) {
  if (obj == nullptr) return;
  if (lv_obj_get_style_bg_opa(obj, LV_PART_MAIN) != opa) lv_obj_set_style_bg_opa(obj, opa, 0);
}

inline void set_border_color(lv_obj_t *obj, lv_color_t next) {
  if (obj == nullptr) return;
  if (!lv_color_eq(lv_obj_get_style_border_color(obj, LV_PART_MAIN), next)) {
    lv_obj_set_style_border_color(obj, next, 0);
  }
}

inline void set_border_color(lv_obj_t *obj, uint32_t hex) { set_border_color(obj, lv_color_hex(hex)); }

inline void set_border_width(lv_obj_t *obj, int32_t w) {
  if (obj == nullptr) return;
  if (lv_obj_get_style_border_width(obj, LV_PART_MAIN) != w) lv_obj_set_style_border_width(obj, w, 0);
}

inline lv_obj_t *box(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

inline lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t hex) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, text != nullptr ? text : "");
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(hex), 0);
  return l;
}

inline lv_obj_t *label(lv_obj_t *parent, const std::string &text, const lv_font_t *font, uint32_t hex) {
  return label(parent, text.c_str(), font, hex);
}

}  // namespace panel_label

// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>

#include "esphome/components/json/json_util.h"
#include "lvgl.h"
#include "panel_label.h"
#include "theme_palette.h"

namespace rail_stops {

namespace detail {

inline lv_color_t color(theme_palette::Token token) { return lv_color_hex(theme_palette::key(token)); }

inline lv_obj_t *box(lv_obj_t *parent, int width, int height) {
  auto *obj = panel_label::box(parent);
  lv_obj_set_size(obj, width, height);
  return obj;
}

inline lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t text_color,
                       lv_align_t align, int x) {
  auto *obj = lv_label_create(parent);
  lv_label_set_text(obj, text);
  lv_obj_set_style_text_font(obj, font, 0);
  lv_obj_set_style_text_color(obj, text_color, 0);
  lv_obj_align(obj, align, x, 0);
  return obj;
}

}  // namespace detail

inline lv_color_t status_color(int kind) {
  return detail::color(kind == 2 ? theme_palette::ERROR
                                 : kind == 1 ? theme_palette::ACCENT_INK : theme_palette::SUCCESS);
}

inline void render(lv_obj_t *list, JsonArrayConst calls, const lv_font_t *text, const lv_font_t *caption) {
  if (list == nullptr) return;
  lv_obj_clean(list);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(list, 0, 0);
  const size_t count = std::min<size_t>(calls.size(), 32);
  size_t i = 0;
  for (JsonObjectConst call : calls) {
    if (i == count) break;
    const bool first = i == 0;
    const bool last = ++i == count;
    const int kind = call["k"] | 0;
    auto *row = detail::box(list, lv_pct(100), 56);
    if (count > 1) {
      auto *line = detail::box(row, 3, first || last ? 28 : 56);
      lv_obj_set_pos(line, 8, first ? 28 : 0);
      lv_obj_set_style_bg_color(line, detail::color(theme_palette::HAIRLINE), 0);
      lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    }
    auto *dot = detail::box(row, 16, 16);
    lv_obj_align(dot, LV_ALIGN_LEFT_MID, 2, 0);
    lv_obj_set_style_radius(dot, 8, 0);
    lv_obj_set_style_bg_color(dot, detail::color(theme_palette::CARD), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(dot, 3, 0);
    lv_obj_set_style_border_color(dot, detail::color(kind == 2 ? theme_palette::ERROR : theme_palette::MUTED), 0);

    auto *name = detail::label(row, call["n"] | "", text,
                               detail::color(kind == 2 ? theme_palette::ERROR : theme_palette::INK),
                               LV_ALIGN_LEFT_MID, 36);
    lv_obj_set_size(name, 364, 30);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    detail::label(row, call["t"] | "", text,
                  detail::color(kind == 2 ? theme_palette::MUTED : theme_palette::INK),
                  LV_ALIGN_RIGHT_MID, -150);
    auto *status = detail::label(row, call["s"] | "", caption, status_color(kind), LV_ALIGN_RIGHT_MID, 0);
    lv_obj_set_width(status, 136);
    lv_obj_set_style_text_align(status, LV_TEXT_ALIGN_RIGHT, 0);
  }
  lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
}

}  // namespace rail_stops

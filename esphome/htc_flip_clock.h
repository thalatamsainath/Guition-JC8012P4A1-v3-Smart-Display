// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Split-flap mechanical flip-clock animator for the HTC Sense Nightstand overlay.
//
// The YAML only declares the two empty tile cards (Hours / Minutes); install() builds each tile's parts here so the
// geometry lives in one place:
//   - top_clip (0..HALF_H): reveals NEW's upper half behind the folding flap
//   - bot_clip (BOT_Y..): holds OLD's lower half until the unfolding flap covers it
//   - flap (dynamic): Phase 1 (0..500) folds OLD's upper half down into the hinge with gravity ease-in,
//     3D shadow darkening, and downward glyph travel; Phase 2 (500..1000) unfolds NEW's lower half from
//     the hinge with mechanical ease-out snap. Uses rectangular LVGL clipping only (zero clip_corner).
// set_light() switches between dark panels with light digits and white panels with dark digits.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "lvgl.h"
#include "panel_label.h"

namespace htc_flip_clock {

namespace detail {

// Tile card is TILE_W x TILE_H with a 1 px border; children are placed in its 446 x 414 content area.
constexpr int32_t TILE_W = 448;
constexpr int32_t TILE_H = 416;
constexpr int32_t TILE_RAD = 44;
constexpr int32_t CARD_INNER_W = TILE_W - 2;
constexpr int32_t INNER_H = TILE_H - 2;
constexpr int32_t HALF_H = INNER_H / 2 - 1;  // 206
constexpr int32_t HINGE_Y = HALF_H;
constexpr int32_t BOT_Y = HALF_H + 2;
constexpr int32_t CARD_RAD = TILE_RAD - 1;
// Digit visual centre sits a little below the geometric centre for Outfit numerals.
constexpr int32_t DIGIT_CENTER_Y = INNER_H / 2 + 5;
// Downward/upward travel ratio so the digit cap collapses into and emerges from the hinge.
constexpr float TRAVEL_RATIO = 0.38f;
constexpr uint32_t FLIP_DURATION_MS = 460;

// Fixed palettes, never touched by theme_palette.h: keep every value off the light-theme token list.
struct Colours {
  uint32_t card, border, top_bg, bot_bg, shadow_bg, txt_lit, txt_dim, hinge, pin;
};
constexpr Colours DARK{0x1B1917, 0x322F2C, 0x242220, 0x1B1917, 0x0F0E0D, 0xF4F0E8, 0x7A746C, 0x0B0A09, 0x383431};
constexpr Colours LIGHT{0xF3F1ED, 0xD9D4CD, 0xFBFAF7, 0xF3F1ED, 0xB9B4AD, 0x141210, 0x8C867E, 0x24211F, 0xC4BFB8};

struct Tile {
  lv_obj_t *card{nullptr};
  lv_obj_t *top_bg{nullptr};
  lv_obj_t *top_sq{nullptr};
  lv_obj_t *hinge{nullptr};
  lv_obj_t *pin_l{nullptr};
  lv_obj_t *pin_r{nullptr};
  lv_obj_t *top_lbl{nullptr};
  lv_obj_t *bot_lbl{nullptr};
  lv_obj_t *flap{nullptr};
  lv_obj_t *flap_fill{nullptr};
  lv_obj_t *flap_lbl{nullptr};
  std::string current;
  std::string target;
  bool phase2_set{false};
  bool flipping{false};
};

struct State {
  Tile hour{};
  Tile min{};
  bool installed{false};
  const Colours *c{&DARK};
};

inline State &state() {
  static State s{};
  return s;
}
inline const Colours &col() { return *state().c; }

inline uint32_t lerp_rgb(uint32_t a, uint32_t b, float t) {
  t = std::max(0.0f, std::min(1.0f, t));
  const int ar = static_cast<int>((a >> 16) & 0xFF);
  const int ag = static_cast<int>((a >> 8) & 0xFF);
  const int ab = static_cast<int>(a & 0xFF);
  const int br = static_cast<int>((b >> 16) & 0xFF);
  const int bg = static_cast<int>((b >> 8) & 0xFF);
  const int bb = static_cast<int>(b & 0xFF);
  const uint32_t r = static_cast<uint32_t>(ar + static_cast<int>(std::lround((br - ar) * t)));
  const uint32_t g = static_cast<uint32_t>(ag + static_cast<int>(std::lround((bg - ag) * t)));
  const uint32_t bl = static_cast<uint32_t>(ab + static_cast<int>(std::lround((bb - ab) * t)));
  return (r << 16) | (g << 8) | bl;
}

using panel_label::set_text;

inline void apply_instant(Tile &t, const std::string &val) {
  if (t.flap != nullptr) {
    lv_anim_delete(&t, nullptr);
    lv_obj_set_hidden(t.flap, true);
  }
  t.flipping = false;
  t.current = val;
  t.target = val;
  set_text(t.top_lbl, val);
  set_text(t.bot_lbl, val);
}

inline void update_flap_fill(Tile *t, int32_t rad, int32_t fill_y, lv_color_t col) {
  if (t->flap_fill == nullptr) return;
  if (rad <= 0) {
    lv_obj_set_hidden(t->flap_fill, true);
    return;
  }
  lv_obj_set_hidden(t->flap_fill, false);
  lv_obj_set_pos(t->flap_fill, 0, fill_y);
  lv_obj_set_size(t->flap_fill, CARD_INNER_W, rad);
  lv_obj_set_style_bg_color(t->flap_fill, col, 0);
}

inline void flip_exec_cb(void *var, int32_t p) {
  auto *t = static_cast<Tile *>(var);
  if (t == nullptr || t->flap == nullptr || t->flap_lbl == nullptr) return;

  if (p < 500) {
    // Phase 1: OLD top half folds down toward the hinge (gravity ease-in).
    const float u = static_cast<float>(p) / 500.0f;
    const float e = u * u;
    const int32_t h = std::max<int32_t>(2, static_cast<int32_t>(std::lround(static_cast<float>(HALF_H) * (1.0f - e))));
    const int32_t y = HINGE_Y - h;
    // Match the card's rounded top corners near y=0 while flap_fill keeps the hinge corners crisp and square.
    const int32_t rad = y < CARD_RAD ? std::min<int32_t>(CARD_RAD - y, h / 2) : 0;
    const lv_color_t bg = lv_color_hex(lerp_rgb(col().top_bg, col().shadow_bg, e));
    const int32_t shift = static_cast<int32_t>(std::lround(static_cast<float>(HALF_H - h) * TRAVEL_RATIO));
    const int32_t lbl_y = (DIGIT_CENTER_Y - HINGE_Y) + (h / 2) + shift;

    lv_obj_set_pos(t->flap, 0, y);
    lv_obj_set_size(t->flap, CARD_INNER_W, h);
    if (lv_obj_get_style_radius(t->flap, LV_PART_MAIN) != rad) lv_obj_set_style_radius(t->flap, rad, 0);
    lv_obj_set_style_bg_color(t->flap, bg, 0);
    update_flap_fill(t, rad, h - rad, bg);
    lv_obj_set_style_text_color(t->flap_lbl, lv_color_hex(lerp_rgb(col().txt_lit, col().txt_dim, e)), 0);
    lv_obj_set_y(t->flap_lbl, lbl_y);
  } else {
    // Phase 2: NEW bottom half unfolds down from the hinge (mechanical ease-out snap).
    if (!t->phase2_set) {
      t->phase2_set = true;
      set_text(t->flap_lbl, t->target);
    }
    const float u = static_cast<float>(p - 500) / 500.0f;
    const float inv = 1.0f - u;
    const float e = 1.0f - inv * inv;
    const int32_t h = std::max<int32_t>(2, static_cast<int32_t>(std::lround(static_cast<float>(HALF_H) * e)));
    const int32_t rad = h > (HALF_H - CARD_RAD) ? std::min<int32_t>(h - (HALF_H - CARD_RAD), CARD_RAD) : 0;
    const lv_color_t bg = lv_color_hex(lerp_rgb(col().shadow_bg, col().bot_bg, e));
    const int32_t shift = static_cast<int32_t>(std::lround(static_cast<float>(HALF_H - h) * TRAVEL_RATIO));
    const int32_t lbl_y = (DIGIT_CENTER_Y - BOT_Y) - (h / 2) - shift;

    lv_obj_set_pos(t->flap, 0, BOT_Y);
    lv_obj_set_size(t->flap, CARD_INNER_W, h);
    if (lv_obj_get_style_radius(t->flap, LV_PART_MAIN) != rad) lv_obj_set_style_radius(t->flap, rad, 0);
    lv_obj_set_style_bg_color(t->flap, bg, 0);
    update_flap_fill(t, rad, 0, bg);
    lv_obj_set_style_text_color(t->flap_lbl, lv_color_hex(lerp_rgb(col().txt_dim, col().txt_lit, e)), 0);
    lv_obj_set_y(t->flap_lbl, lbl_y);
  }
}

inline void flip_ready_cb(lv_anim_t *a) {
  auto *t = static_cast<Tile *>(a->var);
  if (t == nullptr) return;
  t->current = t->target;
  t->flipping = false;
  set_text(t->top_lbl, t->current);
  set_text(t->bot_lbl, t->current);
  if (t->flap != nullptr) {
    lv_obj_set_hidden(t->flap, true);
  }
}

inline void flip_to(Tile &t, const std::string &val, bool animate, uint32_t delay_ms = 0) {
  if (t.top_lbl == nullptr || t.bot_lbl == nullptr || t.flap == nullptr || t.flap_lbl == nullptr) return;
  if (!animate || t.current.empty() || t.current == "--" || val == t.current) {
    if (val != t.target || !t.flipping) {
      apply_instant(t, val);
    }
    return;
  }
  if (t.flipping && t.target == val) return;

  // Finish any prior in-flight flip cleanly before starting the next.
  const std::string from = t.flipping ? t.target : t.current;
  lv_anim_delete(&t, nullptr);

  t.current = from;
  t.target = val;
  t.phase2_set = false;
  t.flipping = true;

  // Static top reveals NEW behind the folding flap; static bottom keeps OLD until Phase 2 lands.
  set_text(t.top_lbl, val);
  set_text(t.bot_lbl, from);
  set_text(t.flap_lbl, from);

  const lv_color_t top_bg = lv_color_hex(col().top_bg);
  lv_obj_set_pos(t.flap, 0, 0);
  lv_obj_set_size(t.flap, CARD_INNER_W, HALF_H);
  lv_obj_set_style_radius(t.flap, CARD_RAD, 0);
  lv_obj_set_style_bg_color(t.flap, top_bg, 0);
  update_flap_fill(&t, CARD_RAD, HALF_H - CARD_RAD, top_bg);
  lv_obj_set_style_text_color(t.flap_lbl, lv_color_hex(col().txt_lit), 0);
  lv_obj_align(t.flap_lbl, LV_ALIGN_CENTER, 0, (DIGIT_CENTER_Y - HINGE_Y) + (HALF_H / 2));
  lv_obj_set_hidden(t.flap, false);

  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, &t);
  lv_anim_set_values(&a, 0, 1000);
  lv_anim_set_duration(&a, FLIP_DURATION_MS);
  lv_anim_set_delay(&a, delay_ms);
  lv_anim_set_exec_cb(&a, flip_exec_cb);
  lv_anim_set_ready_cb(&a, flip_ready_cb);
  lv_anim_start(&a);
}

// A bare rectangle: no theme styles, no input, no scrolling (children are clipped to it).
inline lv_obj_t *rect(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

inline lv_obj_t *digit(lv_obj_t *parent, const lv_font_t *font, int32_t y) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, "--");
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_align(l, LV_ALIGN_CENTER, 0, y);
  return l;
}

inline void build(Tile &t, lv_obj_t *card, const lv_font_t *font) {
  t.card = card;
  lv_obj_set_size(card, TILE_W, TILE_H);
  lv_obj_set_style_radius(card, TILE_RAD, 0);
  lv_obj_set_style_border_width(card, 1, 0);
  lv_obj_set_style_pad_all(card, 0, 0);
  lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(card, LV_OBJ_FLAG_CLICKABLE);

  // Upper half: rounded top corners, square at the hinge.
  lv_obj_t *top_clip = rect(card, 0, 0, CARD_INNER_W, HALF_H, 0);
  lv_obj_set_style_bg_opa(top_clip, LV_OPA_TRANSP, 0);
  t.top_bg = rect(top_clip, 0, 0, CARD_INNER_W, HALF_H, CARD_RAD);
  t.top_sq = rect(top_clip, 0, HALF_H - CARD_RAD - 7, CARD_INNER_W, CARD_RAD + 7, 0);
  t.top_lbl = digit(top_clip, font, DIGIT_CENTER_Y - HALF_H / 2);

  lv_obj_t *bot_clip = rect(card, 0, BOT_Y, CARD_INNER_W, INNER_H - BOT_Y, 0);
  lv_obj_set_style_bg_opa(bot_clip, LV_OPA_TRANSP, 0);
  t.bot_lbl = digit(bot_clip, font, DIGIT_CENTER_Y - (BOT_Y + (INNER_H - BOT_Y) / 2));

  t.flap = rect(card, 0, 0, CARD_INNER_W, HALF_H, CARD_RAD);
  lv_obj_set_hidden(t.flap, true);
  t.flap_fill = rect(t.flap, 0, HALF_H - CARD_RAD, CARD_INNER_W, CARD_RAD, 0);
  t.flap_lbl = digit(t.flap, font, DIGIT_CENTER_Y - HALF_H / 2);

  t.hinge = rect(card, 0, HINGE_Y, CARD_INNER_W, 4, 0);
  const int32_t pin_h = 28, pin_w = 10;
  t.pin_l = rect(card, 14, BOT_Y - pin_h / 2, pin_w, pin_h, 3);
  t.pin_r = rect(card, CARD_INNER_W - 14 - pin_w, BOT_Y - pin_h / 2, pin_w, pin_h, 3);
}

inline void paint(Tile &t) {
  if (t.card == nullptr) return;
  const Colours &c = col();
  lv_obj_set_style_bg_color(t.card, lv_color_hex(c.card), 0);
  lv_obj_set_style_bg_opa(t.card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(t.card, lv_color_hex(c.border), 0);
  lv_obj_set_style_bg_color(t.top_bg, lv_color_hex(c.top_bg), 0);
  lv_obj_set_style_bg_color(t.top_sq, lv_color_hex(c.top_bg), 0);
  lv_obj_set_style_bg_color(t.flap, lv_color_hex(c.top_bg), 0);
  lv_obj_set_style_bg_color(t.flap_fill, lv_color_hex(c.top_bg), 0);
  lv_obj_set_style_bg_color(t.hinge, lv_color_hex(c.hinge), 0);
  lv_obj_set_style_bg_color(t.pin_l, lv_color_hex(c.pin), 0);
  lv_obj_set_style_bg_color(t.pin_r, lv_color_hex(c.pin), 0);
  for (lv_obj_t *l : {t.top_lbl, t.bot_lbl, t.flap_lbl}) lv_obj_set_style_text_color(l, lv_color_hex(c.txt_lit), 0);
}

}  // namespace detail

// Call once at boot with the two empty tile cards (Hours, Minutes) and the digit font; builds their parts.
inline void install(lv_obj_t *hour_card, lv_obj_t *min_card, const lv_font_t *font, bool light = false) {
  auto &s = detail::state();
  if (s.installed || hour_card == nullptr || min_card == nullptr || font == nullptr) return;
  s.c = light ? &detail::LIGHT : &detail::DARK;
  detail::build(s.hour, hour_card, font);
  detail::build(s.min, min_card, font);
  s.hour.current = s.hour.target = s.min.current = s.min.target = "--";
  detail::paint(s.hour);
  detail::paint(s.min);
  s.installed = true;
}

// White panels with dark digits (true) or dark panels with light digits (false).
inline void set_light(bool light) {
  auto &s = detail::state();
  const detail::Colours *next = light ? &detail::LIGHT : &detail::DARK;
  if (s.c == next) return;
  s.c = next;
  if (!s.installed) return;
  if (s.hour.flipping) detail::apply_instant(s.hour, s.hour.target);
  if (s.min.flipping) detail::apply_instant(s.min, s.min.target);
  detail::paint(s.hour);
  detail::paint(s.min);
}

// Update displayed HH:MM. When `animate == true`, any changed tile flips mechanically like a split-flap clock.
// When `opening_flip == true`, runs a crisp 1-minute entrance flip (prev_min -> min) like classic HTC Sense.
inline void set_time(int hour, int minute, bool animate = true, bool opening_flip = false) {
  auto &s = detail::state();
  if (!s.installed) return;
  char hbuf[4], mbuf[4];
  snprintf(hbuf, sizeof(hbuf), "%02d", hour);
  snprintf(mbuf, sizeof(mbuf), "%02d", minute);
  const std::string hs(hbuf);
  const std::string ms(mbuf);

  if (opening_flip) {
    const int prev_m = (minute + 59) % 60;
    char pmbuf[4];
    snprintf(pmbuf, sizeof(pmbuf), "%02d", prev_m);
    detail::apply_instant(s.hour, hs);
    detail::apply_instant(s.min, std::string(pmbuf));
    detail::flip_to(s.min, ms, true, 120);
    return;
  }

  const bool hour_changed = (hs != s.hour.current);
  detail::flip_to(s.hour, hs, animate, 0);
  // Stagger the minute flap slightly when both hour & minute roll over at :00 for authentic mechanical feel.
  detail::flip_to(s.min, ms, animate, hour_changed ? 90U : 0U);
}

inline void stop() {
  auto &s = detail::state();
  if (!s.installed) return;
  if (s.hour.flipping) detail::apply_instant(s.hour, s.hour.target);
  if (s.min.flipping) detail::apply_instant(s.min, s.min.target);
}

}  // namespace htc_flip_clock

// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Runtime theme (light / dark) and accent colour for the whole LVGL UI, applied at draw time.
//
// Every widget is styled at compile time with the light palette substitutions (${ui_bg}, ${ui_peach}, ...), and
// scripts keep setting those same light values at runtime. Instead of restyling hundreds of widgets, we hang one
// LVGL colour filter (LV_USE_COLOR_FILTER, an *inheritable* style property) on the screen and layers. When LVGL builds
// a draw descriptor it passes each colour (bg, border, outline, shadow, text, line, arc, recolor) through
// filter_cb(), which swaps any known light-palette value for the active theme's value. Colours that aren't in the
// palette (camera frames, artwork, album art, fixed swatches) pass through untouched.
//
// Cost: one lookup in a 20-entry table per colour per object draw. The filter adds no extra parent walk: LVGL already
// walks up the tree for the (inheritable) colour-filter property once it's compiled in. Changing theme just
// invalidates the screen; nothing is restyled, so the page-slide compositor and PIE fills are unaffected.
#pragma once

#include <array>
#include <cstdint>

#include "esphome/core/log.h"
#include "lvgl.h"

#if !LV_USE_COLOR_FILTER
#error "theme_palette.h needs -DLV_USE_COLOR_FILTER=1 in esphome: build_flags"
#endif

namespace page_slide {
inline void cancel();
}

namespace theme_palette {

// Token order. Must match the array passed to install() in guition-hub.yaml.
enum Token : uint8_t {
  BG, CARD, CARD_BORDER, INSET, PRESSED, TRACK, HAIRLINE,
  SAGE, SAGE_DEEP, LAVENDER, LAVENDER_PRESSED, LAVENDER_DEEP,
  PEACH, PEACH_PRESSED, PEACH_SOFT,
  INK, MUTED, ACCENT_INK, SUCCESS, ERROR,
  TOKEN_COUNT
};

enum Accent : uint8_t { ACCENT_PEACH, ACCENT_SAGE, ACCENT_LAVENDER, ACCENT_SKY, ACCENT_AMBER, ACCENT_COUNT };

namespace detail {

static const char *const TAG = "theme";

// Accent family: fill, pressed fill, soft tint, accent text/icon. Light fills are pastels under dark text; dark
// fills are deeper tones under light text (pastels can't carry light text), and the accent ink becomes the pastel.
struct AccentSet {
  uint32_t fill, pressed, soft, ink;
};

constexpr AccentSet LIGHT_ACCENTS[ACCENT_COUNT] = {
    {0xFFB7B2, 0xF7A49E, 0xFFE6E3, 0xC25A50},  // Peach (the original palette)
    {0xB3D1AE, 0xA0C39A, 0xE3EEE0, 0x4E7A51},  // Sage
    {0xC8BFEA, 0xB6AADF, 0xECE8F7, 0x6A5CA0},  // Lavender
    {0xA9CBEF, 0x94BCE6, 0xE2EEFA, 0x3B6C9E},  // Sky
    {0xF5CE8C, 0xECBF73, 0xFCEFD6, 0x94651C},  // Amber
};

constexpr AccentSet DARK_ACCENTS[ACCENT_COUNT] = {
    {0xA4524B, 0x8F463F, 0x3E2A27, 0xFFB7B2},
    {0x4E7A51, 0x436A46, 0x2A3529, 0xB3D1AE},
    {0x6A5CA0, 0x5C4F8E, 0x312C40, 0xC8BFEA},
    {0x3B6C9E, 0x325E8B, 0x26313D, 0xA9CBEF},
    {0x8A5E1A, 0x774F14, 0x3A3022, 0xF5CE8C},
};

// Dark neutrals and status colours (accent tokens are filled in from DARK_ACCENTS). Values chosen so adjacent
// surfaces stay distinct after RGB565 quantisation (>= 1 step in every channel).
constexpr std::array<uint32_t, TOKEN_COUNT> DARK_BASE = {
    0x1C1A18,  // BG
    0x262321,  // CARD
    0x3B3633,  // CARD_BORDER
    0x312D2A,  // INSET
    0x3D3834,  // PRESSED
    0x45403B,  // TRACK
    0x3B3633,  // HAIRLINE
    0x2D3A2C,  // SAGE (success tint surface)
    0x6F9A72,  // SAGE_DEEP
    0x2F2C38,  // LAVENDER (secondary button)
    0x3A3645,  // LAVENDER_PRESSED
    0x9D92C8,  // LAVENDER_DEEP
    0, 0, 0,   // PEACH, PEACH_PRESSED, PEACH_SOFT (accent)
    0xF2EEE7,  // INK
    0xABA49E,  // MUTED
    0,         // ACCENT_INK (accent)
    0x8FBF8A,  // SUCCESS
    0xE8877D,  // ERROR
};

struct State {
  std::array<uint32_t, TOKEN_COUNT> keys{};     // light values as compiled into the widgets
  std::array<uint32_t, TOKEN_COUNT> targets{};  // what each key draws as right now
  std::array<lv_color_t, TOKEN_COUNT> colors{};
  lv_color_filter_dsc_t dsc{};
  bool installed{false};
  bool remap{false};  // false = light + peach: every colour passes through
  bool dark{false};
  uint8_t accent{ACCENT_PEACH};
};

inline State &state() {
  static State s;
  return s;
}

inline uint32_t to_rgb(lv_color_t c) {
  return (static_cast<uint32_t>(c.red) << 16) | (static_cast<uint32_t>(c.green) << 8) | c.blue;
}

inline lv_color_t filter_cb(const lv_color_filter_dsc_t * /*dsc*/, lv_color_t c, lv_opa_t /*opa*/) {
  const State &s = state();
  if (!s.remap) {
    return c;
  }
  const uint32_t v = to_rgb(c);
  for (uint8_t i = 0; i < TOKEN_COUNT; i++) {
    if (s.keys[i] == v) {
      return s.colors[i];
    }
  }
  return c;
}

inline void attach(lv_obj_t *obj) {
  if (obj == nullptr) {
    return;
  }
  lv_obj_set_style_color_filter_dsc(obj, &state().dsc, 0);
  lv_obj_set_style_color_filter_opa(obj, LV_OPA_COVER, 0);
}

inline void invalidate_all() {
  lv_obj_invalidate(lv_screen_active());
  lv_obj_invalidate(lv_layer_top());
  lv_obj_invalidate(lv_layer_sys());
  lv_obj_invalidate(lv_layer_bottom());
}

// Recompute targets from the light keys plus the current dark/accent choice.
inline void rebuild() {
  State &s = state();
  s.targets = s.dark ? DARK_BASE : s.keys;
  const AccentSet &a = s.dark ? DARK_ACCENTS[s.accent] : LIGHT_ACCENTS[s.accent];
  s.targets[PEACH] = a.fill;
  s.targets[PEACH_PRESSED] = a.pressed;
  s.targets[PEACH_SOFT] = a.soft;
  s.targets[ACCENT_INK] = a.ink;
  for (uint8_t i = 0; i < TOKEN_COUNT; i++) s.colors[i] = lv_color_hex(s.targets[i]);
  s.remap = s.targets != s.keys;
}

}  // namespace detail

inline uint32_t key(Token token) { return detail::state().keys[token]; }

inline bool is_dark() { return detail::state().dark; }

// Call once at boot (after page_slide::install) with the light palette in Token order. A theme restored before
// this (select restore runs in setup) is kept and takes effect here.
inline void install(const std::array<uint32_t, TOKEN_COUNT> &light_keys) {
  auto &s = detail::state();
  s.keys = light_keys;
  detail::rebuild();
  for (uint8_t i = 0; i < TOKEN_COUNT; i++) {
    for (uint8_t j = i + 1; j < TOKEN_COUNT; j++) {
      if (s.keys[i] == s.keys[j]) {
        ESP_LOGW(detail::TAG, "Palette tokens %u and %u share 0x%06X; theme remapping can't tell them apart",
                 (unsigned) i, (unsigned) j, (unsigned) s.keys[i]);
      }
    }
  }
  lv_color_filter_dsc_init(&s.dsc, detail::filter_cb);
  detail::attach(lv_screen_active());
  detail::attach(lv_layer_top());
  detail::attach(lv_layer_sys());
  detail::attach(lv_layer_bottom());
  s.installed = true;
  ESP_LOGI(detail::TAG, "Runtime theme filter installed");
}

// Switch theme and/or accent. Safe from any Core 1 context (scripts, HA select actions); a running page slide is
// cancelled first so the compositor never blits a half-recoloured frame.
inline void apply(bool dark, uint8_t accent) {
  auto &s = detail::state();
  if (accent >= ACCENT_COUNT) {
    accent = ACCENT_PEACH;
  }
  if (s.dark == dark && s.accent == accent) {
    return;
  }
  s.dark = dark;
  s.accent = accent;
  if (!s.installed) {
    return;  // install() builds the table once the light keys are known
  }
  detail::rebuild();
  page_slide::cancel();
  detail::invalidate_all();
  ESP_LOGI(detail::TAG, "Theme: %s, accent %u", dark ? "dark" : "light", (unsigned) accent);
}


}  // namespace theme_palette

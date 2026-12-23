// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Local + Home Assistant Voice Timer & Stopwatch engine and overlay controller.
//
// Combines two timer sources in one shared list & live top-bar pill:
//   1. Voice Assist timers from ESPHome voice_assistant (HA native timers via on_timer_*).
//   2. Local timers created by touch presets / custom builder / HA API actions.
// Plus a 0.1 s stopwatch with up to 20 lap splits.
//
// In-place LVGL updates (panel_label::set_text / set_text_color / set_bg_color + lv_bar_set_value)
// keep ticks cheap; idle ticks return after two boolean checks with zero LVGL calls.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "lvgl.h"
#include "panel_label.h"
#include "theme_palette.h"

namespace clock_tools {

using esphome::millis;
using theme_palette::key;

struct Fonts {
  const lv_font_t *caption{nullptr};
  const lv_font_t *sm{nullptr};
  const lv_font_t *md{nullptr};
  const lv_font_t *lg{nullptr};
  const lv_font_t *icon{nullptr};
};

struct Ui {
  lv_obj_t *timer_btn{nullptr};
  lv_obj_t *timer_btn_icon{nullptr};
  lv_obj_t *timer_live_pill{nullptr};
  lv_obj_t *timer_live_icon{nullptr};
  lv_obj_t *timer_live_lbl{nullptr};

  lv_obj_t *tab_btn_timer{nullptr};
  lv_obj_t *tab_btn_sw{nullptr};
  lv_obj_t *timer_tab_view{nullptr};
  lv_obj_t *sw_tab_view{nullptr};

  lv_obj_t *timer_ring_card{nullptr};
  lv_obj_t *timer_ring_title{nullptr};
  lv_obj_t *timer_ring_time{nullptr};
  lv_obj_t *timer_custom_lbl{nullptr};
  lv_obj_t *timer_list{nullptr};
  lv_obj_t *timer_empty{nullptr};
  lv_obj_t *timer_notice{nullptr};

  lv_obj_t *sw_time_lbl{nullptr};
  lv_obj_t *sw_lap_cur_lbl{nullptr};
  lv_obj_t *sw_toggle_btn{nullptr};
  lv_obj_t *sw_toggle_icon{nullptr};
  lv_obj_t *sw_toggle_lbl{nullptr};
  lv_obj_t *sw_lap_btn{nullptr};
  lv_obj_t *sw_reset_btn{nullptr};
  lv_obj_t *sw_lap_list{nullptr};
  lv_obj_t *sw_lap_empty{nullptr};
};

struct Callbacks {
  std::function<void()> on_ring_start;
  std::function<void()> on_chime;
  std::function<void()> on_ring_stop;
  std::function<void()> on_state_changed;
};

struct TimerEntry {
  uint32_t uid{0};
  std::string id;
  std::string name;
  uint32_t total_s{0};
  uint32_t left_s{0};
  bool active{false};
  bool is_voice{false};
  uint32_t last_ms{0};
};

struct LapEntry {
  uint32_t num{0};
  uint32_t split_ms{0};
  uint32_t total_ms{0};
};

namespace detail {

constexpr size_t MAX_LOCAL_TIMERS = 6;
constexpr size_t MAX_VOICE_TIMERS = 6;
constexpr size_t MAX_LAPS = 20;
constexpr uint32_t CHIME_PERIOD_MS = 2800;
constexpr uint32_t RING_AUTO_STOP_MS = 60000;
constexpr uint32_t NOTICE_MS = 5000;

struct TimerRowWidgets {
  uint32_t uid{0};
  bool is_voice{false};
  lv_obj_t *row{nullptr};
  lv_obj_t *title_lbl{nullptr};
  lv_obj_t *sub_lbl{nullptr};
  lv_obj_t *time_lbl{nullptr};
  lv_obj_t *bar{nullptr};
  lv_obj_t *pause_btn{nullptr};
  lv_obj_t *pause_icon{nullptr};
};

struct State {
  bool ready{false};
  Ui ui{};
  Fonts f{};
  Callbacks cb{};

  int active_tab{0};  // 0 = Timer, 1 = Stopwatch
  uint32_t custom_s{300};
  uint32_t next_uid{1};

  std::vector<TimerEntry> voice_timers;
  std::vector<TimerEntry> local_timers;
  std::vector<TimerRowWidgets> timer_rows;
  bool timer_rows_stale{false};

  bool ringing{false};
  bool ring_was_voice{false};
  std::string ring_name;
  uint32_t ring_started_ms{0};
  uint32_t last_chime_ms{0};

  bool sw_running{false};
  uint32_t sw_start_ms{0};
  uint32_t sw_accum_ms{0};
  uint32_t sw_last_lap_total_ms{0};
  std::vector<LapEntry> laps;

  uint32_t last_ui_tick_ms{0};
  uint32_t last_pill_sec{UINT32_MAX};
  uint32_t notice_ms{0};
  bool notice_shown{false};
  bool dirty_timers_list{false};
};

inline State &st() {
  static State s;
  return s;
}

inline std::string fmt_hms(uint32_t sec) {
  char buf[24];
  const uint32_t h = sec / 3600U;
  const uint32_t m = (sec % 3600U) / 60U;
  const uint32_t s = sec % 60U;
  if (h > 0) snprintf(buf, sizeof(buf), "%u:%02u:%02u", (unsigned) h, (unsigned) m, (unsigned) s);
  else snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned) m, (unsigned) s);
  return buf;
}

inline std::string fmt_spoken_dur(uint32_t sec) {
  char buf[32];
  const uint32_t h = sec / 3600U;
  const uint32_t m = (sec % 3600U) / 60U;
  const uint32_t s = sec % 60U;
  if (h > 0) snprintf(buf, sizeof(buf), "%uh %um %us", (unsigned) h, (unsigned) m, (unsigned) s);
  else if (m > 0) snprintf(buf, sizeof(buf), "%um %us", (unsigned) m, (unsigned) s);
  else snprintf(buf, sizeof(buf), "%us", (unsigned) s);
  return buf;
}

inline std::string fmt_sw_ms(uint32_t ms) {
  char buf[24];
  const uint32_t tenths = (ms / 100U) % 10U;
  const uint32_t tot_s = ms / 1000U;
  const uint32_t h = tot_s / 3600U;
  const uint32_t m = (tot_s % 3600U) / 60U;
  const uint32_t s = tot_s % 60U;
  if (h > 0) snprintf(buf, sizeof(buf), "%u:%02u:%02u.%u", (unsigned) h, (unsigned) m, (unsigned) s, (unsigned) tenths);
  else snprintf(buf, sizeof(buf), "%02u:%02u.%u", (unsigned) m, (unsigned) s, (unsigned) tenths);
  return buf;
}

inline std::string auto_timer_name(uint32_t seconds) {
  char buf[32];
  if (seconds >= 3600U && (seconds % 3600U) == 0) {
    snprintf(buf, sizeof(buf), "%u hour timer", (unsigned) (seconds / 3600U));
  } else if (seconds >= 60U && (seconds % 60U) == 0) {
    snprintf(buf, sizeof(buf), "%u min timer", (unsigned) (seconds / 60U));
  } else {
    snprintf(buf, sizeof(buf), "%us timer", (unsigned) seconds);
  }
  return buf;
}

inline uint32_t current_sw_ms(const State &s, uint32_t now_ms) {
  return s.sw_accum_ms + (s.sw_running ? (now_ms - s.sw_start_ms) : 0U);
}

inline void hide_set(lv_obj_t *o, bool hidden) {
  if (o != nullptr) lv_obj_set_hidden(o, hidden);
}

inline lv_obj_t *box(lv_obj_t *parent) { return panel_label::box(parent); }

inline lv_obj_t *icon_btn(lv_obj_t *parent, const char *glyph, const lv_font_t *font, uint32_t bg, uint32_t fg,
                          int32_t size, lv_event_cb_t cb, uint32_t uid) {
  lv_obj_t *btn = lv_button_create(parent);
  lv_obj_set_size(btn, size, size);
  lv_obj_set_style_radius(btn, size / 2, 0);
  lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
  lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(btn, 0, 0);
  lv_obj_set_style_shadow_width(btn, 0, 0);
  lv_obj_set_style_bg_color(btn, lv_color_hex(key(theme_palette::PRESSED)), LV_STATE_PRESSED);
  lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, reinterpret_cast<void *>(static_cast<uintptr_t>(uid)));
  lv_obj_t *lbl = panel_label::label(btn, glyph, font, fg);
  lv_obj_center(lbl);
  return btn;
}

inline void rebuild_timers_ui();
inline void rebuild_laps_ui();

inline TimerEntry *find_local_by_uid(uint32_t uid) {
  for (auto &t : st().local_timers) {
    if (t.uid == uid) return &t;
  }
  return nullptr;
}

inline void notify_state_changed() {
  auto &s = st();
  if (s.cb.on_state_changed) s.cb.on_state_changed();
}

inline void update_topbar_chrome(bool overlay_open) {
  auto &s = st();
  if (!s.ready) return;

  const uint32_t now_ms = millis();
  const bool has_sw = s.sw_running || s.sw_accum_ms > 0;
  bool any_active_timer = false;
  bool any_timer = false;
  const TimerEntry *best = nullptr;

  auto consider = [&](const std::vector<TimerEntry> &vec) {
    for (const auto &t : vec) {
      any_timer = true;
      if (t.active) any_active_timer = true;
      if (best == nullptr) {
        best = &t;
      } else if (t.active != best->active) {
        if (t.active) best = &t;
      } else if (t.left_s < best->left_s) {
        best = &t;
      }
    }
  };
  consider(s.voice_timers);
  consider(s.local_timers);

  const bool highlight = s.ringing || any_active_timer || s.sw_running;
  const bool paused_only = !highlight && (any_timer || has_sw);
  panel_label::set_bg_color(s.ui.timer_btn,
                            s.ringing ? key(theme_palette::PEACH)
                                      : (highlight ? key(theme_palette::PEACH_SOFT) : key(theme_palette::CARD)));
  panel_label::set_text_color(s.ui.timer_btn_icon,
                              s.ringing ? key(theme_palette::INK)
                                        : (highlight || paused_only ? key(theme_palette::ACCENT_INK)
                                                                    : key(theme_palette::MUTED)));

  const bool show_pill = !overlay_open && (s.ringing || any_timer || has_sw);
  hide_set(s.ui.timer_live_pill, !show_pill);
  if (!show_pill) return;

  if (s.ringing) {
    panel_label::set_border_color(s.ui.timer_live_pill, key(theme_palette::ERROR));
    panel_label::set_bg_color(s.ui.timer_live_pill, key(theme_palette::PEACH_SOFT));
    panel_label::set_text(s.ui.timer_live_icon, "\uE7F7");
    panel_label::set_text_color(s.ui.timer_live_icon, key(theme_palette::ERROR));
    panel_label::set_text(s.ui.timer_live_lbl, s.ring_name.empty() ? "Time's up" : ("Time's up · " + s.ring_name));
    panel_label::set_text_color(s.ui.timer_live_lbl, key(theme_palette::INK));
  } else if (best != nullptr) {
    panel_label::set_border_color(s.ui.timer_live_pill,
                                  best->active ? key(theme_palette::PEACH) : key(theme_palette::CARD_BORDER));
    panel_label::set_bg_color(s.ui.timer_live_pill, key(theme_palette::CARD));
    panel_label::set_text(s.ui.timer_live_icon, best->is_voice ? "\uE029" : "\uE855");
    panel_label::set_text_color(s.ui.timer_live_icon,
                                best->active ? key(theme_palette::ACCENT_INK) : key(theme_palette::MUTED));
    std::string txt = fmt_hms(best->left_s);
    if (!best->name.empty() && !best->is_voice && best->name.find(" timer") == std::string::npos) {
      txt += " · " + best->name;
    } else if (best->is_voice && !best->name.empty()) {
      txt += " · " + best->name;
    }
    if (!best->active) txt += " (paused)";
    panel_label::set_text(s.ui.timer_live_lbl, txt);
    panel_label::set_text_color(s.ui.timer_live_lbl, key(theme_palette::INK));
  } else {
    const uint32_t ms = current_sw_ms(s, now_ms);
    panel_label::set_border_color(s.ui.timer_live_pill,
                                  s.sw_running ? key(theme_palette::PEACH) : key(theme_palette::CARD_BORDER));
    panel_label::set_bg_color(s.ui.timer_live_pill, key(theme_palette::CARD));
    panel_label::set_text(s.ui.timer_live_icon, "\uE425");
    panel_label::set_text_color(s.ui.timer_live_icon,
                                s.sw_running ? key(theme_palette::ACCENT_INK) : key(theme_palette::MUTED));
    std::string txt = fmt_hms(ms / 1000U);
    if (!s.sw_running) txt = "Paused · " + txt;
    panel_label::set_text(s.ui.timer_live_lbl, txt);
    panel_label::set_text_color(s.ui.timer_live_lbl, key(theme_palette::INK));
  }
}

inline void update_ring_banner() {
  auto &s = st();
  if (!s.ready) return;
  hide_set(s.ui.timer_ring_card, !s.ringing);
  if (!s.ringing) return;
  const std::string title = s.ring_name.empty() ? std::string("Time's up") : (s.ring_name + " · done");
  panel_label::set_text(s.ui.timer_ring_title, title);
  const uint32_t over_s = (millis() - s.ring_started_ms) / 1000U;
  panel_label::set_text(s.ui.timer_ring_time, "+" + fmt_hms(over_s));
}

inline void update_timer_rows_inplace() {
  auto &s = st();
  if (!s.ready || s.timer_rows_stale) return;
  auto find_entry = [&](uint32_t uid, bool is_voice) -> const TimerEntry * {
    const auto &vec = is_voice ? s.voice_timers : s.local_timers;
    for (const auto &t : vec) {
      if (t.uid == uid) return &t;
    }
    return nullptr;
  };
  for (const auto &rw : s.timer_rows) {
    const TimerEntry *t = find_entry(rw.uid, rw.is_voice);
    if (t == nullptr) continue;
    panel_label::set_text(rw.time_lbl, fmt_hms(t->left_s));
    panel_label::set_text_color(rw.time_lbl,
                                t->active ? key(theme_palette::INK) : key(theme_palette::MUTED));
    std::string sub;
    if (t->is_voice) sub = t->active ? "Voice timer · running" : "Voice timer · paused";
    else sub = (t->active ? "Running · " : "Paused · ") + fmt_hms(t->total_s);
    panel_label::set_text(rw.sub_lbl, sub);
    if (rw.bar != nullptr) {
      const int32_t pct = t->total_s > 0 ? static_cast<int32_t>(t->left_s * 1000ULL / t->total_s) : 0;
      lv_bar_set_value(rw.bar, std::clamp<int32_t>(pct, 0, 1000), LV_ANIM_OFF);
    }
    if (rw.pause_btn != nullptr && rw.pause_icon != nullptr) {
      panel_label::set_text(rw.pause_icon, t->active ? "\uE034" : "\uE037");
      panel_label::set_bg_color(rw.pause_btn,
                                t->active ? key(theme_palette::CARD) : key(theme_palette::PEACH));
      panel_label::set_text_color(rw.pause_icon,
                                  t->active ? key(theme_palette::INK) : key(theme_palette::INK));
    }
  }
}

inline void on_local_toggle_click(lv_event_t *e) {
  auto &s = st();
  if (s.timer_rows_stale) return;
  const uint32_t uid = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)));
  TimerEntry *t = find_local_by_uid(uid);
  if (t == nullptr) return;
  t->active = !t->active;
  t->last_ms = millis();
  update_timer_rows_inplace();
  update_topbar_chrome(true);
  notify_state_changed();
}

inline void on_local_plus1m_click(lv_event_t *e) {
  auto &s = st();
  if (s.timer_rows_stale) return;
  const uint32_t uid = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)));
  TimerEntry *t = find_local_by_uid(uid);
  if (t == nullptr) return;
  t->left_s = std::min<uint32_t>(86400U, t->left_s + 60U);
  t->total_s = std::max(t->total_s, t->left_s);
  update_timer_rows_inplace();
  update_topbar_chrome(true);
  notify_state_changed();
}

inline void on_local_reset_click(lv_event_t *e) {
  auto &s = st();
  if (s.timer_rows_stale) return;
  const uint32_t uid = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)));
  TimerEntry *t = find_local_by_uid(uid);
  if (t == nullptr) return;
  t->active = false;
  t->left_s = t->total_s;
  t->last_ms = millis();
  update_timer_rows_inplace();
  update_topbar_chrome(true);
  notify_state_changed();
}

inline void on_local_delete_click(lv_event_t *e) {
  auto &s = st();
  if (s.timer_rows_stale) return;
  const uint32_t uid = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)));
  auto it = std::remove_if(s.local_timers.begin(), s.local_timers.end(),
                           [uid](const TimerEntry &x) { return x.uid == uid; });
  if (it == s.local_timers.end()) return;
  s.local_timers.erase(it, s.local_timers.end());
  s.timer_rows_stale = true;
  update_topbar_chrome(true);
  notify_state_changed();
  lv_async_call([](void *) { rebuild_timers_ui(); }, nullptr);
}

inline void build_timer_row(const TimerEntry &t) {
  auto &s = st();
  lv_obj_t *row = box(s.ui.timer_list);
  lv_obj_set_size(row, lv_pct(100), 86);
  lv_obj_set_style_bg_color(row, lv_color_hex(key(theme_palette::INSET)), 0);
  lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(row, 24, 0);
  lv_obj_set_style_pad_left(row, 16, 0);
  lv_obj_set_style_pad_right(row, 14, 0);
  lv_obj_set_style_pad_top(row, 12, 0);
  lv_obj_set_style_pad_bottom(row, 10, 0);

  // Badge on left
  lv_obj_t *badge = box(row);
  lv_obj_set_size(badge, 44, 44);
  lv_obj_align(badge, LV_ALIGN_TOP_LEFT, 0, 2);
  lv_obj_set_style_radius(badge, 22, 0);
  lv_obj_set_style_bg_color(badge, lv_color_hex(t.is_voice ? key(theme_palette::LAVENDER_DEEP) : key(theme_palette::PEACH)), 0);
  lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
  lv_obj_t *bicon = panel_label::label(
      badge, t.is_voice ? "\uE029" : "\uE855", s.f.icon,
      t.is_voice ? key(theme_palette::CARD) : key(theme_palette::INK));
  lv_obj_center(bicon);

  // Title + status subtitle
  lv_obj_t *title = panel_label::label(row, t.name.empty() ? "Timer" : t.name, s.f.md, key(theme_palette::INK));
  lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_width(title, t.is_voice ? 450 : 320);
  lv_obj_set_pos(title, 58, 0);

  std::string sub_str = t.is_voice ? (t.active ? "Voice timer · running" : "Voice timer · paused")
                                   : ((t.active ? "Running · " : "Paused · ") + fmt_hms(t.total_s));
  lv_obj_t *sub = panel_label::label(row, sub_str, s.f.caption, key(theme_palette::MUTED));
  lv_obj_set_pos(sub, 58, 28);

  // Countdown readout
  lv_obj_t *t_lbl = panel_label::label(
      row, fmt_hms(t.left_s), s.f.lg,
      t.active ? key(theme_palette::INK) : key(theme_palette::MUTED));
  lv_obj_set_width(t_lbl, 150);
  lv_obj_set_style_text_align(t_lbl, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(t_lbl, LV_ALIGN_TOP_RIGHT, t.is_voice ? -4 : -196, 2);

  // Action buttons for local timers
  lv_obj_t *pause_btn = nullptr;
  lv_obj_t *pause_icon = nullptr;
  if (!t.is_voice) {
    pause_btn = icon_btn(row, t.active ? "\uE034" : "\uE037", s.f.icon,
                         t.active ? key(theme_palette::CARD) : key(theme_palette::PEACH),
                         key(theme_palette::INK), 42, on_local_toggle_click, t.uid);
    pause_icon = lv_obj_get_child(pause_btn, 0);
    lv_obj_align(pause_btn, LV_ALIGN_TOP_RIGHT, -142, 4);

    lv_obj_t *plus_btn = lv_button_create(row);
    lv_obj_set_size(plus_btn, 46, 42);
    lv_obj_set_style_radius(plus_btn, 21, 0);
    lv_obj_set_style_bg_color(plus_btn, lv_color_hex(key(theme_palette::CARD)), 0);
    lv_obj_set_style_bg_opa(plus_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(plus_btn, 0, 0);
    lv_obj_set_style_shadow_width(plus_btn, 0, 0);
    lv_obj_set_style_bg_color(plus_btn, lv_color_hex(key(theme_palette::PRESSED)), LV_STATE_PRESSED);
    lv_obj_add_event_cb(plus_btn, on_local_plus1m_click, LV_EVENT_CLICKED,
                        reinterpret_cast<void *>(static_cast<uintptr_t>(t.uid)));
    lv_obj_center(panel_label::label(plus_btn, "+1m", s.f.caption, key(theme_palette::INK)));
    lv_obj_align(plus_btn, LV_ALIGN_TOP_RIGHT, -90, 4);

    lv_obj_t *rst_btn = icon_btn(row, "\uE5D5", s.f.icon, key(theme_palette::CARD), key(theme_palette::MUTED),
                                 40, on_local_reset_click, t.uid);
    lv_obj_align(rst_btn, LV_ALIGN_TOP_RIGHT, -44, 5);

    lv_obj_t *del_btn = icon_btn(row, "\uE5CD", s.f.icon, key(theme_palette::CARD), key(theme_palette::ERROR),
                                 40, on_local_delete_click, t.uid);
    lv_obj_align(del_btn, LV_ALIGN_TOP_RIGHT, 0, 5);
  }

  // Progress bar along bottom edge
  lv_obj_t *bar = lv_bar_create(row);
  lv_obj_set_size(bar, lv_pct(100), 6);
  lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_bar_set_range(bar, 0, 1000);
  const int32_t pct = t.total_s > 0 ? static_cast<int32_t>(t.left_s * 1000ULL / t.total_s) : 0;
  lv_bar_set_value(bar, std::clamp<int32_t>(pct, 0, 1000), LV_ANIM_OFF);
  lv_obj_set_style_bg_color(bar, lv_color_hex(key(theme_palette::TRACK)), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(bar, 3, LV_PART_MAIN);
  lv_obj_set_style_bg_color(bar, lv_color_hex(t.is_voice ? key(theme_palette::LAVENDER_DEEP) : key(theme_palette::PEACH)),
                            LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_radius(bar, 3, LV_PART_INDICATOR);

  s.timer_rows.push_back({t.uid, t.is_voice, row, title, sub, t_lbl, bar, pause_btn, pause_icon});
}

inline void rebuild_timers_ui() {
  auto &s = st();
  if (!s.ready || s.ui.timer_list == nullptr) return;
  s.timer_rows_stale = false;
  s.dirty_timers_list = false;
  s.timer_rows.clear();
  lv_obj_clean(s.ui.timer_list);

  const bool empty = s.voice_timers.empty() && s.local_timers.empty();
  hide_set(s.ui.timer_empty, !empty);
  hide_set(s.ui.timer_list, empty);
  if (empty) return;

  for (const auto &t : s.voice_timers) build_timer_row(t);
  for (const auto &t : s.local_timers) build_timer_row(t);
}

inline void update_sw_chrome() {
  auto &s = st();
  if (!s.ready) return;
  const uint32_t now_ms = millis();
  const uint32_t tot_ms = current_sw_ms(s, now_ms);
  const uint32_t lap_ms = tot_ms >= s.sw_last_lap_total_ms ? (tot_ms - s.sw_last_lap_total_ms) : 0U;

  panel_label::set_text(s.ui.sw_time_lbl, fmt_sw_ms(tot_ms));
  if (s.laps.empty() && !s.sw_running && s.sw_accum_ms == 0) {
    panel_label::set_text(s.ui.sw_lap_cur_lbl, "");
  } else {
    char buf[40];
    snprintf(buf, sizeof(buf), "Lap %u  ·  %s", static_cast<unsigned>(s.laps.size() + 1),
             fmt_sw_ms(lap_ms).c_str());
    panel_label::set_text(s.ui.sw_lap_cur_lbl, buf);
  }

  panel_label::set_bg_color(s.ui.sw_toggle_btn,
                            s.sw_running ? key(theme_palette::PEACH_SOFT) : key(theme_palette::PEACH));
  panel_label::set_text(s.ui.sw_toggle_icon, s.sw_running ? "\uE034" : "\uE037");
  panel_label::set_text_color(s.ui.sw_toggle_icon,
                              s.sw_running ? key(theme_palette::ACCENT_INK) : key(theme_palette::INK));
  panel_label::set_text(s.ui.sw_toggle_lbl,
                        s.sw_running ? "Pause" : (s.sw_accum_ms > 0 ? "Resume" : "Start"));
  panel_label::set_text_color(s.ui.sw_toggle_lbl,
                              s.sw_running ? key(theme_palette::ACCENT_INK) : key(theme_palette::INK));

  const bool has_elapsed = s.sw_running || s.sw_accum_ms > 0 || !s.laps.empty();
  lv_obj_set_state(s.ui.sw_lap_btn, LV_STATE_DISABLED, !s.sw_running);
  lv_obj_set_state(s.ui.sw_reset_btn, LV_STATE_DISABLED, !has_elapsed || s.sw_running);
}

inline void rebuild_laps_ui() {
  auto &s = st();
  if (!s.ready || s.ui.sw_lap_list == nullptr) return;
  lv_obj_clean(s.ui.sw_lap_list);
  const bool empty = s.laps.empty();
  hide_set(s.ui.sw_lap_empty, !empty);
  hide_set(s.ui.sw_lap_list, empty);
  if (empty) return;

  for (const auto &lap : s.laps) {
    lv_obj_t *row = box(s.ui.sw_lap_list);
    lv_obj_set_size(row, lv_pct(100), 42);
    lv_obj_set_style_bg_color(row, lv_color_hex(key(theme_palette::INSET)), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 14, 0);
    lv_obj_set_style_pad_left(row, 16, 0);
    lv_obj_set_style_pad_right(row, 16, 0);

    char num_buf[24];
    snprintf(num_buf, sizeof(num_buf), "Lap %u", (unsigned) lap.num);
    lv_obj_t *n_lbl = panel_label::label(row, num_buf, s.f.sm, key(theme_palette::MUTED));
    lv_obj_align(n_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *sp_lbl = panel_label::label(row, "+" + fmt_sw_ms(lap.split_ms), s.f.md, key(theme_palette::INK));
    lv_obj_align(sp_lbl, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *tot_lbl = panel_label::label(row, fmt_sw_ms(lap.total_ms), s.f.sm, key(theme_palette::MUTED));
    lv_obj_align(tot_lbl, LV_ALIGN_RIGHT_MID, 0, 0);
  }
}

// Short message under the custom timer row; tick() hides it after NOTICE_MS.
inline void show_notice(const std::string &text) {
  auto &s = st();
  if (!s.ready) return;
  panel_label::set_text(s.ui.timer_notice, text);
  hide_set(s.ui.timer_notice, false);
  s.notice_ms = millis();
  s.notice_shown = true;
}

inline void hide_notice() {
  auto &s = st();
  if (!s.notice_shown) return;
  hide_set(s.ui.timer_notice, true);
  s.notice_shown = false;
}

inline void sync_custom_label() {
  auto &s = st();
  if (!s.ready) return;
  panel_label::set_text(s.ui.timer_custom_lbl, fmt_hms(s.custom_s));
}

}  // namespace detail

inline void init(const Ui &ui, const Fonts &f, Callbacks cb) {
  auto &s = detail::st();
  s.ui = ui;
  s.f = f;
  s.cb = std::move(cb);
  if (ui.timer_list != nullptr) {
    lv_obj_set_flex_flow(ui.timer_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(ui.timer_list, 10, 0);
  }
  if (ui.sw_lap_list != nullptr) {
    lv_obj_set_flex_flow(ui.sw_lap_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(ui.sw_lap_list, 6, 0);
  }
  s.ready = true;
  detail::sync_custom_label();
  detail::rebuild_timers_ui();
  detail::rebuild_laps_ui();
  detail::update_sw_chrome();
  detail::update_ring_banner();
  detail::update_topbar_chrome(false);
}

inline bool is_ringing() { return detail::st().ringing; }

inline bool has_activity() {
  const auto &s = detail::st();
  return s.ringing || !s.voice_timers.empty() || !s.local_timers.empty() || s.sw_running || s.sw_accum_ms > 0;
}

inline int preferred_tab() {
  const auto &s = detail::st();
  const bool has_timers = s.ringing || !s.voice_timers.empty() || !s.local_timers.empty();
  if (!has_timers && (s.sw_running || s.sw_accum_ms > 0)) return 1;
  return 0;
}

inline void set_tab(int tab) {
  auto &s = detail::st();
  s.active_tab = tab == 1 ? 1 : 0;
  if (!s.ready) return;
  lv_obj_set_state(s.ui.tab_btn_timer, LV_STATE_CHECKED, s.active_tab == 0);
  lv_obj_set_state(s.ui.tab_btn_sw, LV_STATE_CHECKED, s.active_tab == 1);
  detail::hide_set(s.ui.timer_tab_view, s.active_tab != 0);
  detail::hide_set(s.ui.sw_tab_view, s.active_tab != 1);
  if (s.active_tab == 0) {
    if (s.dirty_timers_list) detail::rebuild_timers_ui();
    else detail::update_timer_rows_inplace();
  } else {
    detail::update_sw_chrome();
  }
}

inline void set_overlay_open(bool open) {
  auto &s = detail::st();
  if (!s.ready) return;
  if (!open) detail::hide_notice();
  if (open) {
    detail::update_ring_banner();
    detail::sync_custom_label();
    if (s.active_tab == 0) {
      if (s.dirty_timers_list) detail::rebuild_timers_ui();
      else detail::update_timer_rows_inplace();
    } else {
      detail::update_sw_chrome();
    }
  }
  detail::update_topbar_chrome(open);
}

inline void trigger_ring(const std::string &name, bool was_voice) {
  auto &s = detail::st();
  const uint32_t now_ms = millis();
  s.ringing = true;
  s.ring_was_voice = was_voice;
  s.ring_name = name;
  s.ring_started_ms = now_ms;
  s.last_chime_ms = now_ms;
  s.active_tab = 0;
  if (s.ready) {
    set_tab(0);
    detail::update_ring_banner();
    detail::update_topbar_chrome(true);
  }
  if (s.cb.on_ring_start) s.cb.on_ring_start();
  detail::notify_state_changed();
}

inline void dismiss_ring() {
  auto &s = detail::st();
  if (!s.ringing) return;
  s.ringing = false;
  s.ring_name.clear();
  if (s.ready) {
    detail::update_ring_banner();
    detail::update_topbar_chrome(false);
  }
  if (s.cb.on_ring_stop) s.cb.on_ring_stop();
  detail::notify_state_changed();
}

// Refuses a new timer once MAX_LOCAL_TIMERS exist (never drops a running one). A snooze is always kept: it
// replaces a timer that has just rung.
inline void start_local_timer(uint32_t seconds, const std::string &name = "", bool overlay_open = false,
                              bool snooze = false) {
  auto &s = detail::st();
  const uint32_t dur = std::clamp<uint32_t>(seconds, 1U, 86400U);
  if (!snooze && s.local_timers.size() >= detail::MAX_LOCAL_TIMERS) {
    ESP_LOGW("clock_tools", "Timer not started: %u timers already exist", (unsigned) s.local_timers.size());
    if (overlay_open) {
      detail::show_notice("You already have " + std::to_string(s.local_timers.size()) +
                          " timers. Delete one to start another.");
    }
    return;
  }
  detail::hide_notice();
  TimerEntry entry;
  entry.uid = s.next_uid++;
  entry.name = name.empty() ? detail::auto_timer_name(dur) : name;
  entry.total_s = dur;
  entry.left_s = dur;
  entry.active = true;
  entry.is_voice = false;
  entry.last_ms = millis();
  s.local_timers.push_back(std::move(entry));
  s.dirty_timers_list = true;
  if (s.ready) {
    if (overlay_open && s.active_tab == 0) detail::rebuild_timers_ui();
    detail::update_topbar_chrome(overlay_open);
  }
  detail::notify_state_changed();
}

inline void snooze_ring(uint32_t extra_s = 60, bool overlay_open = true) {
  auto &s = detail::st();
  std::string label = s.ring_name;
  dismiss_ring();
  start_local_timer(extra_s, label.empty() ? "Snoozed timer" : label, overlay_open, true);
}

inline void custom_step(int delta_s) {
  auto &s = detail::st();
  const int32_t next = static_cast<int32_t>(s.custom_s) + delta_s;
  s.custom_s = static_cast<uint32_t>(std::clamp<int32_t>(next, 10, 35999));
  detail::sync_custom_label();
}

inline void start_custom_timer(bool overlay_open = true) {
  start_local_timer(detail::st().custom_s, "", overlay_open);
}

// ---- Voice Assist timer hooks ----

inline void on_voice_timer_started(const std::string &id, const std::string &name, uint32_t total_s,
                                   uint32_t left_s, bool active, bool overlay_open = false) {
  auto &s = detail::st();
  for (auto &t : s.voice_timers) {
    if (t.id == id) {
      t.name = name.empty() ? detail::auto_timer_name(total_s) : name;
      t.total_s = total_s;
      t.left_s = left_s;
      t.active = active;
      s.dirty_timers_list = true;
      if (s.ready) {
        if (overlay_open && s.active_tab == 0) detail::rebuild_timers_ui();
        detail::update_topbar_chrome(overlay_open);
      }
      return;
    }
  }
  if (s.voice_timers.size() >= detail::MAX_VOICE_TIMERS) {
    s.voice_timers.erase(s.voice_timers.begin());
  }
  TimerEntry entry;
  entry.uid = s.next_uid++;
  entry.id = id;
  entry.name = name.empty() ? detail::auto_timer_name(total_s) : name;
  entry.total_s = total_s;
  entry.left_s = left_s;
  entry.active = active;
  entry.is_voice = true;
  entry.last_ms = millis();
  s.voice_timers.push_back(std::move(entry));
  s.dirty_timers_list = true;
  if (s.ready) {
    if (overlay_open && s.active_tab == 0) detail::rebuild_timers_ui();
    detail::update_topbar_chrome(overlay_open);
  }
}

inline void on_voice_timer_updated(const std::string &id, const std::string &name, uint32_t total_s,
                                   uint32_t left_s, bool active, bool overlay_open = false) {
  on_voice_timer_started(id, name, total_s, left_s, active, overlay_open);
}

inline void on_voice_timer_cancelled(const std::string &id, bool overlay_open = false) {
  auto &s = detail::st();
  auto it = std::remove_if(s.voice_timers.begin(), s.voice_timers.end(),
                           [&id](const TimerEntry &t) { return t.id == id; });
  if (it == s.voice_timers.end()) return;
  s.voice_timers.erase(it, s.voice_timers.end());
  s.dirty_timers_list = true;
  if (s.ready) {
    if (overlay_open && s.active_tab == 0) detail::rebuild_timers_ui();
    detail::update_topbar_chrome(overlay_open);
  }
}

inline void on_voice_timer_finished(const std::string &id, const std::string &name) {
  on_voice_timer_cancelled(id, false);
  trigger_ring(name.empty() ? std::string("Voice timer") : name, true);
}

template <typename Vec>
inline void on_voice_timer_tick(const Vec &timers, bool overlay_open = false) {
  auto &s = detail::st();
  bool list_changed = timers.size() != s.voice_timers.size();
  if (!list_changed) {
    for (size_t i = 0; i < timers.size(); i++) {
      if (s.voice_timers[i].id != timers[i].id) {
        list_changed = true;
        break;
      }
    }
  }
  if (list_changed) {
    s.voice_timers.clear();
    for (size_t i = 0; i < timers.size() && i < detail::MAX_VOICE_TIMERS; i++) {
      const auto &vt = timers[i];
      TimerEntry e;
      e.uid = s.next_uid++;
      e.id = vt.id;
      e.name = vt.name.empty() ? detail::auto_timer_name(vt.total_seconds) : vt.name;
      e.total_s = vt.total_seconds;
      e.left_s = vt.seconds_left;
      e.active = vt.is_active;
      e.is_voice = true;
      e.last_ms = millis();
      s.voice_timers.push_back(std::move(e));
    }
    s.dirty_timers_list = true;
    if (s.ready && overlay_open && s.active_tab == 0) detail::rebuild_timers_ui();
  } else {
    for (size_t i = 0; i < timers.size(); i++) {
      s.voice_timers[i].total_s = timers[i].total_seconds;
      s.voice_timers[i].left_s = timers[i].seconds_left;
      s.voice_timers[i].active = timers[i].is_active;
      if (!timers[i].name.empty()) s.voice_timers[i].name = timers[i].name;
    }
    if (s.ready && overlay_open && s.active_tab == 0) detail::update_timer_rows_inplace();
  }
  if (s.ready && !overlay_open) detail::update_topbar_chrome(false);
}

// ---- Stopwatch controls ----

inline void sw_start(bool overlay_open = false) {
  auto &s = detail::st();
  if (s.sw_running) return;
  s.sw_running = true;
  s.sw_start_ms = millis();
  if (s.ready) {
    detail::update_sw_chrome();
    detail::update_topbar_chrome(overlay_open);
  }
  detail::notify_state_changed();
}

inline void sw_pause(bool overlay_open = false) {
  auto &s = detail::st();
  if (!s.sw_running) return;
  const uint32_t now_ms = millis();
  s.sw_accum_ms += now_ms - s.sw_start_ms;
  s.sw_running = false;
  if (s.ready) {
    detail::update_sw_chrome();
    detail::update_topbar_chrome(overlay_open);
  }
  detail::notify_state_changed();
}

inline void sw_toggle(bool overlay_open = false) {
  if (detail::st().sw_running) sw_pause(overlay_open);
  else sw_start(overlay_open);
}

inline void sw_lap(bool overlay_open = false) {
  auto &s = detail::st();
  if (!s.sw_running) return;
  const uint32_t now_ms = millis();
  const uint32_t total_ms = detail::current_sw_ms(s, now_ms);
  const uint32_t split_ms = total_ms >= s.sw_last_lap_total_ms ? (total_ms - s.sw_last_lap_total_ms) : total_ms;
  s.sw_last_lap_total_ms = total_ms;
  const uint32_t next_num = s.laps.empty() ? 1U : (s.laps.front().num + 1U);
  s.laps.insert(s.laps.begin(), {next_num, split_ms, total_ms});
  if (s.laps.size() > detail::MAX_LAPS) s.laps.pop_back();
  if (s.ready) {
    detail::rebuild_laps_ui();
    detail::update_sw_chrome();
    detail::update_topbar_chrome(overlay_open);
  }
  detail::notify_state_changed();
}

inline void sw_reset(bool overlay_open = false) {
  auto &s = detail::st();
  if (s.sw_running) return;
  s.sw_accum_ms = 0;
  s.sw_last_lap_total_ms = 0;
  s.laps.clear();
  if (s.ready) {
    detail::rebuild_laps_ui();
    detail::update_sw_chrome();
    detail::update_topbar_chrome(overlay_open);
  }
  detail::notify_state_changed();
}

// ---- 100 ms periodic engine ----

inline void tick(bool overlay_open, bool voice_busy) {
  if (!has_activity() && !overlay_open) return;
  auto &s = detail::st();
  const uint32_t now_ms = millis();
  if (s.notice_shown && now_ms - s.notice_ms >= detail::NOTICE_MS) detail::hide_notice();

  // 1. Advance local timers on 1 s ticks
  bool local_changed = false;
  std::string done_name;
  for (auto it = s.local_timers.begin(); it != s.local_timers.end();) {
    if (!it->active) {
      ++it;
      continue;
    }
    const uint32_t elapsed_s = (now_ms - it->last_ms) / 1000U;
    if (elapsed_s == 0) {
      ++it;
      continue;
    }
    it->last_ms += elapsed_s * 1000U;
    local_changed = true;
    if (elapsed_s >= it->left_s) {
      done_name = it->name;
      it = s.local_timers.erase(it);
      s.dirty_timers_list = true;
      break;  // ring one completion cleanly per tick
    }
    it->left_s -= elapsed_s;
    ++it;
  }

  if (!done_name.empty()) {
    trigger_ring(done_name, false);
    if (s.ready && overlay_open && s.active_tab == 0) detail::rebuild_timers_ui();
    return;
  }

  // 2. Ringing chime repeat & auto-stop
  if (s.ringing) {
    if (now_ms - s.ring_started_ms >= detail::RING_AUTO_STOP_MS) {
      dismiss_ring();
      return;
    }
    if (!voice_busy && (now_ms - s.last_chime_ms >= detail::CHIME_PERIOD_MS)) {
      s.last_chime_ms = now_ms;
      if (s.cb.on_chime) s.cb.on_chime();
    }
  }

  // 3. UI updates
  if (overlay_open) {
    if (s.active_tab == 1 && s.sw_running) {
      detail::update_sw_chrome();
    } else if (s.active_tab == 0) {
      if (s.dirty_timers_list) detail::rebuild_timers_ui();
      else if (local_changed) detail::update_timer_rows_inplace();
      if (s.ringing) detail::update_ring_banner();
    }
  } else {
    const uint32_t sec_bucket = now_ms / 1000U;
    if (local_changed || sec_bucket != s.last_pill_sec) {
      s.last_pill_sec = sec_bucket;
      detail::update_topbar_chrome(false);
    }
  }
}

// ---- HA Assist text_sensor formatters ----

inline std::string timers_summary() {
  const auto &s = detail::st();
  if (s.ringing) {
    return "Ringing: " + (s.ring_name.empty() ? std::string("Timer") : s.ring_name);
  }
  const size_t n = s.voice_timers.size() + s.local_timers.size();
  if (n == 0) return "Idle";
  const TimerEntry *next = nullptr;
  auto pick = [&](const std::vector<TimerEntry> &vec) {
    for (const auto &t : vec) {
      if (next == nullptr || (t.active && !next->active) || (t.active == next->active && t.left_s < next->left_s)) {
        next = &t;
      }
    }
  };
  pick(s.voice_timers);
  pick(s.local_timers);
  if (next == nullptr) return "Idle";
  if (n == 1) {
    std::string nm = next->name.empty() ? std::string("Timer") : next->name;
    return nm + ": " + detail::fmt_spoken_dur(next->left_s) + (next->active ? "" : " (paused)");
  }
  return std::to_string(n) + " active · next " + detail::fmt_spoken_dur(next->left_s);
}

inline std::string stopwatch_summary() {
  const auto &s = detail::st();
  const uint32_t tot_ms = detail::current_sw_ms(s, millis());
  if (!s.sw_running && tot_ms == 0) return "Idle";
  std::string out = s.sw_running ? "Running: " : "Paused: ";
  out += detail::fmt_spoken_dur(tot_ms / 1000U);
  if (!s.laps.empty()) {
    out += " (" + std::to_string(s.laps.size()) + (s.laps.size() == 1 ? " lap)" : " laps)");
  }
  return out;
}

}  // namespace clock_tools

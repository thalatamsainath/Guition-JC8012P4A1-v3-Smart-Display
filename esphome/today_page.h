// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Today page: renders the companion's /api/today JSON (weather now / hourly / week, at-a-glance lines, calendar,
// to-do, Home Assistant notifications) into the containers declared in packages/page_0_today.yaml.
//
// Lists are rebuilt from the JSON on each refresh (a few dozen small objects). Ticking a to-do item or dismissing a
// notification updates the page at once and calls back into YAML, which asks Home Assistant to do it and refetches.
// Colours are light-palette tokens; the runtime theme filter recolours them for dark mode at draw time.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "esphome/components/json/json_util.h"
#include "esphome/core/helpers.h"
#include "lvgl.h"
#include "panel_label.h"
#include "theme_palette.h"
#include "weather_icons.h"

namespace today_page {

using theme_palette::key;

struct Fonts {
  const lv_font_t *caption, *sm, *md, *icon;  // icon: Material Icons (25 px)
  const lv_font_t *wx, *drop;                 // Material Symbols weather glyphs; caption-sized rain drop
};
struct Ui {
  lv_obj_t *hourly, *line, *week;
  lv_obj_t *wx_icon, *wx_temp, *wx_cond, *wx_sub, *wx_note;
  lv_obj_t *gl_row[3], *gl_icon[3], *gl_title[3], *gl_sub[3];
  lv_obj_t *cal_list, *cal_empty, *cal_next, *cal_more;
  lv_obj_t *todo_list, *todo_empty, *todo_more;
  lv_obj_t *cal_pop_body, *todo_pop_body, *todo_pop_count;
  lv_obj_t *notif_row;
};
using TodoCb = std::function<void(const std::string &entity, const std::string &uid, bool done)>;
using DismissCb = std::function<void(const std::string &notification_id)>;

struct Hour {
  std::string time, key;
  float rain_mm;
  int temp;
};
struct Day {
  std::string name, key;
  int lo, hi;
};
struct Event {
  std::string start, end, title, where, group, rel;
  int cal;
  bool today;
};
struct Todo {
  std::string entity, uid, title, due;
  bool done;
};
struct Note {
  std::string id, title, sub;
  bool warn;
};

namespace detail {

struct State {
  bool ready{false};
  Ui ui{};
  Fonts f{};
  uint32_t applied_hash{0};
  size_t applied_size{0};
  bool has_wx_hourly{false}, has_wx_week{false}, has_cal{false}, has_todo{false}, has_notes{false};
  uint32_t wx_hourly_hash{0}, wx_week_hash{0}, cal_hash{0}, todo_hash{0}, notes_hash{0};
  std::string pending_body;
  bool has_pending{false};
  TodoCb on_todo;
  DismissCb on_dismiss;
  std::vector<lv_point_precise_t> pts;  // lv_line keeps a pointer to its points
  std::vector<Event> events;
  std::vector<Todo> todos;
  std::vector<Note> notes;
  // Set when a click has queued a rebuild: until it runs, the old rows (and their index user_data) are stale,
  // so further taps on them are ignored rather than acting on whichever item has shifted into that slot.
  bool todo_stale{false};
  bool notes_stale{false};
};
inline State &st() {
  static State s;
  return s;
}

inline lv_obj_t *label(lv_obj_t *parent, const std::string &text, const lv_font_t *font, uint32_t colour) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, text.c_str());
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
  return l;
}
// Single-line label that ends in "…" instead of wrapping.
inline lv_obj_t *line_label(lv_obj_t *parent, const std::string &text, const lv_font_t *font, uint32_t colour) {
  lv_obj_t *l = label(parent, text, font, colour);
  lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_height(l, lv_font_get_line_height(font));
  return l;
}
inline lv_obj_t *box(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}
inline lv_obj_t *flex(lv_obj_t *parent, lv_flex_flow_t flow, int gap, lv_flex_align_t cross = LV_FLEX_ALIGN_START) {
  lv_obj_t *o = box(parent);
  lv_obj_set_flex_flow(o, flow);
  lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, cross, cross);
  if (flow == LV_FLEX_FLOW_ROW) lv_obj_set_style_pad_column(o, gap, 0);
  else lv_obj_set_style_pad_row(o, gap, 0);
  return o;
}
inline lv_obj_t *fill(lv_obj_t *o, uint32_t colour, int radius) {
  lv_obj_set_style_bg_color(o, lv_color_hex(colour), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(o, radius, 0);
  return o;
}
inline uint32_t wx_colour(weather_icons::Tone tone) {
  if (tone == weather_icons::Tone::WET) return key(theme_palette::LAVENDER_DEEP);
  if (tone == weather_icons::Tone::SUNNY) return key(theme_palette::ACCENT_INK);
  return key(theme_palette::MUTED);
}
inline uint32_t cal_colour(int idx) {
  return idx == 1 ? key(theme_palette::SAGE_DEEP) : (idx == 2 ? key(theme_palette::LAVENDER_DEEP) : key(theme_palette::PEACH));
}
inline void clean_except(lv_obj_t *parent, lv_obj_t *keep) {
  for (int i = static_cast<int>(lv_obj_get_child_count(parent)) - 1; i >= 0; i--) {
    lv_obj_t *child = lv_obj_get_child(parent, i);
    if (child != keep) lv_obj_delete(child);
  }
}

inline void mix_bytes(uint32_t &h, const void *data, size_t n) {
  const auto *p = static_cast<const uint8_t *>(data);
  for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
}
inline void mix_str(uint32_t &h, const std::string &v) {
  const uint32_t len = static_cast<uint32_t>(v.size());
  mix_bytes(h, &len, sizeof(len));
  if (len) mix_bytes(h, v.data(), len);
}
template <typename T> inline void mix_val(uint32_t &h, const T &v) { mix_bytes(h, &v, sizeof(v)); }

inline uint32_t hash_hours(const std::vector<Hour> &h) {
  uint32_t acc = 2166136261u;
  for (const auto &x : h) {
    mix_str(acc, x.time);
    mix_str(acc, x.key);
    mix_val(acc, x.rain_mm);
    mix_val(acc, x.temp);
  }
  return acc;
}
inline uint32_t hash_days(const std::vector<Day> &d) {
  uint32_t acc = 2166136261u;
  for (const auto &x : d) {
    mix_str(acc, x.name);
    mix_str(acc, x.key);
    mix_val(acc, x.lo);
    mix_val(acc, x.hi);
  }
  return acc;
}
inline uint32_t hash_events(const std::vector<Event> &ev, const char *next, const char *more) {
  uint32_t acc = 2166136261u;
  mix_str(acc, next != nullptr ? std::string(next) : std::string());
  mix_str(acc, more != nullptr ? std::string(more) : std::string());
  for (const auto &e : ev) {
    mix_str(acc, e.start);
    mix_str(acc, e.end);
    mix_str(acc, e.title);
    mix_str(acc, e.where);
    mix_str(acc, e.group);
    mix_str(acc, e.rel);
    mix_val(acc, e.cal);
    mix_val(acc, e.today);
  }
  return acc;
}
inline uint32_t hash_todos(const std::vector<Todo> &todos) {
  uint32_t acc = 2166136261u;
  for (const auto &t : todos) {
    mix_str(acc, t.entity);
    mix_str(acc, t.uid);
    mix_str(acc, t.title);
    mix_str(acc, t.due);
    mix_val(acc, t.done);
  }
  return acc;
}
inline uint32_t hash_notes(const std::vector<Note> &notes) {
  uint32_t acc = 2166136261u;
  for (const auto &n : notes) {
    mix_str(acc, n.id);
    mix_str(acc, n.title);
    mix_str(acc, n.sub);
    mix_val(acc, n.warn);
  }
  return acc;
}

// ---------------------------------------------------------------- weather

inline void build_hourly(const std::vector<Hour> &h) {
  auto &s = st();
  lv_obj_t *parent = s.ui.hourly;
  clean_except(parent, s.ui.line);
  const int n = static_cast<int>(h.size());
  if (n == 0) {
    lv_obj_add_flag(s.ui.line, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_remove_flag(s.ui.line, LV_OBJ_FLAG_HIDDEN);
  lv_obj_update_layout(parent);
  const int w = lv_obj_get_content_width(parent);
  const int H = lv_obj_get_content_height(parent);
  if (w <= 0 || H <= 136) {
    lv_obj_add_flag(s.ui.line, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  const int col = std::max(1, w / n);
  int tmin = h[0].temp, tmax = h[0].temp;
  for (auto &x : h) {
    tmin = std::min(tmin, x.temp);
    tmax = std::max(tmax, x.temp);
  }
  const int top = 128, bottom = H - 8;  // dot band, leaving room above each dot for its value
  auto dot_y = [&](int t) { return tmax == tmin ? (top + bottom) / 2 : top + (tmax - t) * (bottom - top) / (tmax - tmin); };

  s.pts.assign(n, {});
  for (int i = 0; i < n; i++)
    s.pts[i] = {static_cast<lv_value_precise_t>(col * i + col / 2), static_cast<lv_value_precise_t>(dot_y(h[i].temp))};
  lv_obj_set_pos(s.ui.line, 0, 0);
  lv_line_set_points(s.ui.line, s.pts.data(), n);
  lv_obj_set_style_line_width(s.ui.line, 3, 0);
  lv_obj_set_style_line_color(s.ui.line, lv_color_hex(key(theme_palette::PEACH)), 0);
  lv_obj_set_style_line_rounded(s.ui.line, true, 0);

  char buf[16];
  for (int i = 0; i < n; i++) {
    const int x = col * i, y = dot_y(h[i].temp);
    lv_obj_t *t = label(parent, h[i].time, s.f.sm, i == 0 ? key(theme_palette::INK) : key(theme_palette::MUTED));
    lv_obj_set_width(t, col);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(t, x, 0);

    const auto &condition = weather_icons::lookup(h[i].key);
    lv_obj_t *ic = label(parent, condition.glyph, s.f.wx, wx_colour(condition.tone));
    lv_obj_set_width(ic, col);
    lv_obj_set_style_text_align(ic, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(ic, x, 30);

    // Rain amount: drop + millimetres, tinted once it is enough to notice.
    const uint32_t rc = h[i].rain_mm >= 0.2f ? key(theme_palette::LAVENDER_DEEP) : key(theme_palette::MUTED);
    lv_obj_t *row = flex(parent, LV_FLEX_FLOW_ROW, 2, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_size(row, col, 26);
    lv_obj_set_pos(row, x, 64);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    label(row, "\uE798", s.f.drop, rc);
    if (h[i].rain_mm < 0.05f) snprintf(buf, sizeof(buf), "0 mm");
    else snprintf(buf, sizeof(buf), "%.1f mm", h[i].rain_mm);
    label(row, buf, s.f.caption, rc);

    snprintf(buf, sizeof(buf), "%d°", h[i].temp);
    lv_obj_t *v = label(parent, buf, s.f.sm, key(theme_palette::INK));
    lv_obj_set_width(v, col);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(v, x, y - 32);

    lv_obj_t *dot = fill(box(parent), key(theme_palette::CARD), LV_RADIUS_CIRCLE);
    lv_obj_set_size(dot, 14, 14);
    lv_obj_set_pos(dot, x + col / 2 - 7, y - 7);
    lv_obj_set_style_border_color(dot, lv_color_hex(key(theme_palette::PEACH)), 0);
    lv_obj_set_style_border_width(dot, 3, 0);
  }
}

// One row per day: name, icon, low, a range bar placed on the week's overall min..max, high.
inline void build_week(const std::vector<Day> &d) {
  auto &s = st();
  lv_obj_t *parent = s.ui.week;
  lv_obj_clean(parent);
  const int n = static_cast<int>(d.size());
  if (n == 0) return;
  lv_obj_update_layout(parent);
  const int w = lv_obj_get_content_width(parent);
  if (w <= 0) return;
  const int row_h = lv_obj_get_content_height(parent) / std::max(n, 5);
  int gmin = d[0].lo, gmax = d[0].hi;
  for (auto &x : d) {
    gmin = std::min(gmin, std::min(x.lo, x.hi));
    gmax = std::max(gmax, std::max(x.lo, x.hi));
  }
  const int span = std::max(1, gmax - gmin);
  const int bar_x = 200, bar_w = std::max(8, w - bar_x - 64);
  char buf[16];
  for (int i = 0; i < n; i++) {
    lv_obj_t *row = box(parent);
    lv_obj_set_size(row, w, row_h);
    lv_obj_set_pos(row, 0, i * row_h);

    lv_obj_align(label(row, d[i].name, s.f.sm, key(theme_palette::INK)), LV_ALIGN_LEFT_MID, 0, 0);
    const auto &condition = weather_icons::lookup(d[i].key);
    lv_obj_align(label(row, condition.glyph, s.f.wx, wx_colour(condition.tone)), LV_ALIGN_LEFT_MID, 82, 0);

    snprintf(buf, sizeof(buf), "%d°", d[i].lo);
    lv_obj_t *lo = label(row, buf, s.f.sm, key(theme_palette::MUTED));
    lv_obj_set_width(lo, 48);
    lv_obj_set_style_text_align(lo, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(lo, LV_ALIGN_LEFT_MID, bar_x - 60, 0);

    lv_obj_t *track = fill(box(row), key(theme_palette::INSET), 4);
    lv_obj_set_size(track, bar_w, 8);
    lv_obj_align(track, LV_ALIGN_LEFT_MID, bar_x, 0);
    const int lo_v = std::min(d[i].lo, d[i].hi);
    const int hi_v = std::max(d[i].lo, d[i].hi);
    const int bw = std::clamp((hi_v - lo_v) * bar_w / span, 8, bar_w);
    const int bx = std::clamp((lo_v - gmin) * bar_w / span, 0, bar_w - bw);
    lv_obj_t *bar = fill(box(track), key(theme_palette::PEACH), 4);
    lv_obj_set_size(bar, bw, 8);
    lv_obj_set_pos(bar, bx, 0);

    snprintf(buf, sizeof(buf), "%d°", d[i].hi);
    lv_obj_t *hi = label(row, buf, s.f.sm, key(theme_palette::INK));
    lv_obj_set_width(hi, 48);
    lv_obj_set_style_text_align(hi, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(hi, LV_ALIGN_RIGHT_MID, 0, 0);
  }
}

// ---------------------------------------------------------------- calendar

inline void render_calendar() {
  auto &s = st();
  // Compact card: today's next three events.
  lv_obj_clean(s.ui.cal_list);
  int shown = 0;
  for (auto &e : s.events) {
    if (!e.today || shown >= 3) continue;
    shown++;
    lv_obj_t *row = flex(s.ui.cal_list, LV_FLEX_FLOW_ROW, 12, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_size(fill(box(row), cal_colour(e.cal), 3), 5, 40);
    lv_obj_t *col = flex(row, LV_FLEX_FLOW_COLUMN, 0);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    const std::string when = e.rel.empty() ? e.start : e.start + "  ·  " + e.rel;
    label(col, when, s.f.caption, e.rel.empty() ? key(theme_palette::MUTED) : key(theme_palette::ACCENT_INK));
    lv_obj_set_width(line_label(col, e.title, s.f.sm, key(theme_palette::INK)), lv_pct(100));
  }
  lv_obj_set_flag(s.ui.cal_list, LV_OBJ_FLAG_HIDDEN, shown == 0);
  lv_obj_set_flag(s.ui.cal_empty, LV_OBJ_FLAG_HIDDEN, shown != 0);

  // Pop-up: everything in the next week, grouped by day.
  lv_obj_clean(s.ui.cal_pop_body);
  std::string group;
  for (auto &e : s.events) {
    if (e.group != group) {
      group = e.group;
      lv_obj_t *g = label(s.ui.cal_pop_body, group, s.f.caption, key(theme_palette::MUTED));
      lv_obj_set_style_pad_top(g, 8, 0);
    }
    lv_obj_t *row = flex(s.ui.cal_pop_body, LV_FLEX_FLOW_ROW, 16, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_size(row, lv_pct(100), 58);
    lv_obj_set_width(label(row, e.start, s.f.sm, key(theme_palette::MUTED)), 72);
    lv_obj_set_size(fill(box(row), cal_colour(e.cal), 3), 5, 38);
    lv_obj_t *col = flex(row, LV_FLEX_FLOW_COLUMN, 0);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_width(line_label(col, e.title, s.f.md, key(theme_palette::INK)), lv_pct(100));
    std::string sub = e.end.empty() ? "" : e.start + " – " + e.end;
    if (!e.where.empty()) sub += (sub.empty() ? "" : "  ·  ") + e.where;
    if (!sub.empty()) lv_obj_set_width(line_label(col, sub, s.f.caption, key(theme_palette::MUTED)), lv_pct(100));
    if (!e.rel.empty()) label(row, e.rel, s.f.caption, key(theme_palette::ACCENT_INK));
  }
  if (s.events.empty()) label(s.ui.cal_pop_body, "Nothing in the next week", s.f.sm, key(theme_palette::MUTED));
}

// ---------------------------------------------------------------- to-do

inline void render_todo();

inline void on_todo_click(lv_event_t *e) {
  auto &s = st();
  const size_t i = reinterpret_cast<uintptr_t>(lv_event_get_user_data(e));
  if (s.todo_stale || i >= s.todos.size()) return;
  Todo &t = s.todos[i];
  s.applied_size = 0;
  s.has_todo = false;
  t.done = !t.done;
  if (s.on_todo) s.on_todo(t.entity, t.uid, t.done);
  // Rebuild after this event returns: the clicked row is one of the objects being replaced.
  s.todo_stale = true;
  lv_async_call([](void *) { render_todo(); }, nullptr);
}

inline void todo_row(lv_obj_t *parent, size_t idx, int height, const lv_font_t *font, bool clickable) {
  auto &s = st();
  const Todo &t = s.todos[idx];
  lv_obj_t *row = flex(parent, LV_FLEX_FLOW_ROW, clickable ? 16 : 12, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_size(row, lv_pct(100), height);
  if (clickable) {
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(row, 16, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(key(theme_palette::PRESSED)), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(row, on_todo_click, LV_EVENT_CLICKED, reinterpret_cast<void *>(static_cast<uintptr_t>(idx)));
  }
  label(row, t.done ? "\uE834" : "\uE835", s.f.icon, t.done ? key(theme_palette::MUTED) : key(theme_palette::ACCENT_INK));
  lv_obj_t *txt = line_label(row, t.title, font, t.done ? key(theme_palette::MUTED) : key(theme_palette::INK));
  lv_obj_set_flex_grow(txt, 1);
  if (t.done) lv_obj_set_style_text_decor(txt, LV_TEXT_DECOR_STRIKETHROUGH, 0);
  if (!t.due.empty() && !t.done)
    label(row, t.due, s.f.caption, (t.due == "Today" || t.due == "Overdue") ? key(theme_palette::ACCENT_INK) : key(theme_palette::MUTED));
}

inline void render_todo() {
  auto &s = st();
  s.todo_stale = false;
  int open = 0, done = 0;
  for (auto &t : s.todos) (t.done ? done : open)++;

  lv_obj_clean(s.ui.todo_list);
  int shown = 0;
  for (size_t i = 0; i < s.todos.size() && shown < 3; i++) {
    if (s.todos[i].done) continue;
    todo_row(s.ui.todo_list, i, 48, s.f.sm, false);
    shown++;
  }
  lv_obj_set_flag(s.ui.todo_list, LV_OBJ_FLAG_HIDDEN, shown == 0);
  lv_obj_set_flag(s.ui.todo_empty, LV_OBJ_FLAG_HIDDEN, shown != 0);
  std::string more;
  if (open > shown) more = std::to_string(open - shown) + " more";
  if (done > 0) more += (more.empty() ? "" : "  ·  ") + std::to_string(done) + " done";
  lv_label_set_text(s.ui.todo_more, more.c_str());

  lv_label_set_text(s.ui.todo_pop_count, open > 0 ? (std::to_string(open) + " left").c_str() : "All done");
  lv_obj_clean(s.ui.todo_pop_body);
  for (size_t i = 0; i < s.todos.size(); i++)
    if (!s.todos[i].done) todo_row(s.ui.todo_pop_body, i, 58, s.f.md, true);
  if (done > 0) {
    lv_obj_t *h = label(s.ui.todo_pop_body, "Completed", s.f.caption, key(theme_palette::MUTED));
    lv_obj_set_style_pad_top(h, 10, 0);
    for (size_t i = 0; i < s.todos.size(); i++)
      if (s.todos[i].done) todo_row(s.ui.todo_pop_body, i, 58, s.f.md, true);
  }
  if (s.todos.empty()) label(s.ui.todo_pop_body, "Your list is empty", s.f.sm, key(theme_palette::MUTED));
}

// ---------------------------------------------------------------- notifications

inline void render_notes();

inline void on_dismiss_click(lv_event_t *e) {
  auto &s = st();
  const size_t i = reinterpret_cast<uintptr_t>(lv_event_get_user_data(e));
  if (s.notes_stale || i >= s.notes.size()) return;
  if (s.on_dismiss) s.on_dismiss(s.notes[i].id);
  s.applied_size = 0;
  s.has_notes = false;
  s.notes.erase(s.notes.begin() + i);
  s.notes_stale = true;
  lv_async_call([](void *) { render_notes(); }, nullptr);
}

inline lv_obj_t *note_card(const char *icon, uint32_t icon_bg, uint32_t icon_fg, const std::string &title,
                           const std::string &sub) {
  auto &s = st();
  lv_obj_t *card = fill(flex(s.ui.notif_row, LV_FLEX_FLOW_ROW, 16, LV_FLEX_ALIGN_CENTER), key(theme_palette::CARD), 40);
  lv_obj_set_flex_grow(card, 1);
  lv_obj_set_height(card, lv_pct(100));
  lv_obj_set_style_pad_left(card, 24, 0);
  lv_obj_set_style_pad_right(card, 16, 0);
  lv_obj_t *badge = fill(box(card), icon_bg, 30);
  lv_obj_set_size(badge, 60, 60);
  lv_obj_center(label(badge, icon, s.f.icon, icon_fg));
  lv_obj_t *col = flex(card, LV_FLEX_FLOW_COLUMN, 2);
  lv_obj_set_height(col, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(col, 1);
  lv_obj_set_width(line_label(col, title, s.f.md, key(theme_palette::INK)), lv_pct(100));
  if (!sub.empty()) lv_obj_set_width(line_label(col, sub, s.f.caption, key(theme_palette::MUTED)), lv_pct(100));
  return card;
}

inline void render_notes() {
  auto &s = st();
  s.notes_stale = false;
  lv_obj_clean(s.ui.notif_row);
  const size_t n = std::min<size_t>(s.notes.size(), 2);
  for (size_t i = 0; i < n; i++) {
    const Note &nt = s.notes[i];
    lv_obj_t *card = note_card(nt.warn ? "\uE002" : "\uE7F4", nt.warn ? key(theme_palette::PEACH_SOFT) : key(theme_palette::INSET),
                               nt.warn ? key(theme_palette::ERROR) : key(theme_palette::ACCENT_INK), nt.title, nt.sub);
    lv_obj_t *close = fill(box(card), key(theme_palette::INSET), 26);
    lv_obj_set_size(close, 52, 52);
    lv_obj_add_flag(close, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(close, 10);
    lv_obj_set_style_bg_color(close, lv_color_hex(key(theme_palette::PRESSED)), LV_STATE_PRESSED);
    lv_obj_center(label(close, "\uE5CD", s.f.icon, key(theme_palette::MUTED)));
    lv_obj_add_event_cb(close, on_dismiss_click, LV_EVENT_CLICKED, reinterpret_cast<void *>(static_cast<uintptr_t>(i)));
  }
  if (n == 0)
    note_card("\uE5CA", key(theme_palette::INSET), key(theme_palette::MUTED), "You're all caught up",
              "Home Assistant notifications will appear here");
}

}  // namespace detail

// ---------------------------------------------------------------- public API

inline void init(const Ui &ui, const Fonts &f, TodoCb on_todo, DismissCb on_dismiss) {
  auto &s = detail::st();
  s.ui = ui;
  s.f = f;
  s.on_todo = std::move(on_todo);
  s.on_dismiss = std::move(on_dismiss);
  // List containers are declared empty in YAML (ESPHome requires widgets for a YAML layout), so lay them out here.
  auto column = [](lv_obj_t *o, int gap) {
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(o, gap, 0);
  };
  column(ui.cal_list, 10);
  column(ui.todo_list, 4);
  column(ui.cal_pop_body, 4);
  column(ui.todo_pop_body, 4);
  lv_obj_set_flex_flow(ui.notif_row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(ui.notif_row, 14, 0);
  s.ready = true;
  detail::render_calendar();
  detail::render_todo();
  detail::render_notes();
}

// Apply one /api/today response. Returns false if the body isn't usable (the page keeps its last data).
inline bool apply(const std::string &body) {
  auto &s = detail::st();
  if (!s.ready || body.empty()) return false;
  const auto hash = esphome::fnv1a_hash(body);
  if (s.applied_size == body.size() && s.applied_hash == hash) return true;
  const bool applied = esphome::json::parse_json(body, [&](JsonObject root) -> bool {
    char buf[24];
    JsonObject wx = root["wx"];
    if (!wx.isNull()) {
      const auto &condition = weather_icons::lookup(wx["i"] | "cloudy");
      panel_label::set_text(s.ui.wx_icon, condition.glyph);
      panel_label::set_text_color(s.ui.wx_icon, detail::wx_colour(condition.tone));
      if (wx["t"].is<float>() && std::isfinite(wx["t"].as<float>()))
        snprintf(buf, sizeof(buf), "%ld°", std::lround(wx["t"].as<float>()));
      else snprintf(buf, sizeof(buf), "--");
      panel_label::set_text(s.ui.wx_temp, buf);
      panel_label::set_text(s.ui.wx_cond, wx["c"] | "--");
      panel_label::set_text(s.ui.wx_sub, wx["sub"] | "");
      panel_label::set_text(s.ui.wx_note, wx["note"] | "");
      panel_label::set_text_color(s.ui.wx_note, (wx["wet"] | false) ? key(theme_palette::LAVENDER_DEEP) : key(theme_palette::MUTED));
      std::vector<Hour> hours;
      for (JsonObject h : wx["h"].as<JsonArray>())
        hours.push_back({h["t"] | "", h["i"] | "cloudy", h["r"] | 0.0f, h["v"] | 0});
      const uint32_t hh = detail::hash_hours(hours);
      if (!s.has_wx_hourly || s.wx_hourly_hash != hh) {
        detail::build_hourly(hours);
        s.wx_hourly_hash = hh;
        s.has_wx_hourly = true;
      }
      std::vector<Day> days;
      for (JsonObject d : wx["d"].as<JsonArray>()) days.push_back({d["n"] | "", d["i"] | "cloudy", d["lo"] | 0, d["hi"] | 0});
      const uint32_t dh = detail::hash_days(days);
      if (!s.has_wx_week || s.wx_week_hash != dh) {
        detail::build_week(days);
        s.wx_week_hash = dh;
        s.has_wx_week = true;
      }
    }

    JsonArray gl = root["gl"].as<JsonArray>();
    for (int i = 0; i < 3; i++) {
      JsonObject g = i < static_cast<int>(gl.size()) ? gl[i].as<JsonObject>() : JsonObject();
      lv_obj_set_flag(s.ui.gl_row[i], LV_OBJ_FLAG_HIDDEN, g.isNull());
      if (g.isNull()) continue;
      const std::string kind = g["i"] | "";
      panel_label::set_text(s.ui.gl_icon[i], kind == "bins" ? "\uE872" : (kind == "train" ? "\uE570" : "\uE430"));
      panel_label::set_text(s.ui.gl_title[i], g["t"] | "");
      panel_label::set_text(s.ui.gl_sub[i], g["s"] | "");
    }

    JsonObject cal = root["cal"];
    if (!cal.isNull()) {
      std::vector<Event> next_events;
      for (JsonObject e : cal["ev"].as<JsonArray>())
        next_events.push_back({e["t"] | "", e["e"] | "", e["s"] | "", e["l"] | "", e["g"] | "", e["r"] | "", e["c"] | 0,
                               e["td"] | false});
      const char *cal_next = cal["next"] | "";
      const char *cal_more = cal["more"] | "";
      panel_label::set_text(s.ui.cal_next, cal_next);
      panel_label::set_text(s.ui.cal_more, cal_more);
      const uint32_t ch = detail::hash_events(next_events, cal_next, cal_more);
      if (!s.has_cal || s.cal_hash != ch) {
        s.events = std::move(next_events);
        detail::render_calendar();
        s.cal_hash = ch;
        s.has_cal = true;
      }
    }

    JsonObject todo = root["todo"];
    if (!todo.isNull()) {
      std::vector<Todo> next_todos;
      for (JsonObject t : todo["it"].as<JsonArray>())
        next_todos.push_back({t["e"] | "", t["id"] | "", t["s"] | "", t["d"] | "", t["x"] | false});
      const uint32_t th = detail::hash_todos(next_todos);
      if (!s.has_todo || s.todo_stale || s.todo_hash != th) {
        s.todos = std::move(next_todos);
        detail::render_todo();
        s.todo_hash = th;
        s.has_todo = true;
      }
    }

    std::vector<Note> next_notes;
    for (JsonObject n : root["nt"].as<JsonArray>()) {
      std::string sub = n["m"] | "";
      const std::string when = n["a"] | "";
      if (!when.empty()) sub = sub.empty() ? when : sub + "  ·  " + when;
      next_notes.push_back({n["id"] | "", n["t"] | "", sub, n["w"] | false});
    }
    const uint32_t nh = detail::hash_notes(next_notes);
    if (!s.has_notes || s.notes_stale || s.notes_hash != nh) {
      s.notes = std::move(next_notes);
      detail::render_notes();
      s.notes_hash = nh;
      s.has_notes = true;
    }
    return true;
  });
  if (applied) {
    s.applied_size = body.size();
    s.applied_hash = hash;
  }
  return applied;
}

inline bool apply_or_defer(const std::string &body, bool visible) {
  auto &s = detail::st();
  if (body.empty()) return false;
  if (visible || s.applied_size == 0) {
    s.has_pending = false;
    s.pending_body.clear();
    return apply(body);
  }
  s.pending_body = body;
  s.has_pending = true;
  return true;
}

inline void flush_pending() {
  auto &s = detail::st();
  if (!s.ready || !s.has_pending) return;
  std::string body = std::move(s.pending_body);
  s.pending_body.clear();
  s.has_pending = false;
  apply(body);
}

#ifndef USE_ESP32
// Preview sample (the same JSON shape the companion sends).
inline const char *demo_json() {
  return R"({"wx":{"i":"cloudy","t":8,"c":"Cloudy","sub":"H 10°  L 3°   ·   Wind 23 km/h",
"note":"Rain from 17:00, easing by 21:00","wet":true,
"h":[{"t":"Now","i":"cloudy","r":0,"v":8},{"t":"15:00","i":"cloudy","r":0,"v":8},{"t":"16:00","i":"partlycloudy","r":0.1,"v":9},
{"t":"17:00","i":"rainy-light","r":0.4,"v":9},{"t":"18:00","i":"rainy","r":1.6,"v":8},{"t":"19:00","i":"pouring","r":3.2,"v":7},
{"t":"20:00","i":"rainy","r":0.9,"v":6}],
"d":[{"n":"Today","i":"rainy","lo":3,"hi":10},{"n":"Thu","i":"sunny","lo":4,"hi":9},{"n":"Fri","i":"rainy-light","lo":3,"hi":7},
{"n":"Sat","i":"partlycloudy","lo":2,"hi":8},{"n":"Sun","i":"windy","lo":1,"hi":6}]},
"gl":[{"i":"bins","t":"Bins out tonight","s":"Recycling + garden"},{"i":"train","t":"Next train 14:52","s":"Plat 2  ·  London Bridge"},
{"i":"sunset","t":"Sunset 15:53","s":"Sunrise 07:48"}],
"cal":{"n":3,"more":"2 more this week","next":"","ev":[
{"t":"15:00","e":"15:45","s":"Dentist","l":"High Street Dental","c":0,"g":"Today  ·  Wednesday 2 December","td":true,"r":"in 28 min"},
{"t":"18:30","e":"21:00","s":"Dinner with Sam","l":"","c":1,"g":"Today  ·  Wednesday 2 December","td":true,"r":"in 3 h"},
{"t":"20:00","e":"22:00","s":"Proxmox maintenance window","l":"Homelab","c":2,"g":"Today  ·  Wednesday 2 December","td":true,"r":"in 5 h"},
{"t":"09:00","e":"09:15","s":"Standup","l":"","c":2,"g":"Tomorrow  ·  Thursday 3 December","td":false,"r":""},
{"t":"All day","e":"","s":"Mum's birthday","l":"","c":0,"g":"Saturday 5 December","td":false,"r":""}]},
"todo":{"open":4,"done":1,"it":[{"e":"todo.shopping_list","id":"1","s":"Call the plumber","d":"Today","x":false},
{"e":"todo.shopping_list","id":"2","s":"Renew homelab domain","d":"Fri","x":false},
{"e":"todo.shopping_list","id":"3","s":"Order vacuum filters","d":"","x":false},
{"e":"todo.shopping_list","id":"4","s":"Replace hallway bulb","d":"","x":false},
{"e":"todo.shopping_list","id":"5","s":"Book boiler service","d":"","x":true}]},
"nt":[{"id":"a","t":"Washing machine finished","m":"Utility room","a":"12 min ago","w":false},
{"id":"b","t":"pve1 backup failed","m":"Proxmox","a":"yesterday 02:10","w":true}]})";
}
#endif

}  // namespace today_page

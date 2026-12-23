// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Music page logic: now playing for the speaker picked in the picker, the speaker picker itself, and the
// scrolling Music Assistant library.
//
// The speaker list is not fixed at compile time: the companion lists Music Assistant's online players
// (/api/music/players) and reports what one of them is playing (/api/music/now?entity=). The panel polls
// that while the Music page is on screen, so any player Music Assistant knows about can be picked.
//
// The library is one scrolling list per folder. Rows are created here at runtime, 40 at a time, and the
// next 40 are fetched as the list nears its end. Tapping a song asks the companion to queue it and the rest
// of the list after it (/api/music/play), so playback carries on through the playlist.
//
// Everything runs on the LVGL loop (Core 1); network calls go through async_http / async_image (Core 0).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "esphome/components/json/json_util.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "lvgl.h"
#include "async_http.h"
#include "async_image.h"
#include "music_helpers.h"
#include "panel_label.h"
#include "theme_palette.h"

namespace music_ui {

using theme_palette::key;
namespace tp = theme_palette;

static const char *const TAG = "music";

constexpr int PAGE_ROWS = 40;            // library rows per fetch
constexpr int LOAD_MORE_PX = 500;        // fetch the next rows when the list is this close to its end
constexpr uint32_t POLL_MS = 2000;       // now-playing poll while the page is on screen
constexpr uint32_t HOLD_MS = 3000;       // keep an optimistic value this long before trusting the poll
constexpr uint32_t ART_RETRY_MS = 60000;
constexpr uint32_t BROWSE_RETRY_MS = 5000;
// 503 means the companion has no MUSIC_BROWSE_ENTITY: a config change, not a hiccup, so check back rarely.
constexpr uint32_t BROWSE_RETRY_NOT_SET_UP_MS = 60000;

// Material icon code points (all in font_material_icons).
constexpr const char *ICON_PLAY = "";
constexpr const char *ICON_PAUSE = "";
constexpr const char *ICON_SONG = "";
constexpr const char *ICON_PLAYLIST = "";
constexpr const char *ICON_FOLDER = "";
constexpr const char *ICON_CHEVRON = "";
constexpr const char *ICON_EQ = "";
constexpr const char *ICON_CHECK = "";
constexpr const char *ICON_SPEAKER = "";
constexpr const char *ICON_TV = "";
constexpr const char *ICON_DISPLAY = "";
constexpr const char *ICON_REPEAT = "";
constexpr const char *ICON_REPEAT_ONE = "";

struct Widgets {
  // Now playing
  lv_obj_t *art, *title, *artist, *album, *play_lbl, *progress, *elapsed, *duration, *vol, *vol_lbl;
  lv_obj_t *shuffle_btn, *repeat_btn, *repeat_lbl, *picker_name, *picker_icon;
  // Library
  lv_obj_t *list, *lib_title, *lib_count, *lib_back, *lib_playall, *lib_shuffle, *lib_status;
  lv_obj_t *tab_playlists, *tab_songs;
  // Speaker picker
  lv_obj_t *spk_scrim, *spk_list, *spk_footer;
  int32_t list_w, spk_w;  // content widths of the library list and the picker list
};

struct Fonts {
  const lv_font_t *caption, *sm, *icons;
};

struct Callbacks {
  std::function<std::string()> selection;  // "entity|name" (restored text entity)
  std::function<void(const std::string &, const std::string &)> pick;  // user picked another speaker
  std::function<bool()> visible;           // Music page on screen (and screen on)
};

namespace detail {

struct Now {
  std::string st, name, title, artist, album, pic, repeat{"off"};
  float vol{-1.0f}, elapsed{-1.0f}, duration{0.0f};
  bool shuffle{false};
  uint32_t rx_ms{0};
};

struct Row {
  std::string t, s, id, ty, c;
  bool folder{false}, playable{false};
  lv_obj_t *title{nullptr}, *chev{nullptr};
};

struct Folder {
  std::string id, ty, title;
};

struct Player {
  std::string e, n, st, t, k;
};

struct State {
  bool installed{false};
  Widgets w{};
  Fonts f{};
  Callbacks cb;
  std::string base;
  const lv_image_dsc_t *blank{nullptr};

  Now now;
  uint32_t st_hold{0}, vol_hold{0}, sh_hold{0}, rp_hold{0};
  bool seeking{false};
  float seek_sec{0.0f};
  uint32_t seek_ms{0};
  uint32_t next_poll{0};

  std::string art_pic, art_url, art_fail_pic;
  uint32_t art_seq{0}, art_fail_ms{0};

  std::string tab{"playlists"};
  Folder cur;
  std::vector<Folder> stack;
  std::vector<Row> rows;
  int total{0};
  bool loading{false}, loaded{false};
  uint32_t next_browse_retry{0};
  std::string error;
  int marked{-1};

  std::vector<Player> players;
  int offline{0};
  bool players_loaded{false};

  lv_style_t row, row_pressed, icon_box, title_st, sub_st, icon_st;
};

inline State &st() {
  static State s;
  return s;
}

inline bool held(uint32_t until) { return until != 0 && static_cast<int32_t>(until - esphome::millis()) > 0; }
inline uint32_t hold_for(uint32_t ms) { return (esphome::millis() + ms) | 1U; }

inline void show(lv_obj_t *o, bool visible) {
  if (o == nullptr) return;
  if (lv_obj_is_hidden(o) == visible) lv_obj_set_hidden(o, !visible);
}

inline void set_checked(lv_obj_t *o, bool on) {
  if (o == nullptr || lv_obj_has_state(o, LV_STATE_CHECKED) == on) return;
  if (on) lv_obj_add_state(o, LV_STATE_CHECKED);
  else lv_obj_remove_state(o, LV_STATE_CHECKED);
}

inline bool offline_state(const std::string &s) {
  return s.empty() || s == "off" || s == "unavailable" || s == "unknown";
}

inline bool has_media(const Now &n) {
  return !offline_state(n.st) && (n.st == "playing" || n.st == "paused" || n.st == "buffering" || !n.title.empty());
}

inline void init_styles() {
  auto &s = st();
  lv_style_init(&s.row);
  lv_style_set_bg_opa(&s.row, LV_OPA_TRANSP);
  lv_style_set_radius(&s.row, 16);
  lv_style_set_border_side(&s.row, LV_BORDER_SIDE_BOTTOM);
  lv_style_set_border_width(&s.row, 1);
  lv_style_set_border_color(&s.row, lv_color_hex(key(tp::HAIRLINE)));
  lv_style_init(&s.row_pressed);
  lv_style_set_bg_color(&s.row_pressed, lv_color_hex(key(tp::PRESSED)));
  lv_style_set_bg_opa(&s.row_pressed, LV_OPA_COVER);
  lv_style_init(&s.icon_box);
  lv_style_set_bg_color(&s.icon_box, lv_color_hex(key(tp::INSET)));
  lv_style_set_bg_opa(&s.icon_box, LV_OPA_COVER);
  lv_style_set_radius(&s.icon_box, 14);
  lv_style_init(&s.title_st);
  lv_style_set_text_font(&s.title_st, s.f.sm);
  lv_style_set_text_color(&s.title_st, lv_color_hex(key(tp::INK)));
  lv_style_init(&s.sub_st);
  lv_style_set_text_font(&s.sub_st, s.f.caption);
  lv_style_set_text_color(&s.sub_st, lv_color_hex(key(tp::MUTED)));
  lv_style_init(&s.icon_st);
  lv_style_set_text_font(&s.icon_st, s.f.icons);
  lv_style_set_text_color(&s.icon_st, lv_color_hex(key(tp::MUTED)));
}

inline lv_obj_t *styled_label(lv_obj_t *parent, const char *text, lv_style_t *style, bool dots = false) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_remove_style_all(l);
  lv_obj_add_style(l, style, 0);
  lv_label_set_text(l, text);
  if (dots) lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
  return l;
}

// One list row: icon tile, title, optional subtitle, trailing icon. Shared styles keep 300 rows cheap.
inline lv_obj_t *make_row(lv_obj_t *parent, int32_t parent_w, const char *icon, const std::string &title, const std::string &sub,
                          const char *trail, lv_obj_t **out_title, lv_obj_t **out_trail, lv_obj_t **out_box = nullptr) {
  auto &s = st();
  lv_obj_t *row = lv_obj_create(parent);
  lv_obj_remove_style_all(row);
  lv_obj_add_style(row, &s.row, 0);
  lv_obj_add_style(row, &s.row_pressed, LV_STATE_PRESSED);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(row, lv_pct(100), 64);

  lv_obj_t *box = panel_label::box(row);
  lv_obj_add_style(box, &s.icon_box, 0);
  lv_obj_set_size(box, 48, 48);
  lv_obj_align(box, LV_ALIGN_LEFT_MID, 4, 0);
  lv_obj_t *ic = styled_label(box, icon, &s.icon_st);
  lv_obj_center(ic);
  if (out_box != nullptr) *out_box = box;

  const int32_t text_w = parent_w - 64 - 44;
  lv_obj_t *t = styled_label(row, title.c_str(), &s.title_st, true);
  lv_obj_set_width(t, text_w);
  lv_obj_set_height(t, lv_font_get_line_height(s.f.sm));
  if (!sub.empty()) {
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 64, -11);
    lv_obj_t *sl = styled_label(row, sub.c_str(), &s.sub_st, true);
    lv_obj_set_width(sl, text_w);
    lv_obj_set_height(sl, lv_font_get_line_height(s.f.caption));
    lv_obj_align(sl, LV_ALIGN_LEFT_MID, 64, 12);
  } else {
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 64, 0);
  }
  lv_obj_t *tr = styled_label(row, trail, &s.icon_st);
  lv_obj_align(tr, LV_ALIGN_RIGHT_MID, -8, 0);
  if (out_title != nullptr) *out_title = t;
  if (out_trail != nullptr) *out_trail = tr;
  return row;
}

}  // namespace detail

// ---------------------------------------------------------------- selection

inline std::string selection() {
  auto &s = detail::st();
  return s.cb.selection ? s.cb.selection() : std::string();
}

// The media_player the panel controls.
inline std::string entity() {
  const std::string sel = selection();
  return sel.substr(0, sel.find('|'));
}

inline std::string player_name() {
  const std::string sel = selection();
  const size_t bar = sel.find('|');
  return bar == std::string::npos ? sel : sel.substr(bar + 1);
}

inline bool is_playing() {
  const auto &st = detail::st().now.st;
  return st == "playing" || st == "buffering";
}

// ---------------------------------------------------------------- album art

inline void set_art_blank() {
  auto &s = detail::st();
  if (s.w.art != nullptr && s.blank != nullptr && lv_image_get_src(s.w.art) != s.blank) lv_image_set_src(s.w.art, s.blank);
}

inline void want_art(const std::string &pic) {
  auto &s = detail::st();
  if (pic != s.art_pic) {
    s.art_pic = pic;
    s.art_fail_pic.clear();
    s.art_fail_ms = 0;
  }
  if (pic.empty()) {
    s.art_seq = 0;
    s.art_url.clear();
    set_art_blank();
    return;
  }
  if (s.cb.visible && !s.cb.visible()) return;
  if (pic == s.art_fail_pic && s.art_fail_ms != 0 && esphome::millis() - s.art_fail_ms < ART_RETRY_MS) return;
  const std::string url = s.base + "/api/art.jpg?size=288&src=" + music_helpers::url_encode(pic);
  if (url == s.art_url) return;
  s.art_url = url;
  s.art_seq = async_image::fetch(async_image::Slot::ART, url);
  ESP_LOGD(TAG, "art fetch seq=%u", static_cast<unsigned>(s.art_seq));
}

// Called from the 16 ms poll: apply only the answer to the latest request.
inline void poll_art() {
  auto &s = detail::st();
  if (!s.installed) return;
  bool failed = false;
  if (const auto *dsc = async_image::take_ready_for(async_image::Slot::ART, s.art_seq, &failed)) {
    s.art_seq = 0;
    lv_image_set_src(s.w.art, dsc);
  } else if (failed) {
    s.art_seq = 0;
    s.art_url.clear();
    s.art_fail_pic = s.art_pic;
    s.art_fail_ms = esphome::millis() | 1U;
    set_art_blank();
    ESP_LOGW(TAG, "art fetch failed");
  }
}

// ---------------------------------------------------------------- now playing

inline void render_progress() {
  auto &s = detail::st();
  if (!s.installed || lv_obj_has_state(s.w.progress, LV_STATE_PRESSED)) return;
  const auto &n = s.now;
  const float d = n.duration;
  if (!detail::has_media(n) || !std::isfinite(d) || d <= 0.0f) {
    if (!lv_obj_has_state(s.w.progress, LV_STATE_DISABLED)) lv_obj_add_state(s.w.progress, LV_STATE_DISABLED);
    if (lv_slider_get_value(s.w.progress) != 0) lv_slider_set_value(s.w.progress, 0, LV_ANIM_OFF);
    panel_label::set_text(s.w.elapsed, "--:--");
    panel_label::set_text(s.w.duration, "--:--");
    return;
  }
  if (lv_obj_has_state(s.w.progress, LV_STATE_DISABLED)) lv_obj_remove_state(s.w.progress, LV_STATE_DISABLED);
  const bool playing = n.st == "playing";
  float e;
  if (s.seeking && esphome::millis() - s.seek_ms < 4000U) {
    e = s.seek_sec + (playing ? static_cast<float>(esphome::millis() - s.seek_ms) / 1000.0f : 0.0f);
  } else {
    s.seeking = false;
    e = std::max(0.0f, n.elapsed);
    if (playing && n.rx_ms != 0) e += static_cast<float>(esphome::millis() - n.rx_ms) / 1000.0f;
  }
  e = std::clamp(e, 0.0f, d);
  const int32_t v = static_cast<int32_t>(std::lround(e * 1000.0f / d));
  if (lv_slider_get_value(s.w.progress) != v) lv_slider_set_value(s.w.progress, v, LV_ANIM_OFF);
  panel_label::set_text(s.w.elapsed, music_helpers::mmss(e));
  panel_label::set_text(s.w.duration, music_helpers::mmss(d));
}

// Highlight the library row that matches the song playing now (by title and artist).
inline void mark_now_row() {
  auto &s = detail::st();
  int want = -1;
  if (detail::has_media(s.now) && !s.now.title.empty()) {
    for (size_t i = 0; i < s.rows.size(); i++) {
      const auto &r = s.rows[i];
      if (!r.folder && r.t == s.now.title && (r.s.empty() || s.now.artist.empty() || r.s == s.now.artist)) {
        want = static_cast<int>(i);
        break;
      }
    }
  }
  if (want == s.marked) return;
  if (s.marked >= 0 && s.marked < static_cast<int>(s.rows.size())) {
    auto &r = s.rows[s.marked];
    lv_obj_remove_local_style_prop(r.title, LV_STYLE_TEXT_COLOR, 0);
    lv_obj_remove_local_style_prop(r.chev, LV_STYLE_TEXT_COLOR, 0);
    lv_label_set_text(r.chev, ICON_PLAY);
  }
  s.marked = want;
  if (want >= 0) {
    auto &r = s.rows[want];
    lv_obj_set_style_text_color(r.title, lv_color_hex(key(tp::ACCENT_INK)), 0);
    lv_obj_set_style_text_color(r.chev, lv_color_hex(key(tp::ACCENT_INK)), 0);
    lv_label_set_text(r.chev, ICON_EQ);
  }
}

// Title: one line when it fits, otherwise two lines ending in "…". A DOTS label only wraps inside a fixed
// height, so the height follows the measured text.
inline void set_title(const std::string &text) {
  auto &s = detail::st();
  panel_label::set_text(s.w.title, text);
  const lv_font_t *font = lv_obj_get_style_text_font(s.w.title, LV_PART_MAIN);
  const int32_t lh = lv_font_get_line_height(font);
  lv_point_t size;
  lv_text_get_size(&size, text.c_str(), font, lv_obj_get_style_text_letter_space(s.w.title, LV_PART_MAIN),
                   lv_obj_get_style_text_line_space(s.w.title, LV_PART_MAIN), lv_obj_get_width(s.w.title),
                   LV_TEXT_FLAG_NONE);
  const int32_t h = size.y > lh + lh / 2 ? 2 * lh + lv_obj_get_style_text_line_space(s.w.title, LV_PART_MAIN) : lh;
  if (lv_obj_get_height(s.w.title) != h) lv_obj_set_height(s.w.title, h);
}

inline void render() {
  auto &s = detail::st();
  if (!s.installed) return;
  const auto &n = s.now;
  const bool media = detail::has_media(n);
  const std::string name = player_name();
  panel_label::set_text(s.w.picker_name, name.empty() ? "Pick a speaker" : name);
  set_title((!media || n.title.empty()) ? std::string("Not playing") : n.title);
  panel_label::set_text(s.w.artist, media ? n.artist : (detail::offline_state(n.st) && n.rx_ms != 0
                                                             ? std::string("Speaker is offline")
                                                             : std::string("Ready on ") + name));
  panel_label::set_text(s.w.album, media ? n.album : std::string());
  panel_label::set_text(s.w.play_lbl, n.st == "playing" ? ICON_PAUSE : ICON_PLAY);
  if (n.vol >= 0.0f && !lv_obj_has_state(s.w.vol, LV_STATE_PRESSED)) {
    const int v = static_cast<int>(std::lround(std::clamp(n.vol, 0.0f, 1.0f) * 100.0f));
    if (lv_slider_get_value(s.w.vol) != v) lv_slider_set_value(s.w.vol, v, LV_ANIM_OFF);
    panel_label::set_text(s.w.vol_lbl, std::to_string(v));
  }
  detail::set_checked(s.w.shuffle_btn, n.shuffle);
  detail::set_checked(s.w.repeat_btn, n.repeat != "off");
  panel_label::set_text(s.w.repeat_lbl, n.repeat == "one" ? ICON_REPEAT_ONE : ICON_REPEAT);
  want_art(media ? n.pic : std::string());
  mark_now_row();
  render_progress();
}

inline void poll_now() {
  auto &s = detail::st();
  const std::string e = entity();
  if (!s.installed || e.empty()) return;
  s.next_poll = esphome::millis() + POLL_MS;
  async_http::fetch(async_http::Slot::MUSIC_NOW, s.base + "/api/music/now?entity=" + music_helpers::url_encode(e), 2048);
}

// Re-read the player soon after a command, once Music Assistant has had time to act on it.
inline void poll_soon(uint32_t ms = 600) {
  auto &s = detail::st();
  const uint32_t at = esphome::millis() + ms;
  if (static_cast<int32_t>(s.next_poll - at) > 0) s.next_poll = at;
}

inline void load_more();
inline void reload();

inline void on_now(int status, const std::string &body) {
  auto &s = detail::st();
  if (status == 404) {
    s.now = detail::Now{};
    s.now.st = "unavailable";
    s.now.rx_ms = esphome::millis();
    render();
    return;
  }
  if (status != 200) return;  // keep the last state through a companion hiccup
  detail::Now n;
  const bool ok = esphome::json::parse_json(body, [&](JsonObject root) -> bool {
    n.st = root["st"] | "";
    n.name = root["n"] | "";
    n.title = root["t"] | "";
    n.artist = root["a"] | "";
    n.album = root["al"] | "";
    n.pic = root["pic"] | "";
    n.vol = root["vol"] | -1.0f;
    n.elapsed = root["el"] | -1.0f;
    n.duration = root["dur"] | 0.0f;
    n.shuffle = root["sh"] | false;
    n.repeat = root["rp"] | "off";
    return true;
  });
  if (!ok) return;
  n.rx_ms = esphome::millis();
  // Keep what the user just changed until the player has had time to report it back.
  const auto &old = s.now;
  if (detail::held(s.st_hold) && n.st != old.st) n.st = old.st;
  else s.st_hold = 0;
  if (detail::held(s.vol_hold)) n.vol = old.vol;
  if (detail::held(s.sh_hold)) n.shuffle = old.shuffle;
  if (detail::held(s.rp_hold)) n.repeat = old.repeat;
  if (n.title != old.title) s.seeking = false;
  s.now = std::move(n);
  render();
  // First load only: tick() retries any failed browse on the backoff (next_browse_retry != 0).
  if (!s.loaded && !s.loading && s.next_browse_retry == 0) reload();
}

// 500 ms tick while the Music page is visible: progress, and the now-playing poll when it is due.
inline void tick() {
  auto &s = detail::st();
  if (!s.installed) return;
  render_progress();
  if (static_cast<int32_t>(esphome::millis() - s.next_poll) >= 0) poll_now();
  // A failed folder starts again from the top; a failed "load more" keeps its rows and asks for the next page.
  if (!s.loading && s.next_browse_retry != 0 &&
      static_cast<int32_t>(esphome::millis() - s.next_browse_retry) >= 0) {
    if (s.rows.empty()) reload();
    else load_more();
  }
}

// ---- transport (the YAML sends the Home Assistant action; these keep the card in step meanwhile)

inline void optimistic_play_pause() {
  auto &s = detail::st();
  if (s.now.st == "playing") s.now.st = "paused";
  else if (s.now.st == "paused") s.now.st = "playing";
  else return poll_soon();
  s.now.rx_ms = esphome::millis();
  s.st_hold = detail::hold_for(HOLD_MS);
  render();
  poll_soon();
}

inline void volume_released(int percent) {
  auto &s = detail::st();
  s.now.vol = std::clamp(percent, 0, 100) / 100.0f;
  s.vol_hold = detail::hold_for(HOLD_MS);
  panel_label::set_text(s.w.vol_lbl, std::to_string(std::clamp(percent, 0, 100)));
}

inline void volume_preview(int percent) {
  auto &s = detail::st();
  if (s.installed) panel_label::set_text(s.w.vol_lbl, std::to_string(std::clamp(percent, 0, 100)));
}

// Flip shuffle; returns the value to send.
inline bool toggle_shuffle() {
  auto &s = detail::st();
  s.now.shuffle = !s.now.shuffle;
  s.sh_hold = detail::hold_for(HOLD_MS);
  render();
  poll_soon();
  return s.now.shuffle;
}

// Cycle repeat off -> all -> one; returns the value to send.
inline std::string cycle_repeat() {
  auto &s = detail::st();
  s.now.repeat = s.now.repeat == "off" ? "all" : (s.now.repeat == "all" ? "one" : "off");
  s.rp_hold = detail::hold_for(HOLD_MS);
  render();
  poll_soon();
  return s.now.repeat;
}

inline void seek_preview(int permille) {
  auto &s = detail::st();
  if (!s.installed || s.now.duration <= 0.0f) return;
  const float sec = std::clamp(permille * s.now.duration / 1000.0f, 0.0f, s.now.duration);
  panel_label::set_text(s.w.elapsed, music_helpers::mmss(sec));
}

// On slider release: true when a seek should be sent (seek_target() seconds).
inline bool seek_begin(int permille) {
  auto &s = detail::st();
  const float d = s.now.duration;
  if (!detail::has_media(s.now) || !std::isfinite(d) || d <= 0.0f) {
    render_progress();
    return false;
  }
  s.seek_sec = std::clamp(permille * d / 1000.0f, 0.0f, d);
  s.seek_ms = esphome::millis();
  s.seeking = true;
  render_progress();
  poll_soon(1200);
  return true;
}

inline float seek_target() { return detail::st().seek_sec; }

// ---------------------------------------------------------------- library

inline std::string folder_query() {
  auto &s = detail::st();
  if (s.cur.id.empty()) return "tab=" + s.tab;
  return "id=" + music_helpers::url_encode(s.cur.id) + "&type=" + music_helpers::url_encode(s.cur.ty);
}

inline void render_library_header() {
  auto &s = detail::st();
  const bool root = s.stack.empty() && s.cur.id.empty();
  panel_label::set_text(s.w.lib_title, root ? (s.tab == "songs" ? "Songs" : "Playlists") : s.cur.title);
  panel_label::set_text(s.w.lib_count, s.total > 0 ? std::to_string(s.total) : std::string());
  detail::show(s.w.lib_back, !root);
  bool tracks = false;
  for (const auto &r : s.rows) {
    if (r.playable && !r.folder) {
      tracks = true;
      break;
    }
  }
  detail::show(s.w.lib_playall, tracks);
  detail::show(s.w.lib_shuffle, tracks);
  const char *status = !s.rows.empty() ? "" : (s.loading ? "Loading" : (!s.error.empty() ? s.error.c_str() : "Nothing here"));
  panel_label::set_text(s.w.lib_status, status);
  detail::show(s.w.lib_status, status[0] != '\0');
  detail::set_checked(s.w.tab_playlists, s.tab != "songs");
  detail::set_checked(s.w.tab_songs, s.tab == "songs");
}

inline void load_more() {
  auto &s = detail::st();
  if (!s.installed || s.loading) return;
  s.loading = true;
  const std::string url = s.base + "/api/music/browse?" + folder_query() +
                          esphome::str_sprintf("&offset=%d&limit=%d", static_cast<int>(s.rows.size()), PAGE_ROWS);
  async_http::fetch(async_http::Slot::MUSIC_BROWSE, url, 16384);
}

// Drop the current rows and load the current folder from the top.
inline void reload() {
  auto &s = detail::st();
  if (!s.installed) return;
  s.rows.clear();
  s.marked = -1;
  s.total = 0;
  s.error.clear();
  s.loading = false;
  s.next_browse_retry = 0;
  lv_obj_clean(s.w.list);
  lv_obj_scroll_to_y(s.w.list, 0, LV_ANIM_OFF);
  load_more();
  render_library_header();
}

inline void open_picker();

inline void play_from(int index, bool shuffle) {
  auto &s = detail::st();
  const std::string e = entity();
  if (e.empty()) return open_picker();
  const std::string url = s.base + "/api/music/play?entity=" + music_helpers::url_encode(e) + "&" + folder_query() +
                          esphome::str_sprintf("&index=%d&shuffle=%d", std::max(0, index), shuffle ? 1 : 0);
  async_http::fetch(async_http::Slot::MUSIC_CMD, url, 1024, true);
  ESP_LOGI(TAG, "play %s index=%d shuffle=%d", folder_query().c_str(), index, shuffle ? 1 : 0);
}

inline void play_all(bool shuffle) { play_from(0, shuffle); }

inline void on_cmd(int status, const std::string &body) {
  if (status != 200) ESP_LOGW(TAG, "play request failed (%d): %s", status, body.c_str());
  poll_soon(1500);
}

inline void open_folder(int index) {
  auto &s = detail::st();
  const auto &r = s.rows[index];
  s.stack.push_back(s.cur);
  s.cur = detail::Folder{r.id, r.ty, r.t};
  reload();
}

inline void row_clicked(lv_event_t *e) {
  auto &s = detail::st();
  const int i = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (i < 0 || i >= static_cast<int>(s.rows.size())) return;
  if (s.rows[i].folder) open_folder(i);
  else if (s.rows[i].playable) play_from(i, false);
}

inline void list_scrolled(lv_event_t * /*e*/) {
  auto &s = detail::st();
  // After a failure tick() asks again on the backoff, not every scroll event.
  if (!s.loading && s.next_browse_retry == 0 && static_cast<int>(s.rows.size()) < s.total &&
      lv_obj_get_scroll_bottom(s.w.list) < LOAD_MORE_PX) {
    load_more();
  }
}

inline void on_browse(int status, const std::string &body) {
  auto &s = detail::st();
  s.loading = false;
  if (status != 200) {
    s.error = status <= 0 ? "Can't reach the companion"
                          : (status == 503 ? "Library not set up on the companion"
                                           : esphome::str_sprintf("Library unavailable (%d)", status));
    const uint32_t wait = status == 503 ? BROWSE_RETRY_NOT_SET_UP_MS : BROWSE_RETRY_MS;
    s.next_browse_retry = (esphome::millis() + wait) | 1U;  // | 1: 0 means "no retry pending"
    render_library_header();
    return;
  }
  s.loaded = true;
  s.next_browse_retry = 0;
  s.error.clear();
  const size_t before = s.rows.size();
  esphome::json::parse_json(body, [&](JsonObject root) -> bool {
    const int offset = root["offset"] | 0;
    if (offset != static_cast<int>(before)) return false;  // an answer for rows we no longer show
    s.total = root["total"] | 0;
    if (!s.cur.id.empty()) s.cur.title = root["title"] | s.cur.title.c_str();
    JsonArray items = root["items"];
    for (JsonObject it : items) {
      detail::Row r;
      r.t = it["t"] | "";
      r.s = it["s"] | "";
      r.id = it["id"] | "";
      r.ty = it["ty"] | "";
      r.c = it["c"] | "";
      r.folder = it["x"] | false;
      r.playable = it["p"] | false;
      std::string sub = r.s;
      if (sub.empty() && r.c == "playlist") sub = "Playlist";
      const char *icon = r.folder ? (r.c == "playlist" ? ICON_PLAYLIST : ICON_FOLDER) : ICON_SONG;
      lv_obj_t *row = detail::make_row(s.w.list, s.w.list_w, icon, r.t, sub, r.folder ? ICON_CHEVRON : ICON_PLAY, &r.title, &r.chev);
      lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED,
                          reinterpret_cast<void *>(static_cast<intptr_t>(s.rows.size())));
      s.rows.push_back(std::move(r));
    }
    return true;
  });
  render_library_header();
  mark_now_row();
}

inline void select_tab(const std::string &tab) {
  auto &s = detail::st();
  s.tab = tab == "songs" ? "songs" : "playlists";
  s.stack.clear();
  s.cur = detail::Folder{};
  reload();
}

inline void back() {
  auto &s = detail::st();
  if (s.stack.empty()) return;
  s.cur = s.stack.back();
  s.stack.pop_back();
  reload();
}

// ---------------------------------------------------------------- speaker picker

inline void close_picker() { detail::show(detail::st().w.spk_scrim, false); }

inline void pick(int index);

inline void player_clicked(lv_event_t *e) { pick(static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)))); }

inline void render_players() {
  auto &s = detail::st();
  lv_obj_clean(s.w.spk_list);
  const std::string cur = entity();
  for (size_t i = 0; i < s.players.size(); i++) {
    const auto &p = s.players[i];
    std::string sub = p.st == "playing" ? (p.t.empty() ? "Playing" : "Playing · " + p.t)
                      : p.st == "paused" ? "Paused"
                      : p.st == "idle" ? "Idle"
                      : p.st == "on" ? "On" : p.st;
    const char *icon = p.k == "tv" ? ICON_TV : (p.k == "display" ? ICON_DISPLAY : ICON_SPEAKER);
    const bool selected = p.e == cur;
    lv_obj_t *title = nullptr, *trail = nullptr, *box = nullptr;
    lv_obj_t *row = detail::make_row(s.w.spk_list, s.w.spk_w, icon, p.n, sub, selected ? ICON_CHECK : "", &title, &trail, &box);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_radius(box, 24, 0);
    if (selected) {
      lv_obj_set_style_bg_color(row, lv_color_hex(key(tp::PEACH_SOFT)), 0);
      lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(box, lv_color_hex(key(tp::PEACH)), 0);
      lv_obj_set_style_text_color(trail, lv_color_hex(key(tp::ACCENT_INK)), 0);
    }
    lv_obj_add_event_cb(row, player_clicked, LV_EVENT_CLICKED, reinterpret_cast<void *>(static_cast<intptr_t>(i)));
  }
  std::string foot;
  if (!s.players_loaded && s.players.empty()) foot = "Looking for players…";
  else if (s.players.empty()) foot = "No Music Assistant players are online";
  else if (s.offline > 0) foot = esphome::str_sprintf("%d offline player%s hidden", s.offline, s.offline == 1 ? "" : "s");
  panel_label::set_text(s.w.spk_footer, foot);
  detail::show(s.w.spk_footer, !foot.empty());
}

inline void open_picker() {
  auto &s = detail::st();
  if (!s.installed) return;
  render_players();
  detail::show(s.w.spk_scrim, true);
  async_http::fetch(async_http::Slot::MUSIC_PLAYERS, s.base + "/api/music/players", 8192);
}

inline void on_players(int status, const std::string &body) {
  auto &s = detail::st();
  if (status == 200) {
    std::vector<detail::Player> list;
    int offline = 0;
    const bool ok = esphome::json::parse_json(body, [&](JsonObject root) -> bool {
      offline = root["offline"] | 0;
      JsonArray items = root["items"];
    for (JsonObject it : items) {
        list.push_back(detail::Player{it["e"] | "", it["n"] | "", it["st"] | "", it["t"] | "", it["k"] | ""});
        if (list.size() >= 12) break;
      }
      return true;
    });
    if (ok) {
      s.players = std::move(list);
      s.offline = offline;
      s.players_loaded = true;
    }
  } else {
    ESP_LOGW(TAG, "players fetch failed (%d)", status);
    s.players_loaded = true;
  }
  if (!lv_obj_is_hidden(s.w.spk_scrim)) render_players();
}

// After the YAML has stored a new selection: forget the old player's state and read the new one.
inline void selection_changed() {
  auto &s = detail::st();
  s.now = detail::Now{};
  s.st_hold = s.vol_hold = s.sh_hold = s.rp_hold = 0;
  s.seeking = false;
  s.art_url.clear();
  s.art_pic.clear();
  s.art_seq = 0;
  set_art_blank();
  render();
  poll_soon(0);
}

inline void pick(int index) {
  auto &s = detail::st();
  close_picker();
  if (index < 0 || index >= static_cast<int>(s.players.size())) return;
  const auto p = s.players[index];
  if (p.e == entity()) return;
  ESP_LOGI(TAG, "speaker -> %s (%s)", p.e.c_str(), p.n.c_str());
  if (s.cb.pick) s.cb.pick(p.e, p.n);
}

// ---------------------------------------------------------------- lifecycle

// Page change / screen wake: load the library the first time, refresh now playing and the artwork.
inline void on_page_change() {
  auto &s = detail::st();
  if (!s.installed || !s.cb.visible || !s.cb.visible()) return;
  if (!s.loaded && !s.loading) reload();
  poll_soon(0);
  want_art(detail::has_media(s.now) ? s.now.pic : std::string());
}

// Called on Wi-Fi connect: clear pre-network failure cooldowns and reload if Music is on screen.
inline void on_network_ready() {
  auto &s = detail::st();
  s.art_fail_pic.clear();
  s.art_fail_ms = 0;
  if (s.next_browse_retry != 0) s.next_browse_retry = esphome::millis() | 1U;  // retry on the next tick
  if (!s.installed || !s.cb.visible || !s.cb.visible()) return;
  if (!s.loaded && !s.loading) reload();
  if (s.w.spk_scrim != nullptr && !lv_obj_is_hidden(s.w.spk_scrim) && s.players.empty()) {
    async_http::fetch(async_http::Slot::MUSIC_PLAYERS, s.base + "/api/music/players", 8192);
  }
  poll_soon(0);
  want_art(detail::has_media(s.now) ? s.now.pic : std::string());
}

inline void install(const Widgets &w, const Fonts &f, const Callbacks &cb, const std::string &companion_url,
                    const lv_image_dsc_t *blank) {
  auto &s = detail::st();
  s.w = w;
  s.f = f;
  s.cb = cb;
  s.base = companion_url;
  s.blank = blank;
  detail::init_styles();
  // Flex columns for the runtime rows (ESPHome wants YAML children for a YAML layout).
  lv_obj_set_flex_flow(s.w.list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(s.w.list, 0, 0);
  lv_obj_set_flex_flow(s.w.spk_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(s.w.spk_list, 4, 0);
  lv_obj_add_event_cb(s.w.list, list_scrolled, LV_EVENT_SCROLL, nullptr);
  lv_obj_set_ext_click_area(s.w.progress, 14);
  s.installed = true;
  render();
  render_library_header();
}

}  // namespace music_ui

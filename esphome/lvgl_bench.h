// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Optional full-screen redraw benchmark helper (not included in production builds).
// To enable temporarily, uncomment `benchmark: !include packages/benchmark_redraw.yaml`
// in esphome/guition-hub.yaml.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

#include "esp_cpu.h"
#include "esp_heap_caps.h"

#include "esphome/components/lvgl/lvgl_esphome.h"
#include "lvgl_private.h"  // anim list + object class names, for the running-animation report
#include "src/draw/sw/blend/lv_draw_sw_blend_private.h"
#include "src/draw/sw/blend/lv_draw_sw_blend_to_rgb565.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "lvgl_pie_blend.h"

namespace lvgl_bench {

using esphome::lvgl::LvglComponent;

namespace detail {

struct BenchState {
  lv_display_flush_cb_t orig_cb{nullptr};
  lv_display_flush_wait_cb_t orig_wait_cb{nullptr};
  uint64_t flush_us{0};
  uint64_t wait_us{0};
  uint32_t flushes{0};
  // Cycle-counted breakdown inside lv_draw_sw_blend (RGB565)
  uint64_t solid_cyc{0};
  uint64_t opa_cyc{0};
  uint64_t mask_lt8_cyc{0};     // masked color fill with dest_w < 8
  uint64_t mask_8_15_cyc{0};    // masked color fill with 8 <= dest_w < 16
  uint64_t mask_16_31_cyc{0};   // masked color fill with 16 <= dest_w < 32
  uint64_t mask_ge32_cyc{0};    // masked color fill with dest_w >= 32
  uint64_t img_cyc{0};
  uint32_t solid_calls{0};
  uint32_t opa_calls{0};
  uint32_t mask_lt8_calls{0};
  uint32_t mask_8_15_calls{0};
  uint32_t mask_16_31_calls{0};
  uint32_t mask_ge32_calls{0};
  uint32_t img_calls{0};
  uint64_t solid_px{0};
  uint64_t opa_px{0};
  uint64_t mask_lt8_px{0};
  uint64_t mask_8_15_px{0};
  uint64_t mask_16_31_px{0};
  uint64_t mask_ge32_px{0};
  uint64_t img_px{0};
};

inline BenchState &state() {
  static BenchState s{};
  return s;
}

inline void timed_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
  auto &st = state();
  const uint32_t t0 = esphome::micros();
  st.orig_cb(disp, area, px_map);
  st.flush_us += (esphome::micros() - t0);
  st.flushes++;
}

inline void timed_flush_wait_cb(lv_display_t *disp) {
  auto &st = state();
  const uint32_t t0 = esphome::micros();
  if (st.orig_wait_cb != nullptr) {
    st.orig_wait_cb(disp);
  }
  st.wait_us += (esphome::micros() - t0);
}

inline void timed_rgb565_blend_handler(lv_draw_task_t *t, const lv_draw_sw_blend_dsc_t *dsc) {
  auto &st = state();
  lvgl_pie_blend::detail::blend_rgb565(
      t, dsc,
      [&](lv_draw_sw_blend_fill_dsc_t *fill) {
        const uint64_t px = static_cast<uint64_t>(fill->dest_w) * fill->dest_h;
        const uint32_t start = esp_cpu_get_cycle_count();
        lvgl_pie_blend::detail::blend_fill(fill);
        const uint32_t cycles = esp_cpu_get_cycle_count() - start;

        if (fill->mask_buf == nullptr) {
          if (fill->opa >= LV_OPA_MAX) {
            st.solid_cyc += cycles;
            st.solid_calls++;
            st.solid_px += px;
          } else {
            st.opa_cyc += cycles;
            st.opa_calls++;
            st.opa_px += px;
          }
        } else if (fill->dest_w < 8) {
          st.mask_lt8_cyc += cycles;
          st.mask_lt8_calls++;
          st.mask_lt8_px += px;
        } else if (fill->dest_w < 16) {
          st.mask_8_15_cyc += cycles;
          st.mask_8_15_calls++;
          st.mask_8_15_px += px;
        } else if (fill->dest_w < 32) {
          st.mask_16_31_cyc += cycles;
          st.mask_16_31_calls++;
          st.mask_16_31_px += px;
        } else {
          st.mask_ge32_cyc += cycles;
          st.mask_ge32_calls++;
          st.mask_ge32_px += px;
        }
      },
      [&](lv_draw_sw_blend_image_dsc_t *image) {
        const uint32_t start = esp_cpu_get_cycle_count();
        lv_draw_sw_blend_image_to_rgb565(image);
        st.img_cyc += esp_cpu_get_cycle_count() - start;
        st.img_calls++;
        st.img_px += static_cast<uint64_t>(image->dest_w) * image->dest_h;
      });
}

}  // namespace detail

// Times `frames` full redraws of the active screen and splits total time into draw (with blend breakdown) vs flush.
inline std::string benchmark_redraw(LvglComponent *lv, int frames = 5) {
  lv_display_t *disp = lv->get_disp();
  lv_obj_t *scr = lv_screen_active();
  if (disp == nullptr || scr == nullptr || frames <= 0) {
    return "error";
  }

  auto &st = detail::state();
  st = {};
  st.orig_cb = lv_display_get_flush_cb(disp);
  if (st.orig_cb != nullptr) {
    lv_display_set_flush_cb(disp, detail::timed_flush_cb);
  }
  st.orig_wait_cb = disp->flush_wait_cb;
  if (st.orig_wait_cb != nullptr) {
    lv_display_set_flush_wait_cb(disp, detail::timed_flush_wait_cb);
  }

  lv_draw_sw_blend_handler_t prev_blend = lv_draw_sw_get_blend_handler(LV_COLOR_FORMAT_RGB565);
  lv_draw_sw_custom_blend_handler_t blend_h{};
  blend_h.dest_cf = LV_COLOR_FORMAT_RGB565;
  blend_h.handler = detail::timed_rgb565_blend_handler;
  const bool hooked_blend = lv_draw_sw_register_blend_handler(&blend_h);

  uint64_t total_us = 0;
  uint32_t best_us = UINT32_MAX;
  for (int i = 0; i < frames; i++) {
    lv_obj_invalidate(scr);
    const uint32_t t = esphome::micros();
    lv_refr_now(disp);
    const uint32_t d = esphome::micros() - t;
    total_us += d;
    best_us = std::min(best_us, d);
  }

  if (hooked_blend) {
    if (prev_blend != nullptr) {
      lv_draw_sw_custom_blend_handler_t restore_h{};
      restore_h.dest_cf = LV_COLOR_FORMAT_RGB565;
      restore_h.handler = prev_blend;
      lv_draw_sw_register_blend_handler(&restore_h);
    } else {
      lv_draw_sw_unregister_blend_handler(LV_COLOR_FORMAT_RGB565);
    }
  }
  if (st.orig_wait_cb != nullptr) {
    lv_display_set_flush_wait_cb(disp, st.orig_wait_cb);
  }
  if (st.orig_cb != nullptr) {
    lv_display_set_flush_cb(disp, st.orig_cb);
  }

  const uint64_t flush_total_us = st.flush_us + st.wait_us;
  const uint64_t draw_us = total_us > flush_total_us ? (total_us - flush_total_us) : 0;
  const float denom = frames * 1000.0f;
  const float avg_ms = total_us / denom;
  const float best_ms = best_us / 1000.0f;
  const float draw_ms = draw_us / denom;
  const float flush_ms = flush_total_us / denom;
  const float pct_scale = total_us > 0 ? (100.0f / static_cast<float>(total_us)) : 0.0f;

  const float cyc_per_ms = static_cast<float>(CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ) * 1000.0f * frames;
  const float solid_ms = st.solid_cyc / cyc_per_ms;
  const float opa_ms = st.opa_cyc / cyc_per_ms;
  const float mask_lt8_ms = st.mask_lt8_cyc / cyc_per_ms;
  const float mask_8_15_ms = st.mask_8_15_cyc / cyc_per_ms;
  const float mask_16_31_ms = st.mask_16_31_cyc / cyc_per_ms;
  const float mask_ge32_ms = st.mask_ge32_cyc / cyc_per_ms;
  const float mask_all_ms = mask_lt8_ms + mask_8_15_ms + mask_16_31_ms + mask_ge32_ms;
  const float img_ms = st.img_cyc / cyc_per_ms;
  const float blend_total_ms = solid_ms + opa_ms + mask_all_ms + img_ms;
  const float other_draw_ms = draw_ms > blend_total_ms ? (draw_ms - blend_total_ms) : 0.0f;

  ESP_LOGI("bench",
           "Full redraw (%d frames, %.1f bands/frame): avg %.1f ms (best %.1f) | "
           "draw %.1f ms (%.0f%%), flush %.1f ms [sub %.1f + wait %.1f] (%.0f%%)",
           frames, st.flushes / static_cast<float>(frames),
           avg_ms, best_ms,
           draw_ms, draw_us * pct_scale,
           flush_ms, st.flush_us / denom, st.wait_us / denom, flush_total_us * pct_scale);
  ESP_LOGI("bench",
           "Draw split (%.1f ms): blend=%.1f ms [solid=%.1f (%lu/f, %.2fMpx), opa=%.1f (%lu/f, %.2fMpx), "
           "mask_all=%.1f, img=%.1f (%lu/f, %.2fMpx)] | non-blend=%.1f ms",
           draw_ms, blend_total_ms,
           solid_ms, static_cast<unsigned long>(st.solid_calls / frames), st.solid_px / (frames * 1e6f),
           opa_ms, static_cast<unsigned long>(st.opa_calls / frames), st.opa_px / (frames * 1e6f),
           mask_all_ms, img_ms, static_cast<unsigned long>(st.img_calls / frames), st.img_px / (frames * 1e6f),
           other_draw_ms);
  ESP_LOGI("bench",
           "Mask buckets: <8=%.2fms (%lu/f, %.3fMpx) | 8..15=%.2fms (%lu/f, %.3fMpx) | "
           "16..31=%.2fms (%lu/f, %.3fMpx) | >=32=%.2fms (%lu/f, %.3fMpx)",
           mask_lt8_ms, static_cast<unsigned long>(st.mask_lt8_calls / frames), st.mask_lt8_px / (frames * 1e6f),
           mask_8_15_ms, static_cast<unsigned long>(st.mask_8_15_calls / frames), st.mask_8_15_px / (frames * 1e6f),
           mask_16_31_ms, static_cast<unsigned long>(st.mask_16_31_calls / frames), st.mask_16_31_px / (frames * 1e6f),
           mask_ge32_ms, static_cast<unsigned long>(st.mask_ge32_calls / frames), st.mask_ge32_px / (frames * 1e6f));

  return esphome::str_sprintf("%.0f ms (draw %.0f [blend %.0f], flush %.0f)", avg_ms, draw_ms, blend_total_ms,
                              flush_ms);
}

namespace detail {

struct FrameStats {
  uint32_t start_us{0};
  uint32_t frames{0};
  uint64_t total_us{0};
  uint32_t max_us{0};
};

inline FrameStats &frame_stats() {
  static FrameStats s{};
  return s;
}

inline void refr_event_cb(lv_event_t *e) {
  auto &fs = frame_stats();
  if (lv_event_get_code(e) == LV_EVENT_REFR_START) {
    fs.start_us = esphome::micros();
  } else if (fs.start_us != 0) {
    const uint32_t d = esphome::micros() - fs.start_us;
    fs.frames++;
    fs.total_us += d;
    fs.max_us = std::max(fs.max_us, d);
    fs.start_us = 0;
  }
}

inline float screen_redraw_ms(lv_display_t *disp, int frames = 5) {
  lv_refr_now(disp);
  uint64_t total = 0;
  for (int i = 0; i < frames; i++) {
    lv_obj_invalidate(lv_screen_active());
    const uint32_t t = esphome::micros();
    lv_refr_now(disp);
    total += esphome::micros() - t;
  }
  return total / (frames * 1000.0f);
}

// Full redraw time of one tile (shown without animation), averaged over `frames`.
inline float tile_redraw_ms(lv_display_t *disp, lv_obj_t *tileview, lv_obj_t *tile, int frames) {
  lv_tileview_set_tile(tileview, tile, LV_ANIM_OFF);
  return screen_redraw_ms(disp, frames);
}

}  // namespace detail

// Full-redraw cost of every tile in the tileview, then the frame rate of animated slides between neighbours
// (driving LVGL's timers directly, as the main loop would). Results are logged; returns a short summary.
struct Page {
  lv_obj_t *tile;
  const char *name;
};

template<size_t N>
inline std::string benchmark_pages(LvglComponent *lv, lv_obj_t *tileview, const Page (&pages)[N]) {
  lv_display_t *disp = lv->get_disp();
  if (disp == nullptr || tileview == nullptr) {
    return "error";
  }
  lv_obj_t *const original = lv_tileview_get_tile_active(tileview);
  std::string summary;

  for (const auto &page : pages) {
    const float ms = detail::tile_redraw_ms(disp, tileview, page.tile, 5);
    ESP_LOGI("bench", "Page %-8s full redraw %.1f ms", page.name, ms);
    summary += esphome::str_sprintf("%s %.0f ", page.name, ms);
  }

  // Animations that are always running cost redraws even when nothing changes on screen.
  {
    lv_anim_t *anim = static_cast<lv_anim_t *>(lv_ll_get_head(&LV_GLOBAL_DEFAULT()->anim_state.anim_ll));
    while (anim != nullptr) {
      const char *cls = "?";
      lv_obj_t *obj = static_cast<lv_obj_t *>(anim->var);
      if (obj != nullptr && lv_obj_is_valid(obj)) {
        cls = lv_obj_get_class(obj)->name ? lv_obj_get_class(obj)->name : "obj";
      }
      ESP_LOGI("bench", "Running animation: var %p (%s), duration %ld ms, repeat %lu", anim->var, cls,
               static_cast<long>(anim->duration), static_cast<unsigned long>(anim->repeat_cnt));
      anim = static_cast<lv_anim_t *>(lv_ll_get_next(&LV_GLOBAL_DEFAULT()->anim_state.anim_ll, anim));
    }
  }
  auto &fs = detail::frame_stats();
  lv_display_add_event_cb(disp, detail::refr_event_cb, LV_EVENT_REFR_START, nullptr);
  lv_display_add_event_cb(disp, detail::refr_event_cb, LV_EVENT_REFR_READY, nullptr);
  summary += "| slides fps:";
  // Sweep the page order and then return from the last page to the first.
  for (size_t from = 0; from < N; from++) {
    const size_t to = (from + 1) % N;
    lv_tileview_set_tile(tileview, pages[from].tile, LV_ANIM_OFF);
    lv_refr_now(disp);
    fs = detail::FrameStats{};
    const uint32_t t0 = esphome::millis();
    lv_tileview_set_tile(tileview, pages[to].tile, LV_ANIM_ON);
    // Until the tileview's own scroll animation ends (other animations may run forever).
    while (esphome::millis() - t0 < 1500) {
      lv_timer_handler();
      esphome::App.feed_wdt();
      if (lv_anim_get(tileview, nullptr) == nullptr) {
        lv_timer_handler();
        break;
      }
      esphome::delay(1);
    }
    const uint32_t dur = esphome::millis() - t0;
    const float avg = fs.frames ? fs.total_us / (fs.frames * 1000.0f) : 0.0f;
    const float fps = dur ? fs.frames * 1000.0f / dur : 0.0f;
    ESP_LOGI("bench", "Slide %s -> %s: %lu frames in %lu ms = %.1f fps (frame avg %.1f ms, max %.1f ms)",
             pages[from].name, pages[to].name, static_cast<unsigned long>(fs.frames), static_cast<unsigned long>(dur), fps,
             avg, fs.max_us / 1000.0f);
    summary += esphome::str_sprintf(" %.0f", fps);
  }
  lv_display_remove_event_cb_with_user_data(disp, detail::refr_event_cb, nullptr);
  if (original != nullptr) lv_tileview_set_tile(tileview, original, LV_ANIM_OFF);
  return summary;
}

namespace detail {

inline void for_each_obj(lv_obj_t *obj, void (*fn)(lv_obj_t *)) {
  fn(obj);
  const uint32_t n = lv_obj_get_child_count(obj);
  for (uint32_t i = 0; i < n; i++) {
    for_each_obj(lv_obj_get_child(obj, i), fn);
  }
}

}  // namespace detail

// DESTRUCTIVE experiment (restart the panel afterwards): strips style features from the whole screen one step at
// a time and logs the Home page redraw time after each, to show what a frame's draw time is spent on.
inline std::string benchmark_style_costs(LvglComponent *lv, lv_obj_t *tileview, lv_obj_t *home) {
  lv_display_t *disp = lv->get_disp();
  if (disp == nullptr || tileview == nullptr || home == nullptr) {
    return "error";
  }
  ESP_LOGI("bench", "Internal RAM: %u KB free, largest block %u KB; PSRAM free %u KB",
           (unsigned) (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
           (unsigned) (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
           (unsigned) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
  lv_tileview_set_tile(tileview, home, LV_ANIM_OFF);
  lv_obj_t *scr = lv_screen_active();
  std::string out;
  auto step = [&](const char *name) {
    const float ms = detail::screen_redraw_ms(disp);
    ESP_LOGI("bench", "Home redraw %-28s %.1f ms", name, ms);
    out += esphome::str_sprintf("%s %.0f; ", name, ms);
  };
  step("as is");
  detail::for_each_obj(scr, [](lv_obj_t *o) { lv_obj_set_style_border_width(o, 0, 0); });
  step("- borders");
  detail::for_each_obj(scr, [](lv_obj_t *o) { lv_obj_set_style_radius(o, 0, 0); });
  step("- rounded corners");
  detail::for_each_obj(scr, [](lv_obj_t *o) {
    if (lv_obj_check_type(o, &lv_label_class)) lv_obj_set_hidden(o, true);
  });
  step("- text");
  detail::for_each_obj(scr, [](lv_obj_t *o) {
#if LV_USE_ARC
    if (lv_obj_check_type(o, &lv_arc_class)) lv_obj_set_hidden(o, true);
#endif
    if (lv_obj_check_type(o, &lv_bar_class) ||
        lv_obj_check_type(o, &lv_slider_class) || lv_obj_check_type(o, &lv_image_class))
      lv_obj_set_hidden(o, true);
  });
  step("- arcs/bars/sliders/images");
  detail::for_each_obj(scr, [](lv_obj_t *o) {
    if (o != lv_screen_active()) lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
  });
  step("- all backgrounds but screen");
  ESP_LOGW("bench", "Style experiment done; restart the panel to restore the UI");
  return out;
}

namespace detail {

struct DirtyProbeState {
  bool active{false};
  lv_display_t *disp{nullptr};
  lv_display_flush_cb_t orig_flush_cb{nullptr};
  lv_timer_t *done_timer{nullptr};
  void (*on_done)(const std::string &){nullptr};
  uint32_t start_ms{0};
  uint32_t frame_t0_us{0};
  uint64_t frame_px{0};
  uint32_t frame_flushes{0};
  lv_area_t frame_bbox{0, 0, 0, 0};
  uint32_t frames{0};
  uint32_t full_frames{0};
  uint32_t partial_frames{0};
  uint64_t total_px{0};
  uint64_t total_flushes{0};
  uint64_t total_refr_us{0};
  uint32_t max_frame_us{0};
  uint64_t max_frame_px{0};
};

inline DirtyProbeState &dirty_state() {
  static DirtyProbeState s{};
  return s;
}

inline void dirty_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
  auto &dp = dirty_state();
  const int32_t w = lv_area_get_width(area);
  const int32_t h = lv_area_get_height(area);
  if (w > 0 && h > 0) {
    dp.frame_px += static_cast<uint64_t>(w) * h;
    if (dp.frame_flushes == 0) {
      dp.frame_bbox = *area;
    } else {
      dp.frame_bbox.x1 = std::min(dp.frame_bbox.x1, area->x1);
      dp.frame_bbox.y1 = std::min(dp.frame_bbox.y1, area->y1);
      dp.frame_bbox.x2 = std::max(dp.frame_bbox.x2, area->x2);
      dp.frame_bbox.y2 = std::max(dp.frame_bbox.y2, area->y2);
    }
    dp.frame_flushes++;
  }
  dp.orig_flush_cb(disp, area, px_map);
}

inline void dirty_refr_event_cb(lv_event_t *e) {
  auto &dp = dirty_state();
  if (lv_event_get_code(e) == LV_EVENT_REFR_START) {
    dp.frame_t0_us = esphome::micros();
    dp.frame_px = 0;
    dp.frame_flushes = 0;
  } else if (dp.frame_t0_us != 0) {
    const uint32_t dt_us = esphome::micros() - dp.frame_t0_us;
    dp.frame_t0_us = 0;
    if (dp.frame_flushes > 0) {
      dp.frames++;
      dp.total_px += dp.frame_px;
      dp.total_flushes += dp.frame_flushes;
      dp.total_refr_us += dt_us;
      dp.max_frame_us = std::max(dp.max_frame_us, dt_us);
      dp.max_frame_px = std::max(dp.max_frame_px, dp.frame_px);
      constexpr uint64_t FULL_THRESH_PX = (1280ULL * 800ULL * 80ULL) / 100ULL;
      const bool is_full = dp.frame_px >= FULL_THRESH_PX;
      if (is_full) dp.full_frames++;
      else dp.partial_frames++;
      if (is_full || dp.frame_px >= 100000ULL) {
        ESP_LOGI("bench",
                 "Dirty frame #%lu (%s): %lu flushes, %.3f Mpx, bbox (%ld,%ld)-(%ld,%ld), %.1f ms",
                 static_cast<unsigned long>(dp.frames), is_full ? "FULL" : "LARGE",
                 static_cast<unsigned long>(dp.frame_flushes), dp.frame_px / 1e6f,
                 static_cast<long>(dp.frame_bbox.x1), static_cast<long>(dp.frame_bbox.y1),
                 static_cast<long>(dp.frame_bbox.x2), static_cast<long>(dp.frame_bbox.y2),
                 dt_us / 1000.0f);
      }
    }
  }
}

inline void stop_dirty_probe_internal(bool publish) {
  auto &dp = dirty_state();
  if (!dp.active) return;
  if (dp.disp != nullptr) {
    lv_display_remove_event_cb_with_user_data(dp.disp, dirty_refr_event_cb, nullptr);
    if (dp.orig_flush_cb != nullptr && lv_display_get_flush_cb(dp.disp) == dirty_flush_cb) {
      lv_display_set_flush_cb(dp.disp, dp.orig_flush_cb);
    }
  }
  if (dp.done_timer != nullptr) {
    lv_timer_delete(dp.done_timer);
    dp.done_timer = nullptr;
  }
  dp.active = false;
  const float win_s = (esphome::millis() - dp.start_ms) / 1000.0f;
  const float avg_kpx = dp.frames ? (dp.total_px / (dp.frames * 1000.0f)) : 0.0f;
  const float total_mpx = dp.total_px / 1e6f;
  const float total_ms = dp.total_refr_us / 1000.0f;
  std::string summary = esphome::str_sprintf(
      "%lu f (%.0fs): %lu full / %lu partial, %.2f Mpx (avg %.0f kpx/f), refr %.0f ms",
      static_cast<unsigned long>(dp.frames), win_s,
      static_cast<unsigned long>(dp.full_frames), static_cast<unsigned long>(dp.partial_frames),
      total_mpx, avg_kpx, total_ms);
  ESP_LOGI("bench", "Dirty probe done: %s | max frame %.1f ms / %.3f Mpx",
           summary.c_str(), dp.max_frame_us / 1000.0f, dp.max_frame_px / 1e6f);
  auto *cb = dp.on_done;
  dp.on_done = nullptr;
  if (publish && cb != nullptr) {
    cb(summary);
  }
}

inline void dirty_timer_cb(lv_timer_t * /*t*/) { stop_dirty_probe_internal(true); }

}  // namespace detail

// Non-blocking dirty-region monitor over `window_ms` so App.loop(), HA updates, and swipes run normally.
inline std::string benchmark_dirty_regions(LvglComponent *lv, uint32_t window_ms,
                                           void (*on_done)(const std::string &)) {
  lv_display_t *disp = lv ? lv->get_disp() : nullptr;
  if (disp == nullptr) return "error";
  detail::stop_dirty_probe_internal(false);
  auto &dp = detail::dirty_state();
  dp = {};
  dp.active = true;
  dp.disp = disp;
  dp.on_done = on_done;
  dp.start_ms = esphome::millis();
  dp.orig_flush_cb = lv_display_get_flush_cb(disp);
  if (dp.orig_flush_cb == nullptr) {
    dp.active = false;
    return "error";
  }
  lv_display_set_flush_cb(disp, detail::dirty_flush_cb);
  lv_display_add_event_cb(disp, detail::dirty_refr_event_cb, LV_EVENT_REFR_START, nullptr);
  lv_display_add_event_cb(disp, detail::dirty_refr_event_cb, LV_EVENT_REFR_READY, nullptr);
  dp.done_timer = lv_timer_create(detail::dirty_timer_cb, window_ms, nullptr);
  if (dp.done_timer != nullptr) {
    lv_timer_set_repeat_count(dp.done_timer, 1);
  }
  ESP_LOGI("bench", "Dirty probe started (%lu ms)", static_cast<unsigned long>(window_ms));
  return esphome::str_sprintf("measuring %lus...", static_cast<unsigned long>(window_ms / 1000));
}

}  // namespace lvgl_bench

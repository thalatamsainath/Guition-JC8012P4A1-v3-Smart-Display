// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// 60 fps snapshot-based page-slide & 1:1 finger-tracking drag compositor for Guition JC8012P4A1 (ESP32-P4).
//
// Why this hits locked 60 fps (vs ~22 fps on LVGL's live lv_tileview drag):
//   - Our native MIPI-DSI framebuffer (dpi_fb) is 800x1280 portrait RGB565, where landscape X
//     (0..1279) is the ROW index and landscape Y (0..799) is column (799 - ly).
//   - A horizontal landscape page slide is therefore a PURE VERTICAL SHIFT in dpi_fb: zero 90°
//     rotation, zero widget-tree traversal, zero text rasterization during the drag or glide!
//   - Raw 2D-DMA memory-to-memory (DMA2D_TRIG_PERIPH_M2M, 128-byte AXI bursts) composites a full
//     720x1280 content frame in ~11 ms (leaving ~5.6 ms headroom per 60 Hz frame):
//       * Tab taps (go_to): smooth ~320 ms cubic ease-out glide at 60.0 fps.
//       * Finger drags: 1:1 live tracking at touch cadence (16 ms) with zero Core 1 blocking,
//         followed by a velocity-aware 60.0 fps spring commit (>=25% dragged or fast flick)
//         or smooth snap-back if released early.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>

#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_private/dma2d.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esphome/core/log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "panel_task.h"
#include "hal/cache_hal.h"
#include "hal/cache_ll.h"
#include "hal/dma2d_ll.h"
#include "hal/dma2d_types.h"
#include "lvgl.h"
#include "lvgl_rotation.h"
#include "soc/dma2d_channel.h"

namespace page_slide {

namespace detail {

static const char *const TAG = "page_slide";
constexpr int NUM_PAGES = 6;
constexpr int NUM_MODALS = 16;
constexpr uint32_t CONTENT_X = 0;
constexpr uint32_t CONTENT_W = 720;  // landscape y = 80..799
constexpr uint32_t TOPBAR_X = 720;
constexpr uint32_t TOPBAR_W = 80;    // landscape y = 0..79
constexpr int64_t DURATION_US = 333340;     // ~320 ms wall-clock for tab-tap slides (19 frames @ 60.0 Hz)
constexpr int64_t FRAME_PERIOD_US = 16667;  // 60.0 Hz
constexpr uint32_t DMA2D_TIMEOUT_MS = 30;

// Interactive drag thresholds
constexpr int32_t DRAG_ENGAGE_PX = 24;       // horizontal movement to lock into page drag
constexpr int32_t DRAG_VERT_CANCEL_PX = 20;  // vertical movement that hands off to native list scroll
constexpr uint32_t DRAG_COMMIT_PX = 320;     // >= 25% of 1280 px commits page change
constexpr float DRAG_FLICK_VEL_PX_S = 450.0f;
constexpr float DRAG_CANCEL_VEL_PX_S = -350.0f;
constexpr float OVERSCROLL_COEFF = 0.45f;
constexpr float OVERSCROLL_MAX_PX = 200.0f;
constexpr uint32_t OVERSCROLL_STRIP_PX = 208;  // >= OVERSCROLL_MAX_PX, multiple of 16
constexpr int64_t DRAG_STUCK_TIMEOUT_US = 2500000;  // auto-release if touch stays frozen mid-drag

enum class TaskMode : uint8_t {
  IDLE = 0,
  ANIM = 1,  // timed ease-out from anim_start_off -> anim_end_off
  DRAG = 2,  // live 1:1 tracking of drag_target_off until drag_release_pending -> spring settle
};

// Kept in internal SRAM so DMA2D ISR callbacks are always IRAM/internal-RAM safe.
struct Dma2dCtx {
  dma2d_pool_handle_t pool{nullptr};
  dma2d_descriptor_t *tx_desc{nullptr};
  dma2d_descriptor_t *rx_desc{nullptr};
  dma2d_trans_t *trans_desc{nullptr};
  size_t desc_mem_size{0};
  dma2d_trans_config_t trans_conf{};
  SemaphoreHandle_t done_sem{nullptr};
};

struct RuntimeState {
  lv_obj_t *tv{nullptr};
  lv_obj_t *tiles[NUM_PAGES]{};
  lv_obj_t *modals[NUM_MODALS]{};
  lv_indev_t *pointer_indev{nullptr};
  uint16_t *dpi_fb{nullptr};
  uint16_t *snap_a{nullptr};
  uint16_t *snap_b{nullptr};
  uint32_t fb_w{0};
  uint32_t fb_h{0};
  size_t fb_bytes{0};

  Dma2dCtx *dma{nullptr};
  bool dma_ready{false};

  TaskHandle_t task{nullptr};
  SemaphoreHandle_t idle_sem{nullptr};  // taken while Core 0 is animating/dragging; given when idle
  std::atomic<bool> running{false};
  std::atomic<bool> cancel{false};
  std::atomic<bool> just_finished{false};

  // Shared Core 1 -> Core 0 motion parameters
  std::atomic<uint8_t> task_mode{static_cast<uint8_t>(TaskMode::IDLE)};
  std::atomic<uint32_t> drag_target_off{0};
  std::atomic<bool> drag_release_pending{false};
  std::atomic<bool> drag_committed{false};
  std::atomic<uint32_t> anim_start_off{0};
  std::atomic<uint32_t> anim_end_off{0};
  std::atomic<int64_t> anim_duration_us{DURATION_US};

  // Set by Core 1 while Core 0 is idle, read by Core 0.
  int from_idx{0};
  int to_idx{0};
  int dir{1};  // +1 = slide left (incoming from right), -1 = slide right (incoming from left)

  // Core 1-only interactive touch-drag tracking state
  bool touch_was_pressed{false};
  bool drag_eligible{false};
  bool drag_decided{false};
  bool dragging{false};
  bool drag_overscroll{false};
  lv_point_t drag_start_pt{0, 0};
  int32_t drag_prev_x{0};
  int64_t drag_prev_us{0};
  int64_t drag_last_move_us{0};
  float drag_vel_px_s{0.0f};
  uint32_t drag_last_off{0};
  int drag_cur_idx{0};
  int drag_target_idx{0};
  int drag_dir{1};
  int settled_target_idx{0};
  bool topbar_dirty_after_drag{false};

  portMUX_TYPE stats_mux = portMUX_INITIALIZER_UNLOCKED;
  char stats_buf[96]{"idle"};
  bool installed{false};
  bool suppress_value_event{false};
};

inline RuntimeState &state() {
  static RuntimeState s{};
  return s;
}

inline void publish_stats(RuntimeState &st, const char (&stats)[96]) {
  portENTER_CRITICAL(&st.stats_mux);
  std::memcpy(st.stats_buf, stats, sizeof(stats));
  portEXIT_CRITICAL(&st.stats_mux);
}

inline bool IRAM_ATTR dma2d_done_cb(dma2d_channel_handle_t /*chan*/, dma2d_event_data_t * /*edata*/, void *user_data) {
  auto *ctx = static_cast<Dma2dCtx *>(user_data);
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(ctx->done_sem, &woken);
  return woken == pdTRUE;
}

inline bool IRAM_ATTR dma2d_job_picked_cb(uint32_t num_chans, const dma2d_trans_channel_info_t *chans,
                                          void *user_data) {
  auto *ctx = static_cast<Dma2dCtx *>(user_data);
  dma2d_channel_handle_t tx_chan = nullptr;
  dma2d_channel_handle_t rx_chan = nullptr;
  for (uint32_t i = 0; i < num_chans; i++) {
    if (chans[i].dir == DMA2D_CHANNEL_DIRECTION_TX) {
      tx_chan = chans[i].chan;
    } else if (chans[i].dir == DMA2D_CHANNEL_DIRECTION_RX) {
      rx_chan = chans[i].chan;
    }
  }

  // dma2d_connect sets max 128-byte AXI burst and DMA2D_MACRO_BLOCK_SIZE_NONE by default.
  dma2d_trigger_t trig{};
  trig.periph = DMA2D_TRIG_PERIPH_M2M;
  trig.periph_sel_id = SOC_DMA2D_TRIG_PERIPH_M2M_TX;
  dma2d_connect(tx_chan, &trig);
  trig.periph_sel_id = SOC_DMA2D_TRIG_PERIPH_M2M_RX;
  dma2d_connect(rx_chan, &trig);

  dma2d_rx_event_callbacks_t cbs{};
  cbs.on_recv_eof = dma2d_done_cb;
  dma2d_register_rx_event_callbacks(rx_chan, &cbs, ctx);

  dma2d_set_desc_addr(tx_chan, reinterpret_cast<intptr_t>(ctx->tx_desc));
  dma2d_set_desc_addr(rx_chan, reinterpret_cast<intptr_t>(ctx->rx_desc));
  dma2d_start(tx_chan);
  dma2d_start(rx_chan);
  return false;
}

// CPU row-copy fallback if DMA2D is unavailable or times out.
inline void blit_rect_cpu(const uint16_t *src, uint16_t *dst, uint32_t fb_w, uint32_t x, uint32_t src_y,
                          uint32_t dst_y, uint32_t w, uint32_t h) {
  const size_t row_bytes = static_cast<size_t>(w) * sizeof(uint16_t);
  esp_cache_msync(const_cast<uint16_t *>(src + static_cast<size_t>(src_y) * fb_w),
                  static_cast<size_t>(h) * fb_w * sizeof(uint16_t),
                  ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  for (uint32_t r = 0; r < h; r++) {
    std::memcpy(dst + static_cast<size_t>(dst_y + r) * fb_w + x,
                src + static_cast<size_t>(src_y + r) * fb_w + x, row_bytes);
  }
  esp_cache_msync(dst + static_cast<size_t>(dst_y) * fb_w, static_cast<size_t>(h) * fb_w * sizeof(uint16_t),
                  ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

// Raw 2D-DMA M2M rectangle copy between two 800x1280 PSRAM RGB565 buffers (no per-frame cache sync!).
inline void blit_rect_dma2d(RuntimeState &st, const uint16_t *src, uint16_t *dst, uint32_t x, uint32_t src_y,
                            uint32_t dst_y, uint32_t w, uint32_t h) {
  if (w == 0 || h == 0) {
    return;
  }

  if (st.dma_ready && st.dma != nullptr) {
    Dma2dCtx *ctx = st.dma;
    dma2d_descriptor_t *tx = ctx->tx_desc;
    dma2d_descriptor_t *rx = ctx->rx_desc;

    auto prepare = [&](dma2d_descriptor_t *descriptor, uint16_t *buffer, uint32_t y) {
      descriptor->buffer = buffer;
      descriptor->next = nullptr;
      descriptor->dma2d_en = 1;
      descriptor->suc_eof = 1;
      descriptor->err_eof = 0;
      descriptor->ha_length = st.fb_w;
      descriptor->va_size = st.fb_h;
      descriptor->hb_length = w;
      descriptor->vb_size = h;
      descriptor->x = x;
      descriptor->y = y;
      descriptor->pbyte = DMA2D_DESCRIPTOR_PBYTE_2B0_PER_PIXEL;
      descriptor->mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE;
      descriptor->owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA;
    };
    prepare(tx, const_cast<uint16_t *>(src), src_y);
    prepare(rx, dst, dst_y);

    esp_cache_msync(tx, ctx->desc_mem_size, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    esp_cache_msync(rx, ctx->desc_mem_size, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);

    xSemaphoreTake(ctx->done_sem, 0);
    if (dma2d_enqueue(ctx->pool, &ctx->trans_conf, ctx->trans_desc) == ESP_OK) {
      if (xSemaphoreTake(ctx->done_sem, pdMS_TO_TICKS(DMA2D_TIMEOUT_MS)) == pdTRUE) {
        return;
      }
      bool need_yield = false;
      if (dma2d_dequeue(ctx->pool, ctx->trans_desc) != ESP_OK) {
        dma2d_force_end(ctx->trans_desc, &need_yield);
      }
      ESP_LOGW(TAG, "DMA2D M2M timeout (%lux%lu)", static_cast<unsigned long>(w), static_cast<unsigned long>(h));
    }
  }

  blit_rect_cpu(src, dst, st.fb_w, x, src_y, dst_y, w, h);
}

inline void composite_offset(RuntimeState &st, uint32_t off) {
  const uint32_t h_full = st.fb_h;
  if (off == 0) {
    blit_rect_dma2d(st, st.snap_a, st.dpi_fb, CONTENT_X, 0, 0, CONTENT_W, h_full);
    return;
  }
  if (off >= h_full) {
    blit_rect_dma2d(st, st.snap_b, st.dpi_fb, CONTENT_X, 0, 0, CONTENT_W, h_full);
    return;
  }
  if (st.dir > 0) {
    // Slide left: outgoing snap_a shifts left [off..h_full) -> [0..h_full-off), incoming snap_b enters right.
    blit_rect_dma2d(st, st.snap_a, st.dpi_fb, CONTENT_X, off, 0, CONTENT_W, h_full - off);
    blit_rect_dma2d(st, st.snap_b, st.dpi_fb, CONTENT_X, 0, h_full - off, CONTENT_W, off);
  } else {
    // Slide right: incoming snap_b enters left [h_full-off..h_full) -> [0..off), outgoing snap_a shifts right.
    blit_rect_dma2d(st, st.snap_b, st.dpi_fb, CONTENT_X, h_full - off, 0, CONTENT_W, off);
    blit_rect_dma2d(st, st.snap_a, st.dpi_fb, CONTENT_X, 0, off, CONTENT_W, h_full - off);
  }
}

// Run a 60.0 Hz cubic ease-out animation from start_off -> end_off over duration_us on Core 0.
inline bool run_ease_anim(RuntimeState &st, uint32_t start_off, uint32_t end_off, int64_t duration_us,
                          uint32_t &frames_out, int64_t &blit_sum_us_out, int64_t &total_us_out) {
  const bool use_vsync = lvgl_rotation::has_frame_sync();
  int64_t t0 = esp_timer_get_time();
  uint32_t frames = 0;
  int64_t blit_sum_us = 0;
  uint32_t last_off = start_off;

  if (start_off == end_off) {
    if (use_vsync) {
      lvgl_rotation::wait_frame_sync(25);
      if (st.cancel.load(std::memory_order_acquire)) return true;
    }
    const int64_t b0 = esp_timer_get_time();
    composite_offset(st, end_off);
    blit_sum_us += (esp_timer_get_time() - b0);
    frames = 1;
    frames_out = frames;
    blit_sum_us_out = blit_sum_us;
    total_us_out = std::max<int64_t>(1, esp_timer_get_time() - t0);
    return false;
  }

  const float delta = static_cast<float>(static_cast<int32_t>(end_off) - static_cast<int32_t>(start_off));
  for (;;) {
    if (st.cancel.load(std::memory_order_acquire)) {
      return true;
    }

    bool synced = false;
    if (use_vsync) {
      synced = lvgl_rotation::wait_frame_sync(25);
      if (st.cancel.load(std::memory_order_acquire)) {
        return true;
      }
      if (frames == 0) {
        t0 = esp_timer_get_time();
      }
    }

    // Advance by +FRAME_PERIOD_US so frame 1 immediately shows motion instead of re-blitting start_off.
    const int64_t elapsed = (esp_timer_get_time() - t0) + FRAME_PERIOD_US;
    float progress = elapsed >= duration_us ? 1.0f : static_cast<float>(elapsed) / static_cast<float>(duration_us);
    if (progress < 0.0f) progress = 0.0f;
    if (progress > 1.0f) progress = 1.0f;

    const float inv = 1.0f - progress;
    const float ease = 1.0f - inv * inv * inv;
    const int32_t raw = static_cast<int32_t>(std::lround(static_cast<float>(start_off) + delta * ease));
    const uint32_t off = progress >= 1.0f
                             ? end_off
                             : static_cast<uint32_t>(std::max<int32_t>(0, std::min<int32_t>(st.fb_h, raw)));

    if (off != last_off || frames == 0) {
      const int64_t b0 = esp_timer_get_time();
      composite_offset(st, off);
      blit_sum_us += (esp_timer_get_time() - b0);
      frames++;
      last_off = off;
    }

    if (progress >= 1.0f) {
      break;
    }

    if (!synced) {
      // Fallback timer pacing (~60.0 Hz) if VSYNC callback isn't available or timed out.
      const int64_t target_next = t0 + static_cast<int64_t>(frames) * FRAME_PERIOD_US;
      int64_t rem_us = target_next - esp_timer_get_time();
      if (rem_us >= 1500) {
        vTaskDelay(pdMS_TO_TICKS(static_cast<uint32_t>((rem_us - 500) / 1000)));
        rem_us = target_next - esp_timer_get_time();
      }
      if (rem_us > 0 && rem_us < 2000) {
        esp_rom_delay_us(static_cast<uint32_t>(rem_us));
      } else if (rem_us <= 0) {
        taskYIELD();
      }
    }
  }

  if (last_off != end_off) {
    if (use_vsync) {
      lvgl_rotation::wait_frame_sync(25);
      if (st.cancel.load(std::memory_order_acquire)) return true;
    }
    const int64_t b0 = esp_timer_get_time();
    composite_offset(st, end_off);
    blit_sum_us += (esp_timer_get_time() - b0);
    frames++;
  }

  frames_out = frames;
  blit_sum_us_out = blit_sum_us;
  total_us_out = std::max<int64_t>(1, esp_timer_get_time() - t0);
  return false;
}

inline void slide_task_fn(void * /*arg*/) {
  auto &st = state();
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const auto mode = static_cast<TaskMode>(st.task_mode.load(std::memory_order_acquire));
    if (mode == TaskMode::IDLE) {
      continue;
    }

    bool cancelled = false;
    uint32_t frames = 0;
    int64_t blit_sum_us = 0;
    int64_t total_us = 1;

    if (mode == TaskMode::ANIM) {
      const uint32_t s_off = st.anim_start_off.load(std::memory_order_acquire);
      const uint32_t e_off = st.anim_end_off.load(std::memory_order_acquire);
      const int64_t dur = st.anim_duration_us.load(std::memory_order_acquire);
      cancelled = run_ease_anim(st, s_off, e_off, dur, frames, blit_sum_us, total_us);
      if (!cancelled) {
        esp_cache_msync(st.dpi_fb, st.fb_bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
        const float fps = static_cast<float>(frames) * 1e6f / static_cast<float>(total_us);
        const float avg_blit_ms = frames > 0 ? (static_cast<float>(blit_sum_us) / (frames * 1000.0f)) : 0.0f;
        char stats[sizeof(st.stats_buf)]{};
        snprintf(stats, sizeof(stats), "%.1f fps (%lu f in %ld ms, blit %.1f ms)", fps,
                 static_cast<unsigned long>(frames), static_cast<long>(total_us / 1000), avg_blit_ms);
        publish_stats(st, stats);
        ESP_LOGI(TAG, "Slide %d->%d: %s", st.from_idx, st.to_idx, stats);
      }
    } else if (mode == TaskMode::DRAG) {
      // Phase 1: 1:1 live finger tracking while finger is down.
      uint32_t last_off = UINT32_MAX;
      uint32_t drag_frames = 0;
      int64_t drag_blit_us = 0;

      for (;;) {
        if (st.cancel.load(std::memory_order_acquire)) {
          cancelled = true;
          break;
        }
        uint32_t cur_target = st.drag_target_off.load(std::memory_order_acquire);
        if (cur_target != last_off) {
          if (lvgl_rotation::has_frame_sync()) {
            lvgl_rotation::wait_frame_sync(25);
            if (st.cancel.load(std::memory_order_acquire)) {
              cancelled = true;
              break;
            }
            cur_target = st.drag_target_off.load(std::memory_order_acquire);
          }
          const int64_t b0 = esp_timer_get_time();
          composite_offset(st, cur_target);
          drag_blit_us += (esp_timer_get_time() - b0);
          drag_frames++;
          last_off = cur_target;
        }
        if (st.drag_release_pending.load(std::memory_order_acquire)) {
          break;
        }
        // Sleep until Core 1 delivers the next 16 ms touch sample or release signal.
        if (st.drag_target_off.load(std::memory_order_acquire) == last_off &&
            !st.drag_release_pending.load(std::memory_order_acquire)) {
          ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));
        }
      }

      // Phase 2: 60.0 fps spring settle to commit (1280) or snap-back (0).
      if (!cancelled) {
        const uint32_t start_off = (last_off == UINT32_MAX) ? st.drag_target_off.load(std::memory_order_acquire) : last_off;
        const uint32_t end_off = st.anim_end_off.load(std::memory_order_acquire);
        const int64_t settle_us = st.anim_duration_us.load(std::memory_order_acquire);
        const bool committed = st.drag_committed.load(std::memory_order_acquire);
        cancelled = run_ease_anim(st, start_off, end_off, settle_us, frames, blit_sum_us, total_us);
        if (!cancelled) {
          esp_cache_msync(st.dpi_fb, st.fb_bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
          const uint32_t tot_f = drag_frames + frames;
          const float avg_blit_ms =
              tot_f > 0 ? (static_cast<float>(drag_blit_us + blit_sum_us) / (tot_f * 1000.0f)) : 0.0f;
          const float settle_fps = static_cast<float>(frames) * 1e6f / static_cast<float>(total_us);
          char stats[sizeof(st.stats_buf)]{};
          snprintf(stats, sizeof(stats), "Drag %.1f fps (%lu+%lu f, blit %.1f ms)", settle_fps,
                   static_cast<unsigned long>(drag_frames), static_cast<unsigned long>(frames), avg_blit_ms);
          publish_stats(st, stats);
          ESP_LOGI(TAG, "Drag %d->%d%s: %s", st.from_idx, committed ? st.to_idx : st.from_idx,
                   committed ? "" : " (snap-back)", stats);
        }
      }
    }

    if (!cancelled) {
      lvgl_rotation::set_output_paused(false);
      st.just_finished.store(true, std::memory_order_release);
    }
    st.task_mode.store(static_cast<uint8_t>(TaskMode::IDLE), std::memory_order_release);
    st.running.store(false, std::memory_order_release);
    xSemaphoreGive(st.idle_sem);
  }
}

inline int active_page_index(const RuntimeState &st) {
  if (st.tv == nullptr) {
    return 0;
  }
  lv_obj_t *act = lv_tileview_get_tile_active(st.tv);
  for (int i = 0; i < NUM_PAGES; i++) {
    if (st.tiles[i] == act) {
      return i;
    }
  }
  return 0;
}

inline bool any_modal_open(const RuntimeState &st) {
  for (int i = 0; i < NUM_MODALS; i++) {
    if (st.modals[i] != nullptr && !lv_obj_is_hidden(st.modals[i])) {
      return true;
    }
  }
  return false;
}

inline bool is_interactive_drag_target(lv_obj_t *obj) {
  for (lv_obj_t *cur = obj; cur != nullptr; cur = lv_obj_get_parent(cur)) {
    if (lv_obj_check_type(cur, &lv_slider_class) || lv_obj_check_type(cur, &lv_keyboard_class) ||
        lv_obj_check_type(cur, &lv_textarea_class)) {
      return true;
    }
#if LV_USE_ARC
    if (lv_obj_check_type(cur, &lv_arc_class)) return true;
#endif
  }
  return false;
}

inline void set_tile_quiet(RuntimeState &st, lv_obj_t *tile) {
  st.suppress_value_event = true;
  lv_tileview_set_tile(st.tv, tile, LV_ANIM_OFF);
  st.suppress_value_event = false;
}

inline void stop_running_slide(RuntimeState &st) {
  if (!st.running.load(std::memory_order_acquire)) {
    return;
  }
  st.cancel.store(true, std::memory_order_release);
  if (st.task != nullptr) {
    xTaskNotifyGive(st.task);
  }
  // Wait for Core 0 to finish its current bounded DMA2D/fallback frame cleanly (never race a new slide).
  if (xSemaphoreTake(st.idle_sem, portMAX_DELAY) == pdTRUE) {
    xSemaphoreGive(st.idle_sem);
  }
}

inline uint32_t rubber_band_px(int32_t raw_dx) {
  if (raw_dx <= 0) {
    return 0;
  }
  const float x = static_cast<float>(raw_dx);
  const float res = (OVERSCROLL_COEFF * OVERSCROLL_MAX_PX * x) / (OVERSCROLL_MAX_PX + OVERSCROLL_COEFF * x);
  return static_cast<uint32_t>(std::min<int32_t>(static_cast<int32_t>(OVERSCROLL_STRIP_PX), static_cast<int32_t>(std::lround(res))));
}

inline void fill_overscroll_bg(RuntimeState &st, int dir) {
  lv_obj_t *scr = lv_screen_active();
  const lv_color_t bg = scr != nullptr ? lv_obj_get_style_bg_color_filtered(scr, LV_PART_MAIN) : lv_color_hex(0xEFEBE2);
  const uint16_t c16 = lv_color_to_u16(bg);
  const uint32_t c32 = static_cast<uint32_t>(c16) | (static_cast<uint32_t>(c16) << 16);
  const uint32_t y_start = (dir > 0) ? 0U : (st.fb_h - OVERSCROLL_STRIP_PX);
  uint32_t *p32 = reinterpret_cast<uint32_t *>(st.snap_b + static_cast<size_t>(y_start) * st.fb_w);
  const size_t count32 = (static_cast<size_t>(OVERSCROLL_STRIP_PX) * st.fb_w) / 2U;
  for (size_t i = 0; i < count32; i++) {
    p32[i] = c32;
  }
  const size_t bytes = static_cast<size_t>(OVERSCROLL_STRIP_PX) * st.fb_w * sizeof(uint16_t);
  esp_cache_msync(st.snap_b + static_cast<size_t>(y_start) * st.fb_w, bytes,
                  ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
}

inline void render_target(RuntimeState &st, int target, bool announce) {
  lvgl_rotation::set_output_paused(false);
  lvgl_rotation::set_render_target(st.snap_b);
  set_tile_quiet(st, st.tiles[target]);
  if (announce) {
    lv_obj_send_event(st.tv, LV_EVENT_VALUE_CHANGED, nullptr);
    if (auto *screen = lv_screen_active()) lv_obj_invalidate(screen);
  } else {
    // Interactive drag only composites the content area; skip rendering the 1280x80 top bar.
    lv_area_t content{0, static_cast<int32_t>(TOPBAR_W), static_cast<int32_t>(st.fb_h) - 1,
                      static_cast<int32_t>(st.fb_w) - 1};
    lv_inv_area(lv_display_get_default(), &content);
  }
  lv_refr_now(lv_display_get_default());
  lvgl_rotation::set_render_target(nullptr);
}

inline void launch_slide(RuntimeState &st, TaskMode mode) {
  st.cancel.store(false, std::memory_order_release);
  st.just_finished.store(false, std::memory_order_release);
  st.task_mode.store(static_cast<uint8_t>(mode), std::memory_order_release);
  st.running.store(true, std::memory_order_release);
  xTaskNotifyGive(st.task);
}

inline void begin_interactive_drag(RuntimeState &st, lv_indev_t *indev, int cur_idx, int target_idx, int dir,
                                   uint32_t initial_off, bool overscroll) {
  // Cancel LVGL's active press so lifting the finger never clicks the tile/button underneath.
  lv_indev_wait_release(indev);
  if (lv_obj_t *scr = lv_screen_active()) {
    if (lv_obj_t *hit = lv_indev_search_obj(scr, &st.drag_start_pt)) {
      for (lv_obj_t *cur = hit; cur != nullptr; cur = lv_obj_get_parent(cur)) {
        lv_obj_remove_state(cur, LV_STATE_PRESSED);
      }
    }
  }

  stop_running_slide(st);

  // 1. Snapshot current screen content from dpi_fb -> snap_a (~9 ms DMA2D M2M).
  blit_rect_dma2d(st, st.dpi_fb, st.snap_a, CONTENT_X, 0, 0, CONTENT_W, st.fb_h);

  // 2. Populate snap_b: solid theme background strip for edge overscroll (<0.5 ms), or offscreen render of
  //    the neighbor page with VALUE_CHANGED suppressed (leaving tileview at target_idx while dragging).
  if (overscroll) {
    fill_overscroll_bg(st, dir);
  } else {
    render_target(st, target_idx, false);
    st.topbar_dirty_after_drag = true;
  }

  // 3. Wait for Core 0 idle first, then pause Core 1 flushes and hand dpi_fb to Core 0 in 1:1 DRAG mode.
  xSemaphoreTake(st.idle_sem, portMAX_DELAY);
  lvgl_rotation::set_output_paused(true);
  st.from_idx = cur_idx;
  st.to_idx = overscroll ? cur_idx : target_idx;
  st.settled_target_idx = st.to_idx;
  st.dir = dir;
  st.drag_cur_idx = cur_idx;
  st.drag_target_idx = overscroll ? cur_idx : target_idx;
  st.drag_dir = dir;
  st.drag_overscroll = overscroll;
  st.drag_last_off = initial_off;
  st.drag_target_off.store(initial_off, std::memory_order_release);
  st.drag_release_pending.store(false, std::memory_order_release);
  st.drag_committed.store(false, std::memory_order_release);
  st.drag_last_move_us = esp_timer_get_time();
  st.dragging = true;
  launch_slide(st, TaskMode::DRAG);
}

inline void finish_interactive_drag(RuntimeState &st) {
  st.dragging = false;
  const bool was_overscroll = st.drag_overscroll;
  st.drag_overscroll = false;
  const uint32_t off = st.drag_last_off;
  const float dir_vel = (st.drag_dir > 0) ? -st.drag_vel_px_s : st.drag_vel_px_s;
  const bool commit = !was_overscroll &&
      ((off >= DRAG_COMMIT_PX && dir_vel > DRAG_CANCEL_VEL_PX_S) || (dir_vel >= DRAG_FLICK_VEL_PX_S && off >= 40U));

  const uint32_t end_off = commit ? st.fb_h : 0U;
  const uint32_t remain_px = commit ? (st.fb_h - off) : off;
  const float frac = static_cast<float>(remain_px) / static_cast<float>(was_overscroll ? OVERSCROLL_MAX_PX : st.fb_h);
  // Short snaps finish snappily (~120 ms); full-width flicks glide smoothly (~280 ms); overscroll bounces in ~160 ms.
  const int64_t settle_us = remain_px == 0 ? FRAME_PERIOD_US
                                           : (was_overscroll ? static_cast<int64_t>(120000.0f + 80000.0f * std::min(1.0f, frac))
                                                             : static_cast<int64_t>(110000.0f + 170000.0f * frac));

  if (commit) {
    // tileview is already at drag_target_idx; emit exactly one VALUE_CHANGED now for tab highlight & media hooks.
    lv_obj_send_event(st.tv, LV_EVENT_VALUE_CHANGED, nullptr);
  } else if (!was_overscroll) {
    // Cancelled page drag: restore logical tileview position quietly while Core 0 springs snap_a back to 0.
    set_tile_quiet(st, st.tiles[st.drag_cur_idx]);
  }

  st.anim_end_off.store(end_off, std::memory_order_release);
  st.anim_duration_us.store(settle_us, std::memory_order_release);
  st.drag_committed.store(commit, std::memory_order_release);
  st.settled_target_idx = commit ? st.drag_target_idx : st.drag_cur_idx;
  st.drag_release_pending.store(true, std::memory_order_release);
  xTaskNotifyGive(st.task);
}

// 16 ms Core 1 timer: drives 1:1 finger tracking and post-slide dirty repaint.
inline void poll_timer_cb(lv_timer_t * /*timer*/) {
  auto &st = state();

  // 1. Repaint once after a slide/drag lands if LVGL queued updates while dpi_fb output was paused.
  if (st.just_finished.exchange(false, std::memory_order_acq_rel)) {
    lv_area_t dirty{};
    if (lvgl_rotation::take_dirty_area_while_paused(dirty)) {
      if (lv_display_t *disp = lv_display_get_default()) {
        lv_inv_area(disp, &dirty);
      }
    }
    if (st.topbar_dirty_after_drag) {
      st.topbar_dirty_after_drag = false;
      if (lv_display_t *disp = lv_display_get_default()) {
        lv_area_t topbar{0, 0, static_cast<int32_t>(st.fb_h) - 1, static_cast<int32_t>(TOPBAR_W) - 1};
        lv_inv_area(disp, &topbar);
      }
    }
  }

  // 2. Interactive 1:1 pointer drag state machine.
  lv_indev_t *indev = st.pointer_indev;
  if (!st.installed || indev == nullptr || st.dpi_fb == nullptr || st.snap_a == nullptr || st.snap_b == nullptr) {
    return;
  }

  const bool pressed = (lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED);
  lv_point_t pt{0, 0};
  lv_indev_get_point(indev, &pt);
  const int64_t now_us = esp_timer_get_time();

  if (pressed) {
    if (!st.touch_was_pressed) {
      // Fresh touchdown
      st.touch_was_pressed = true;
      st.drag_start_pt = pt;
      st.drag_prev_x = pt.x;
      st.drag_prev_us = now_us;
      st.drag_vel_px_s = 0.0f;
      st.drag_decided = false;
      st.dragging = false;

      bool ok = !st.running.load(std::memory_order_acquire) && !any_modal_open(st) && pt.y >= 80;
      if (ok) {
        if (lv_obj_t *scr = lv_screen_active()) {
          if (lv_obj_t *hit = lv_indev_search_obj(scr, &pt)) {
            if (is_interactive_drag_target(hit)) {
              ok = false;
            }
          }
        }
      }
      st.drag_eligible = ok;
      return;
    }

    // Update smoothed horizontal velocity (px/sec)
    const int64_t dt_us = now_us - st.drag_prev_us;
    if (dt_us >= 4000) {
      const float inst_vel = static_cast<float>(pt.x - st.drag_prev_x) * 1e6f / static_cast<float>(dt_us);
      st.drag_vel_px_s = st.drag_vel_px_s * 0.45f + inst_vel * 0.55f;
      st.drag_prev_x = pt.x;
      st.drag_prev_us = now_us;
    }

    if (st.dragging) {
      const int32_t raw_off = (st.drag_dir > 0) ? (st.drag_start_pt.x - pt.x) : (pt.x - st.drag_start_pt.x);
      const uint32_t off = st.drag_overscroll
                               ? rubber_band_px(raw_off)
                               : static_cast<uint32_t>(std::max<int32_t>(0, std::min<int32_t>(st.fb_h, raw_off)));
      if (off != st.drag_last_off) {
        st.drag_last_off = off;
        st.drag_last_move_us = now_us;
        st.drag_target_off.store(off, std::memory_order_release);
        xTaskNotifyGive(st.task);
      } else if (now_us - st.drag_last_move_us >= DRAG_STUCK_TIMEOUT_US) {
        ESP_LOGW(TAG, "Drag stuck with no movement for 2.5 s; auto-releasing");
        st.drag_eligible = false;
        st.drag_decided = true;
        finish_interactive_drag(st);
      }
      return;
    }

    if (st.drag_eligible && !st.drag_decided) {
      const int32_t dx = pt.x - st.drag_start_pt.x;
      const int32_t dy = pt.y - st.drag_start_pt.y;
      const int32_t adx = std::abs(dx);
      const int32_t ady = std::abs(dy);

      if (ady >= DRAG_VERT_CANCEL_PX && ady >= adx) {
        // Vertical gesture: yield completely to LVGL list scrolling.
        st.drag_decided = true;
        st.drag_eligible = false;
        return;
      }

      if (adx >= DRAG_ENGAGE_PX && static_cast<float>(adx) > static_cast<float>(ady) * 1.35f) {
        st.drag_decided = true;
        if (any_modal_open(st)) {
          st.drag_eligible = false;
          return;
        }
        const int cur = active_page_index(st);
        const int dir = (dx < 0) ? 1 : -1;
        const int target = cur + dir;
        const bool overscroll = (target < 0 || target >= NUM_PAGES);
        const uint32_t init_off = overscroll ? rubber_band_px(adx) : static_cast<uint32_t>(std::min<int32_t>(st.fb_h, adx));
        begin_interactive_drag(st, indev, cur, target, dir, init_off, overscroll);
      }
    }
  } else {
    if (st.touch_was_pressed) {
      st.touch_was_pressed = false;
      st.drag_eligible = false;
      st.drag_decided = false;
      if (st.dragging) {
        finish_interactive_drag(st);
      }
    }
  }
}

inline bool init_dma2d(RuntimeState &st) {
  auto *ctx = static_cast<Dma2dCtx *>(heap_caps_calloc(1, sizeof(Dma2dCtx), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (ctx == nullptr) {
    return false;
  }
  const uint32_t line_sz = cache_hal_get_cache_line_size(CACHE_LL_LEVEL_INT_MEM, CACHE_TYPE_DATA);
  const size_t align = std::max<size_t>(DMA2D_LL_DESC_ALIGNMENT, line_sz > 0 ? line_sz : 64U);
  const size_t desc_sz = (sizeof(dma2d_descriptor_align8_t) + align - 1U) & ~(align - 1U);

  ctx->tx_desc = static_cast<dma2d_descriptor_t *>(
      heap_caps_aligned_calloc(align, 1, desc_sz, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  ctx->rx_desc = static_cast<dma2d_descriptor_t *>(
      heap_caps_aligned_calloc(align, 1, desc_sz, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  ctx->trans_desc =
      static_cast<dma2d_trans_t *>(heap_caps_calloc(1, dma2d_get_trans_elm_size(), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  ctx->done_sem = xSemaphoreCreateBinary();
  ctx->desc_mem_size = desc_sz;

  dma2d_pool_config_t pool_cfg{};
  if (ctx->tx_desc == nullptr || ctx->rx_desc == nullptr || ctx->trans_desc == nullptr || ctx->done_sem == nullptr ||
      dma2d_acquire_pool(&pool_cfg, &ctx->pool) != ESP_OK) {
    if (ctx->tx_desc != nullptr) heap_caps_free(ctx->tx_desc);
    if (ctx->rx_desc != nullptr) heap_caps_free(ctx->rx_desc);
    if (ctx->trans_desc != nullptr) heap_caps_free(ctx->trans_desc);
    if (ctx->done_sem != nullptr) vSemaphoreDelete(ctx->done_sem);
    heap_caps_free(ctx);
    return false;
  }

  ctx->trans_conf.tx_channel_num = 1;
  ctx->trans_conf.rx_channel_num = 1;
  ctx->trans_conf.channel_flags = DMA2D_CHANNEL_FUNCTION_FLAG_SIBLING;
  ctx->trans_conf.on_job_picked = dma2d_job_picked_cb;
  ctx->trans_conf.user_config = ctx;

  st.dma = ctx;
  st.dma_ready = true;
  return true;
}

}  // namespace detail

// Returns true while page_slide is repositioning main_tileview internally for offscreen preview/snap-back.
inline bool is_value_suppressed() { return detail::state().suppress_value_event; }

// Navigate to a page index with a 60 fps snapshot slide. Safe to call from Core 1 (tab taps / shortcuts).
inline void go_to(int target_idx) {
  auto &st = detail::state();
  if (target_idx < 0 || target_idx >= detail::NUM_PAGES || st.tv == nullptr || st.tiles[target_idx] == nullptr) {
    return;
  }

  const bool running = st.running.load(std::memory_order_acquire);
  if (!st.dragging && running && target_idx == st.settled_target_idx) {
    return;
  }
  const int cur_idx = st.dragging ? st.drag_cur_idx : detail::active_page_index(st);
  if (target_idx == cur_idx && !running) {
    return;
  }

  // Fallback to instant switch if compositor isn't initialized or a modal is covering the screen.
  if (!st.installed || st.dpi_fb == nullptr || st.snap_a == nullptr || st.snap_b == nullptr || st.task == nullptr ||
      detail::any_modal_open(st)) {
    st.dragging = false;
    st.drag_overscroll = false;
    st.topbar_dirty_after_drag = false;
    st.settled_target_idx = target_idx;
    detail::stop_running_slide(st);
    lvgl_rotation::set_output_paused(false);
    detail::set_tile_quiet(st, st.tiles[target_idx]);
    lv_obj_send_event(st.tv, LV_EVENT_VALUE_CHANGED, nullptr);
    return;
  }

  // Stop any in-flight animation or drag cleanly so we can snapshot the current frame and redirect smoothly.
  st.dragging = false;
  st.drag_overscroll = false;
  st.topbar_dirty_after_drag = false;
  detail::stop_running_slide(st);

  // 1. Snapshot currently displayed content area straight from dpi_fb -> snap_a via DMA2D M2M.
  detail::blit_rect_dma2d(st, st.dpi_fb, st.snap_a, detail::CONTENT_X, 0, 0, detail::CONTENT_W, st.fb_h);

  // 2. Render incoming page + newly highlighted top-bar tab offscreen into snap_b (dpi_fb stays untouched!).
  //    Use set_tile_quiet + one explicit VALUE_CHANGED so on_value never double-fires in LVGL 9.6.
  detail::render_target(st, target_idx, true);

  // 3. Copy updated top bar strip (cols 720..799) from snap_b -> dpi_fb so the active tab highlights immediately.
  detail::blit_rect_dma2d(st, st.snap_b, st.dpi_fb, detail::TOPBAR_X, 0, 0, detail::TOPBAR_W, st.fb_h);

  // 4. Take idle_sem before pausing Core 1 flushes so Core 0 cannot unpause a newly launched slide.
  xSemaphoreTake(st.idle_sem, portMAX_DELAY);  // mark Core 0 busy
  lvgl_rotation::set_output_paused(true);
  st.from_idx = cur_idx;
  st.to_idx = target_idx;
  st.settled_target_idx = target_idx;
  st.dir = (target_idx > cur_idx) ? 1 : -1;
  st.anim_start_off.store(0, std::memory_order_release);
  st.anim_end_off.store(st.fb_h, std::memory_order_release);
  st.anim_duration_us.store(detail::DURATION_US, std::memory_order_release);
  detail::launch_slide(st, detail::TaskMode::ANIM);
}

// Stop any in-flight page slide or drag and immediately return framebuffer control to Core 1 (e.g. before OTA overlay).
inline void cancel() {
  auto &st = detail::state();
  const bool was_running = st.running.load(std::memory_order_acquire);
  const bool was_page_drag = st.dragging && !st.drag_overscroll;
  const bool was_active = was_running || st.dragging;
  st.dragging = false;
  st.drag_overscroll = false;
  st.topbar_dirty_after_drag = false;
  st.touch_was_pressed = false;
  st.drag_eligible = false;
  st.drag_decided = false;
  detail::stop_running_slide(st);
  if (was_page_drag && st.tv != nullptr && st.tiles[st.drag_cur_idx] != nullptr) {
    detail::set_tile_quiet(st, st.tiles[st.drag_cur_idx]);
  }
  lvgl_rotation::set_output_paused(false);
  lv_area_t dirty{};
  const bool had_dirty = lvgl_rotation::take_dirty_area_while_paused(dirty);
  if (was_active) {
    if (auto *scr = lv_screen_active()) lv_obj_invalidate(scr);
  } else if (had_dirty) {
    if (auto *disp = lv_display_get_default()) lv_inv_area(disp, &dirty);
  }
}

// Call once at boot (priority -100, right after lvgl_rotation::install).
inline void install(lv_obj_t *tv, std::initializer_list<lv_obj_t *> tiles, std::initializer_list<lv_obj_t *> modals) {
  auto &st = detail::state();
  if (st.installed) return;
  if (tiles.size() != detail::NUM_PAGES || modals.size() > detail::NUM_MODALS) {
    ESP_LOGE(detail::TAG, "Invalid slide page (%u) or modal (%u > %d) list",
             static_cast<unsigned>(tiles.size()), static_cast<unsigned>(modals.size()), detail::NUM_MODALS);
    return;
  }
  st.tv = tv;
  std::copy(tiles.begin(), tiles.end(), st.tiles);
  std::copy(modals.begin(), modals.end(), st.modals);

  if (!lvgl_rotation::framebuffer(st.dpi_fb, st.fb_w, st.fb_h) || st.fb_w != 800 || st.fb_h != 1280) {
    ESP_LOGW(detail::TAG, "Framebuffer unavailable or unexpected geometry; 60 fps slide disabled");
    return;
  }
  st.fb_bytes = static_cast<size_t>(st.fb_w) * st.fb_h * sizeof(uint16_t);

  st.snap_a = static_cast<uint16_t *>(heap_caps_aligned_alloc(64, st.fb_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  st.snap_b = static_cast<uint16_t *>(heap_caps_aligned_alloc(64, st.fb_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  st.idle_sem = xSemaphoreCreateBinary();
  auto cleanup_install = [&]() {
    if (st.dma != nullptr) {
      if (st.dma->pool != nullptr) dma2d_release_pool(st.dma->pool);
      if (st.dma->tx_desc != nullptr) heap_caps_free(st.dma->tx_desc);
      if (st.dma->rx_desc != nullptr) heap_caps_free(st.dma->rx_desc);
      if (st.dma->trans_desc != nullptr) heap_caps_free(st.dma->trans_desc);
      if (st.dma->done_sem != nullptr) vSemaphoreDelete(st.dma->done_sem);
      heap_caps_free(st.dma);
      st.dma = nullptr;
      st.dma_ready = false;
    }
    if (st.idle_sem != nullptr) {
      vSemaphoreDelete(st.idle_sem);
      st.idle_sem = nullptr;
    }
    if (st.snap_a != nullptr) heap_caps_free(st.snap_a);
    if (st.snap_b != nullptr) heap_caps_free(st.snap_b);
    st.snap_a = nullptr;
    st.snap_b = nullptr;
  };

  if (st.snap_a == nullptr || st.snap_b == nullptr || st.idle_sem == nullptr) {
    ESP_LOGE(detail::TAG, "Failed to allocate PSRAM slide snapshots");
    cleanup_install();
    return;
  }
  xSemaphoreGive(st.idle_sem);

  detail::init_dma2d(st);

  if (!panel_task::start(detail::slide_task_fn, "page_slide", 4096, 5, &st.task)) {
    ESP_LOGE(detail::TAG, "Failed to start Core 0 page_slide task");
    st.task = nullptr;
    cleanup_install();
    return;
  }

  // Disable LVGL's slow live drag-scroll on main_tileview; our 16 ms timer drives 1:1 DMA2D finger drag instead.
  if (st.tv != nullptr) {
    lv_obj_set_scrollable(st.tv, false);
  }
  for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr; indev = lv_indev_get_next(indev)) {
    if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) {
      st.pointer_indev = indev;
      break;
    }
  }
  lv_timer_create(detail::poll_timer_cb, 16, nullptr);

  st.installed = true;
  ESP_LOGI(detail::TAG, "60 fps snapshot slide + 1:1 drag installed (%s, %s, 2x%.1f MB PSRAM)",
           st.dma_ready ? "DMA2D M2M 128B" : "CPU memcpy",
           lvgl_rotation::has_frame_sync() ? "VSYNC" : "timer", st.fb_bytes / (1024.0f * 1024.0f));
}

inline std::string last_stats() {
  auto &st = detail::state();
  if (!st.installed) return "disabled";
  char stats[sizeof(st.stats_buf)];
  portENTER_CRITICAL(&st.stats_mux);
  std::memcpy(stats, st.stats_buf, sizeof(stats));
  portEXIT_CRITICAL(&st.stats_mux);
  return std::string(stats);
}

}  // namespace page_slide

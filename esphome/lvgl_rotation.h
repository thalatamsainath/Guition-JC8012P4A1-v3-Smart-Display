// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// LVGL 90° display rotation for the Guition JC8012P4A1 (ESP32-P4, 800x1280 MIPI-DSI panel run as 1280x800).
//
// Replaces ESPHome's LVGL flush callback. Each flushed band is rotated straight into the MIPI-DSI DPI
// framebuffer, so there is no intermediate rotate buffer and no DMA2D copy:
//   1. PPA (hardware) rotation, when it is enabled and the band's geometry is safe.
//   2. Otherwise a 32x32 cache-tiled CPU rotation, written into the framebuffer and flushed from the cache.
//   3. Only if the framebuffer can't be used: ESPHome's own path (tiled CPU into rotate_buf_ + draw_pixels_at).
// See docs/performance-experiments.md for measurements (full redraw 153 ms -> ~57 ms).
//
// Why the PPA is guarded: ESPHome's stock PPA rotation (blocking, no timeout) froze this panel's UI loop
// (docs/upstream/ppa-rotation-hang/ISSUE.md). Here PPA jobs are:
//   - submitted non-blocking and waited for with a 25 ms timeout. A timeout turns the PPA off until it is
//     re-armed (the "PPA Rotation" switch, or a reboot) and every band falls back to path 2;
//   - kept away from geometries that can stall the SRM engine under ESP-IDF 5.5.6: band x offset / width not a
//     multiple of 4 pixels, and a small last unit in the rotated block (see ppa_geometry_safe()).
// The CPU fallback never touches DMA2D, so a PPA job stuck in the shared 2D-DMA engine can't block it.
//
// ESPHome internals (protected members) are reached with the explicit-instantiation access idiom, no patches.
// Re-check this compiles after ESPHome upgrades.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_memory_utils.h"  // esp_ptr_internal(), used by the "Draw Buffer" diagnostic sensor
#include "esphome/components/lvgl/lvgl_esphome.h"
#include "esphome/components/mipi_dsi/mipi_dsi.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"
#include "esphome_member.h"

namespace lvgl_rotation {

using esphome::lvgl::LvglComponent;
using esphome::mipi_dsi::MipiDsi;

EXPOSE_ESPHOME_MEMBER(PpaClientTag, LvglComponent, ppa_client_handle_t, ppa_client_);
EXPOSE_ESPHOME_MEMBER(RotateBufTag, LvglComponent, void *, rotate_buf_);
EXPOSE_ESPHOME_MEMBER(DisplaysTag, LvglComponent, std::vector<esphome::display::Display *>, displays_);
EXPOSE_ESPHOME_MEMBER(WidthTag, LvglComponent, uint16_t, width_);
EXPOSE_ESPHOME_MEMBER(HeightTag, LvglComponent, uint16_t, height_);
EXPOSE_ESPHOME_MEMBER(BigEndianTag, LvglComponent, bool, big_endian_);
EXPOSE_ESPHOME_MEMBER(MipiHandleTag, MipiDsi, esp_lcd_panel_handle_t, handle_);
EXPOSE_ESPHOME_MEMBER(MipiIoLockTag, MipiDsi, SemaphoreHandle_t, io_lock_);

namespace detail {

static const char *const TAG = "lvgl_rotation";

#ifdef CONFIG_CACHE_L2_CACHE_LINE_SIZE
constexpr size_t PPA_OUT_ALIGN = CONFIG_CACHE_L2_CACHE_LINE_SIZE;
#else
constexpr size_t PPA_OUT_ALIGN = 64;
#endif
constexpr uint32_t PPA_TIMEOUT_MS = 25;

// Internal-RAM context required by CONFIG_LCD_DSI_ISR_CACHE_SAFE for MIPI-DSI ISR callbacks.
struct DsiSyncCtx {
  SemaphoreHandle_t io_lock{nullptr};
  SemaphoreHandle_t frame_sem{nullptr};
  volatile bool want_frame{false};
};

struct RuntimeState {
  LvglComponent *lv{nullptr};
  ppa_client_handle_t ppa{nullptr};
  SemaphoreHandle_t ppa_done_sem{nullptr};
  SemaphoreHandle_t fb_lock{nullptr};
  DsiSyncCtx *dsi_sync{nullptr};
  uint16_t *dpi_fb{nullptr};
  uint16_t *render_fb{nullptr};  // defaults to dpi_fb; redirected to an offscreen PSRAM snapshot during page slides
  uint32_t dpi_w{0};
  uint32_t dpi_h{0};
  size_t dpi_fb_bytes{0};
  bool ppa_ready{false};    // client + completion callback registered
  bool ppa_allowed{true};   // "PPA Rotation" switch
  bool ppa_tripped{false};  // a job timed out; PPA stays off until re-armed
  std::atomic<bool> output_paused{false};  // true while Core 0 page_slide owns dpi_fb
  bool paused_dirty_valid{false};          // Core 1 LVGL loop only: bounding box of suppressed flushes
  lv_area_t paused_dirty_area{0, 0, 0, 0};
  uint32_t timeouts{0};
  uint32_t trip_ms{0};
  uint32_t ppa_bands{0};
  uint32_t cpu_bands{0};
  uint32_t legacy_bands{0};
};

inline RuntimeState &state() {
  static RuntimeState s{};
  return s;
}

inline bool ppa_usable(const RuntimeState &st) { return st.ppa_ready && st.ppa_allowed && !st.ppa_tripped; }

inline bool IRAM_ATTR ppa_done_cb(ppa_client_handle_t /*client*/, ppa_event_data_t * /*edata*/, void *user_data) {
  auto *sem = static_cast<SemaphoreHandle_t>(user_data);
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(sem, &woken);
  return woken == pdTRUE;
}

inline bool IRAM_ATTR dsi_color_trans_done_cb(esp_lcd_panel_handle_t /*panel*/,
                                              esp_lcd_dpi_panel_event_data_t * /*edata*/, void *user_data) {
  auto *ctx = static_cast<DsiSyncCtx *>(user_data);
  if (ctx == nullptr || ctx->io_lock == nullptr) {
    return false;
  }
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(ctx->io_lock, &woken);
  return woken == pdTRUE;
}

inline bool IRAM_ATTR dsi_frame_complete_cb(esp_lcd_panel_handle_t /*panel*/,
                                            esp_lcd_dpi_panel_event_data_t * /*edata*/, void *user_data) {
  auto *ctx = static_cast<DsiSyncCtx *>(user_data);
  if (ctx == nullptr || !__atomic_load_n(&ctx->want_frame, __ATOMIC_ACQUIRE)) {
    return false;
  }
  __atomic_store_n(&ctx->want_frame, false, __ATOMIC_RELEASE);
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(ctx->frame_sem, &woken);
  return woken == pdTRUE;
}

// Cache-tiled 90° clockwise transpose, matching ESPHome's DISPLAY_ROTATION_90_DEGREES:
//   dst[dy * dst_stride + dx] = src[(height - 1 - dx) * width + dy]
inline void rotate90_tiled(const uint16_t *__restrict src, uint16_t *__restrict dst, int32_t width, int32_t height,
                           int32_t dst_stride) {
  constexpr int32_t TILE = 32;
  for (int32_t y0 = 0; y0 < width; y0 += TILE) {
    const int32_t y_end = std::min(y0 + TILE, width);
    for (int32_t x0 = 0; x0 < height; x0 += TILE) {
      const int32_t x_end = std::min(x0 + TILE, height);
      for (int32_t dy = y0; dy < y_end; dy++) {
        uint16_t *__restrict drow = dst + dy * dst_stride + x0;
        const uint16_t *__restrict scol = src + dy;
        int32_t srow = height - 1 - x0;
        int32_t n = x_end - x0;

        if ((reinterpret_cast<uintptr_t>(drow) & 3U) == 0) {
          auto *__restrict d32 = reinterpret_cast<uint32_t *>(drow);
          while (n >= 4) {
            const uint32_t p0 = scol[srow * width];
            const uint32_t p1 = scol[(srow - 1) * width];
            const uint32_t p2 = scol[(srow - 2) * width];
            const uint32_t p3 = scol[(srow - 3) * width];
            d32[0] = p0 | (p1 << 16);
            d32[1] = p2 | (p3 << 16);
            d32 += 2;
            srow -= 4;
            n -= 4;
          }
          drow = reinterpret_cast<uint16_t *>(d32);
        }
        while (n-- > 0) {
          *drow++ = scol[srow * width];
          srow--;
        }
      }
    }
  }
}

// PPA SRM macro block height in rows. Rev 3 silicon resets to 32 and nothing in ESP-IDF 5.5.6 changes it; older is 16.
#ifdef CONFIG_ESP32P4_SELECTS_REV_LESS_V3
constexpr int32_t PPA_MB_ROWS = 16;
#else
constexpr int32_t PPA_MB_ROWS = 32;
#endif
constexpr int32_t PPA_UNIT_COLS = 64;           // transaction unit width for RGB565
constexpr int32_t PPA_DRIVER_TAIL_PIXELS = 96;  // 2D-DMA FIFO, 1536 bits: the driver's workaround covers tails below it
constexpr int32_t PPA_STALL_TAIL_PIXELS = 112;  // 1792 bits: tails up to here have been reported to stall

// Pixels in the last transaction unit of a cols x rows block, or 0 when the block is a single unit (which can't stall).
constexpr int32_t ppa_tail_pixels(int32_t cols, int32_t rows) {
  if (cols <= PPA_UNIT_COLS && rows <= PPA_MB_ROWS) {
    return 0;
  }
  const int32_t cols_left = cols % PPA_UNIT_COLS == 0 ? PPA_UNIT_COLS : cols % PPA_UNIT_COLS;
  const int32_t rows_left = rows % PPA_MB_ROWS == 0 ? PPA_MB_ROWS : rows % PPA_MB_ROWS;
  return cols_left * rows_left;
}

// False for band geometries that can stall the PPA SRM engine, or too small to be worth it.
// The engine never signals completion when the last unit of the *rotated* block is too small (Espressif DIG-734).
// ESP-IDF 5.5.6 works around it by bypassing the macro block order, but decides from the unrotated block, so at
// 90/270 degrees it misses real cases (esp-idf #19023, fixed on master).
constexpr bool ppa_geometry_safe(int32_t width, int32_t height) {
  // The output block's width (the band's height) must also be a multiple of 4 RGB565 pixels.
  if (width < 64 || height < 16 || width * height < 4096 || (height & 3) != 0) {
    return false;
  }
  const int32_t rotated_tail = ppa_tail_pixels(height, width);
  if (rotated_tail == 0 || rotated_tail > PPA_STALL_TAIL_PIXELS) {
    return true;
  }
  const int32_t driver_tail = ppa_tail_pixels(width, height);
  return driver_tail != 0 && driver_tail < PPA_DRIVER_TAIL_PIXELS;  // the driver sets the bypass by itself
}
static_assert(ppa_geometry_safe(1280, 96), "full-width bands must stay on the PPA");
static_assert(!ppa_geometry_safe(100, 68), "a 4x4 rotated tail stalls the PPA");

// Rotated band destination (x1, y1, height x width pixels) lies inside the active render target.
inline bool fits_framebuffer(const RuntimeState &st, int32_t width, int32_t height, int32_t x1, int32_t y1) {
  return st.render_fb != nullptr && x1 >= 0 && y1 >= 0 && static_cast<uint32_t>(x1 + height) <= st.dpi_w &&
         static_cast<uint32_t>(y1 + width) <= st.dpi_h;
}

inline void trip_ppa(RuntimeState &st, int32_t width, int32_t height, int32_t x1, int32_t y1) {
  st.ppa_tripped = true;
  st.timeouts++;
  st.trip_ms = esphome::millis();
  ESP_LOGE(TAG, "PPA rotation timed out (>%lu ms) on %ldx%ld at (%ld,%ld); using CPU rotation until re-armed",
           static_cast<unsigned long>(PPA_TIMEOUT_MS), static_cast<long>(width), static_cast<long>(height),
           static_cast<long>(x1), static_cast<long>(y1));
}

// Path 1: PPA rotates the band straight into the active render target (live dpi_fb or offscreen snapshot).
inline bool rotate90_ppa_zero_copy(RuntimeState &st, const uint16_t *src, int32_t width, int32_t height, int32_t x1,
                                   int32_t y1) {
  if (!ppa_usable(st) || !fits_framebuffer(st, width, height, x1, y1)) {
    return false;
  }
  // The output block's x offset must be a multiple of 4 RGB565 pixels.
  if ((x1 & 3) != 0 || !ppa_geometry_safe(width, height)) {
    return false;
  }

  ppa_srm_oper_config_t cfg{};
  cfg.in.buffer = src;
  cfg.in.pic_w = static_cast<uint32_t>(width);
  cfg.in.pic_h = static_cast<uint32_t>(height);
  cfg.in.block_w = static_cast<uint32_t>(width);
  cfg.in.block_h = static_cast<uint32_t>(height);
  cfg.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
  cfg.out.buffer = st.render_fb;
  cfg.out.buffer_size = st.dpi_fb_bytes;
  cfg.out.pic_w = st.dpi_w;
  cfg.out.pic_h = st.dpi_h;
  cfg.out.block_offset_x = static_cast<uint32_t>(x1);
  cfg.out.block_offset_y = static_cast<uint32_t>(y1);
  cfg.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
  cfg.rotation_angle = PPA_SRM_ROTATION_ANGLE_270;  // 270° counter-clockwise = 90° clockwise
  cfg.scale_x = 1.0f;
  cfg.scale_y = 1.0f;
  cfg.mode = PPA_TRANS_MODE_NON_BLOCKING;
  cfg.user_data = st.ppa_done_sem;

  xSemaphoreTake(st.ppa_done_sem, 0);  // drop a stale completion from an earlier, timed-out job
  const esp_err_t ret = ppa_do_scale_rotate_mirror(st.ppa, &cfg);
  if (ret != ESP_OK) {
    ESP_LOGW(TAG, "PPA submit failed (%s) for %ldx%ld; CPU fallback", esp_err_to_name(ret), static_cast<long>(width),
             static_cast<long>(height));
    return false;
  }
  if (xSemaphoreTake(st.ppa_done_sem, pdMS_TO_TICKS(PPA_TIMEOUT_MS)) != pdTRUE) {
    // Note: if the PPA job was slow rather than wedged, its DMA write may still complete after the CPU
    // fallback draws this band (a single-frame glitch before PPA stays tripped off until re-armed).
    trip_ppa(st, width, height, x1, y1);
    return false;
  }
  return true;
}

// Path 2: tiled CPU rotation straight into the active render target, then write the touched rows back from the cache
// and invalidate them, so the DPI scan-out / PPA DMA sees them and no stale cache line later overwrites PPA output.
inline void rotate90_cpu_direct(RuntimeState &st, const uint16_t *src, int32_t width, int32_t height, int32_t x1,
                                int32_t y1) {
  uint16_t *row0 = st.render_fb + static_cast<size_t>(y1) * st.dpi_w;
  rotate90_tiled(src, row0 + x1, width, height, static_cast<int32_t>(st.dpi_w));
  if (static_cast<uint32_t>(height) * 2U >= st.dpi_w || width > 128) {
    esp_cache_msync(row0, static_cast<size_t>(width) * st.dpi_w * sizeof(uint16_t),
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  } else {
    const size_t span_bytes = static_cast<size_t>(height) * sizeof(uint16_t);
    for (int32_t dy = 0; dy < width; dy++) {
      esp_cache_msync(row0 + dy * st.dpi_w + x1, span_bytes,
                      ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }
  }
}

inline void flush_cb(lv_display_t *disp_drv, const lv_area_t *area, uint8_t *color_p) {
  auto &st = state();
  auto *lv = st.lv;
  if (lv == nullptr || lv->get_rotation() != esphome::display::DISPLAY_ROTATION_90_DEGREES) {
    LvglComponent::static_flush_cb(disp_drv, area, color_p);
    return;
  }

  // While Core 0 page_slide owns live dpi_fb, hold back stray LVGL flushes (clock/sensors/tab pills)
  // and record their tight union rect so post-slide landing only repaints what actually changed.
  if (st.render_fb == st.dpi_fb && st.output_paused.load(std::memory_order_acquire)) {
    if (area != nullptr) {
      if (!st.paused_dirty_valid) {
        st.paused_dirty_area = *area;
        st.paused_dirty_valid = true;
      } else {
        st.paused_dirty_area.x1 = std::min(st.paused_dirty_area.x1, area->x1);
        st.paused_dirty_area.y1 = std::min(st.paused_dirty_area.y1, area->y1);
        st.paused_dirty_area.x2 = std::max(st.paused_dirty_area.x2, area->x2);
        st.paused_dirty_area.y2 = std::max(st.paused_dirty_area.y2, area->y2);
      }
    }
    lv_display_flush_ready(disp_drv);
    return;
  }

  if (!lv->is_paused()) {
    const int32_t width = lv_area_get_width(area);
    const int32_t height = lv_area_get_height(area);
    const auto *src = reinterpret_cast<const uint16_t *>(color_p);
    const int32_t x1 = static_cast<int32_t>(lv->*member(WidthTag{})) - area->y1 - height;
    const int32_t y1 = area->x1;
    const bool big_endian = lv->*member(BigEndianTag{});

    if (!big_endian && rotate90_ppa_zero_copy(st, src, width, height, x1, y1)) {
      st.ppa_bands++;
    } else if (!big_endian && fits_framebuffer(st, width, height, x1, y1)) {
      const bool locked = st.render_fb == st.dpi_fb && st.fb_lock != nullptr &&
                          xSemaphoreTake(st.fb_lock, portMAX_DELAY) == pdTRUE;
      rotate90_cpu_direct(st, src, width, height, x1, y1);
      if (locked) xSemaphoreGive(st.fb_lock);
      st.cpu_bands++;
    } else {
      // Path 3: ESPHome's own route (rotate buffer + the display driver's copy).
      const int32_t rounding = static_cast<int32_t>(lv->draw_rounding > 0 ? lv->draw_rounding : 1);
      const int32_t height_rounded = (height + rounding - 1) / rounding * rounding;
      auto *dst = reinterpret_cast<uint16_t *>(lv->*member(RotateBufTag{}));
      if (dst != nullptr) {
        rotate90_tiled(src, dst, width, height, height_rounded);
        for (auto *display : lv->*member(DisplaysTag{})) {
          display->draw_pixels_at(x1, y1, height_rounded, width, reinterpret_cast<const uint8_t *>(dst),
                                  esphome::lvgl::LV_BITNESS, big_endian);
        }
      }
      st.legacy_bands++;
    }
  }
  lv_display_flush_ready(disp_drv);
}

}  // namespace detail

// Take over LVGL's flush: register the PPA completion callback and find the DPI framebuffer. Call once LVGL is
// set up (on_boot, priority -100).
inline void install(LvglComponent *lv) {
  auto &st = detail::state();
  st.lv = lv;
  st.dpi_fb = nullptr;
  if (st.fb_lock == nullptr) {
    st.fb_lock = xSemaphoreCreateMutex();
  }

  const auto &displays = lv->*member(DisplaysTag{});
  if (displays.size() == 1 && displays[0] != nullptr) {
    auto *mipi = static_cast<MipiDsi *>(displays[0]);
    esp_lcd_panel_handle_t handle = mipi->*member(MipiHandleTag{});
    void *fb0 = nullptr;
    if (handle != nullptr && esp_lcd_dpi_panel_get_frame_buffer(handle, 1, &fb0) == ESP_OK && fb0 != nullptr &&
        (reinterpret_cast<uintptr_t>(fb0) & (detail::PPA_OUT_ALIGN - 1)) == 0) {
      const uint32_t w = lv->*member(WidthTag{});
      const uint32_t h = lv->*member(HeightTag{});
      const size_t bytes = static_cast<size_t>(w) * h * sizeof(uint16_t);
      if ((bytes & (detail::PPA_OUT_ALIGN - 1)) == 0 && ((w * sizeof(uint16_t)) & (detail::PPA_OUT_ALIGN - 1)) == 0) {
        st.dpi_fb = static_cast<uint16_t *>(fb0);
        st.render_fb = st.dpi_fb;
        st.dpi_w = w;
        st.dpi_h = h;
        st.dpi_fb_bytes = bytes;
      }
    }
    if (handle != nullptr && st.dsi_sync == nullptr) {
      SemaphoreHandle_t io_lock = mipi->*member(MipiIoLockTag{});
      auto *ctx = static_cast<detail::DsiSyncCtx *>(
          heap_caps_calloc(1, sizeof(detail::DsiSyncCtx), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
      if (ctx != nullptr) {
        ctx->io_lock = io_lock;
        ctx->frame_sem = xSemaphoreCreateBinary();
        esp_lcd_dpi_panel_event_callbacks_t dsi_cbs{};
        dsi_cbs.on_color_trans_done = detail::dsi_color_trans_done_cb;
        dsi_cbs.on_frame_buf_complete = detail::dsi_frame_complete_cb;
        if (ctx->io_lock != nullptr && ctx->frame_sem != nullptr &&
            esp_lcd_dpi_panel_register_event_callbacks(handle, &dsi_cbs, ctx) == ESP_OK) {
          st.dsi_sync = ctx;
        } else {
          if (ctx->frame_sem != nullptr) vSemaphoreDelete(ctx->frame_sem);
          heap_caps_free(ctx);
        }
      }
    }
  }

  auto &client = lv->*member(PpaClientTag{});
  st.ppa_ready = false;
  if (client != nullptr && st.dpi_fb != nullptr) {
    if (st.ppa_done_sem == nullptr) {
      st.ppa_done_sem = xSemaphoreCreateBinary();
    }
    ppa_event_callbacks_t cbs{};
    cbs.on_trans_done = detail::ppa_done_cb;
    if (st.ppa_done_sem != nullptr && ppa_client_register_event_callbacks(client, &cbs) == ESP_OK) {
      st.ppa = client;
      st.ppa_ready = true;
    }
  }
  if (!st.ppa_ready && client != nullptr) {
    // Never let ESPHome's own blocking PPA path run.
    ppa_unregister_client(client);
    client = nullptr;
    st.ppa = nullptr;
  }

  if (lv_display_t *disp = lv->get_disp()) {
    lv_display_set_flush_cb(disp, detail::flush_cb);
  }
  ESP_LOGI(detail::TAG, "Rotation: %s, framebuffer %s, frame sync %s", st.ppa_ready ? "PPA with CPU fallback" : "CPU",
           st.dpi_fb != nullptr ? "direct" : "via display driver",
           st.dsi_sync != nullptr ? "on_frame_buf_complete" : "timer");
}

inline bool has_frame_sync() { return detail::state().dsi_sync != nullptr; }

// Wait until the display finishes scanning out the active frame so full-screen DMA2D blits start in VBLANK.
inline bool wait_frame_sync(uint32_t timeout_ms = 25) {
  auto *ctx = detail::state().dsi_sync;
  if (ctx == nullptr || ctx->frame_sem == nullptr) return false;
  __atomic_store_n(&ctx->want_frame, false, __ATOMIC_RELEASE);
  xSemaphoreTake(ctx->frame_sem, 0);
  __atomic_store_n(&ctx->want_frame, true, __ATOMIC_RELEASE);
  if (xSemaphoreTake(ctx->frame_sem, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) {
    return true;
  }
  __atomic_store_n(&ctx->want_frame, false, __ATOMIC_RELEASE);
  return false;
}

// Redirect LVGL flush output to an offscreen 800x1280 PSRAM buffer (or pass nullptr to restore live dpi_fb).
inline void set_render_target(uint16_t *fb) {
  auto &st = detail::state();
  st.render_fb = (fb != nullptr) ? fb : st.dpi_fb;
}

// Pause/resume live dpi_fb writes from LVGL while Core 0 page_slide composites a 60 fps transition.
inline void set_output_paused(bool paused) {
  auto &st = detail::state();
  if (paused) {
    st.paused_dirty_valid = false;
  }
  st.output_paused.store(paused, std::memory_order_release);
}

inline bool take_dirty_area_while_paused(lv_area_t &out) {
  auto &st = detail::state();
  if (!st.paused_dirty_valid) return false;
  out = st.paused_dirty_area;
  st.paused_dirty_valid = false;
  return true;
}

inline bool take_dirty_while_paused() {
  lv_area_t unused{};
  return take_dirty_area_while_paused(unused);
}


// Expose the live native-orientation MIPI-DSI framebuffer (800x1280 RGB565) for live screenshots.
inline bool framebuffer(uint16_t *&fb, uint32_t &w, uint32_t &h) {
  const auto &st = detail::state();
  if (st.dpi_fb == nullptr || st.dpi_w == 0 || st.dpi_h == 0) {
    return false;
  }
  fb = st.dpi_fb;
  w = st.dpi_w;
  h = st.dpi_h;
  return true;
}

inline bool lock_fb(uint32_t timeout_ms = 200) {
  auto *mtx = detail::state().fb_lock;
  if (mtx == nullptr) return true;
  return xSemaphoreTake(mtx, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

inline void unlock_fb() {
  if (auto *mtx = detail::state().fb_lock) {
    xSemaphoreGive(mtx);
  }
}

// "PPA Rotation" switch. Turning it on also re-arms the PPA after a timeout.
inline void set_ppa_allowed(bool allowed) {
  auto &st = detail::state();
  st.ppa_allowed = allowed;
  if (allowed) {
    st.ppa_tripped = false;
  }
}

// For the "Display Rotation" diagnostic sensor.
inline std::string status() {
  const auto &st = detail::state();
  std::string mode;
  if (st.ppa_tripped) {
    mode = esphome::str_sprintf("CPU, PPA timed out (%lu min ago)",
                                static_cast<unsigned long>((esphome::millis() - st.trip_ms) / 60000));
  } else if (!st.ppa_ready) {
    mode = "CPU, PPA unavailable";
  } else if (!st.ppa_allowed) {
    mode = "CPU, PPA switched off";
  } else {
    mode = "PPA";
  }
  return esphome::str_sprintf("%s · %lu PPA / %lu CPU bands · %lu timeouts", mode.c_str(),
                              static_cast<unsigned long>(st.ppa_bands),
                              static_cast<unsigned long>(st.cpu_bands + st.legacy_bands),
                              static_cast<unsigned long>(st.timeouts));
}

}  // namespace lvgl_rotation

// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// ESP32-P4 PIE 128-bit SIMD custom RGB565 blend handler for LVGL 9.
//
// Accelerates unmasked full-opacity solid RGB565 fills (mask == nullptr, opa >= LV_OPA_MAX)
// using 128-bit PIE vector stores (esp.vldbc.16.ip + 4x unrolled esp.vst.128.ip -> 32 pixels /
// 64 bytes per iteration, cutting solid fills from 3.8 -> 1.8 ms on the 1280x800 dashboard).
// Masked and translucent fills delegate directly to LVGL's scalar 32-bit fast path, which
// outperformed a custom PIE masked loop on narrow anti-aliased glyph strips (6.6 vs 8.2 ms).
// Runs from IRAM so blend calls never incur PSRAM instruction-cache misses.
#pragma once

#include <cstdint>
#include <cstring>

#include "esp_attr.h"
#include "esphome/core/log.h"
#include "lvgl.h"
#include "lvgl_private.h"
#include "src/draw/sw/blend/lv_draw_sw_blend_private.h"
#include "src/draw/sw/blend/lv_draw_sw_blend_to_rgb565.h"
#include "src/draw/sw/lv_draw_sw.h"

namespace lvgl_pie_blend {

namespace detail {

static const char *const TAG = "lvgl_pie_blend";

inline bool &enabled_flag() {
  static bool en = true;
  return en;
}

// Fast 128-bit PIE solid RGB565 span fill. Assumes q0 already holds 8x color16.
// Note: esp.vst.128.ip requires a compressed base register (x8..x15), so pin the pointer to a0 (x10).
static inline void IRAM_ATTR fill_span_pie_q0(uint16_t *dst, int32_t count, uint16_t color16, uint32_t c32) {
  // Align to 16 bytes (8 RGB565 pixels) for esp.vst.128.ip
  while (count > 0 && (reinterpret_cast<uintptr_t>(dst) & 15U) != 0) {
    *dst++ = color16;
    count--;
  }
  int32_t n16 = count >> 3;  // number of 16-byte (8-pixel) vectors
  if (n16 > 0) {
    register uint16_t *dp asm("a0") = dst;
    while (n16 >= 4) {
      asm volatile(
          "esp.vst.128.ip q0, %0, 16\n"
          "esp.vst.128.ip q0, %0, 16\n"
          "esp.vst.128.ip q0, %0, 16\n"
          "esp.vst.128.ip q0, %0, 16\n"
          : "+r"(dp)
          :
          : "memory");
      n16 -= 4;
    }
    while (n16-- > 0) {
      asm volatile("esp.vst.128.ip q0, %0, 16\n" : "+r"(dp) : : "memory");
    }
    dst = dp;
  }
  count &= 7;
  if (count >= 2 && (reinterpret_cast<uintptr_t>(dst) & 3U) == 0) {
    auto *d32 = reinterpret_cast<uint32_t *>(dst);
    while (count >= 2) {
      *d32++ = c32;
      count -= 2;
    }
    dst = reinterpret_cast<uint16_t *>(d32);
  }
  while (count-- > 0) {
    *dst++ = color16;
  }
}

static void IRAM_ATTR blend_color_pie(lv_draw_sw_blend_fill_dsc_t *dsc) {
  const int32_t w = dsc->dest_w;
  const int32_t h = dsc->dest_h;
  if (w <= 0 || h <= 0) {
    return;
  }

  // Only accelerate unmasked full-opacity solid fills with 128-bit PIE vector stores
  // (cuts solid fill 3.8 -> 1.8 ms on 1280x800). Masked/opacity fills have many tiny glyph
  // strips where LVGL's scalar 32-bit mask fast-path is already faster (6.6 ms).
  if (dsc->mask_buf != nullptr || dsc->opa < LV_OPA_MAX) {
    lv_draw_sw_blend_color_to_rgb565(dsc);
    return;
  }

  const uint16_t color16 = lv_color_to_u16(dsc->color);
  const uint32_t c32 = static_cast<uint32_t>(color16) | (static_cast<uint32_t>(color16) << 16);
  auto *dest_u16 = static_cast<uint16_t *>(dsc->dest_buf);
  const int32_t dest_stride = dsc->dest_stride;

  // Broadcast 16-bit color across all 8 lanes of PIE vector register q0 (a0 = x10, valid compressed base reg).
  {
    register const uint16_t *cptr asm("a0") = &color16;
    asm volatile("esp.vldbc.16.ip q0, %0, 0\n" : "+r"(cptr) : "m"(color16) : "memory");
  }

  if (dest_stride == w * 2) {
    fill_span_pie_q0(dest_u16, w * h, color16, c32);
    return;
  }
  for (int32_t y = 0; y < h; y++) {
    fill_span_pie_q0(dest_u16, w, color16, c32);
    dest_u16 = reinterpret_cast<uint16_t *>(reinterpret_cast<uint8_t *>(dest_u16) + dest_stride);
  }
}

inline void blend_fill(lv_draw_sw_blend_fill_dsc_t *dsc) {
  if (enabled_flag()) blend_color_pie(dsc);
  else lv_draw_sw_blend_color_to_rgb565(dsc);
}

template<typename Fill, typename Image>
__attribute__((always_inline)) inline void blend_rgb565(lv_draw_task_t *t, const lv_draw_sw_blend_dsc_t *dsc,
                                                       Fill fill, Image image) {
  lv_area_t blend_area;
  if (!lv_area_intersect(&blend_area, dsc->blend_area, &t->clip_area)) {
    return;
  }

  lv_layer_t *layer = t->target_layer;
  if (layer == nullptr || layer->draw_buf == nullptr || layer->draw_buf->data == nullptr) {
    return;  // never seen in normal draws; a layer whose buffer failed to allocate must not fault here
  }
  const uint32_t layer_stride_byte = layer->draw_buf->header.stride;

  if (dsc->src_buf == nullptr) {
    lv_draw_sw_blend_fill_dsc_t fill_dsc{};
    fill_dsc.dest_w = lv_area_get_width(&blend_area);
    fill_dsc.dest_h = lv_area_get_height(&blend_area);
    fill_dsc.dest_stride = static_cast<int32_t>(layer_stride_byte);
    fill_dsc.opa = dsc->opa;
    fill_dsc.color = dsc->color;
    fill_dsc.mask_stride = 0;

    if (dsc->mask_buf == nullptr || dsc->mask_res == LV_DRAW_SW_MASK_RES_FULL_COVER) {
      fill_dsc.mask_buf = nullptr;
    } else {
      fill_dsc.mask_buf = dsc->mask_buf;
    }

    fill_dsc.relative_area = blend_area;
    lv_area_move(&fill_dsc.relative_area, -layer->buf_area.x1, -layer->buf_area.y1);
    fill_dsc.dest_buf = lv_draw_layer_go_to_xy(layer, blend_area.x1 - layer->buf_area.x1,
                                               blend_area.y1 - layer->buf_area.y1);
    if (fill_dsc.mask_buf != nullptr) {
      fill_dsc.mask_stride = dsc->mask_stride == 0 ? lv_area_get_width(dsc->mask_area) : dsc->mask_stride;
      fill_dsc.mask_buf += fill_dsc.mask_stride * (blend_area.y1 - dsc->mask_area->y1) +
                           (blend_area.x1 - dsc->mask_area->x1);
    }

    fill(&fill_dsc);
  } else {
    if (!lv_area_intersect(&blend_area, &blend_area, dsc->src_area)) {
      return;
    }
    if (dsc->mask_area && !lv_area_intersect(&blend_area, &blend_area, dsc->mask_area)) {
      return;
    }

    lv_draw_sw_blend_image_dsc_t image_dsc{};
    image_dsc.dest_w = lv_area_get_width(&blend_area);
    image_dsc.dest_h = lv_area_get_height(&blend_area);
    image_dsc.dest_stride = static_cast<int32_t>(layer_stride_byte);
    image_dsc.opa = dsc->opa;
    image_dsc.blend_mode = dsc->blend_mode;
    image_dsc.src_stride = dsc->src_stride;
    image_dsc.src_color_format = dsc->src_color_format;

    const auto *src_buf = static_cast<const uint8_t *>(dsc->src_buf);
    const uint32_t src_px_size = lv_color_format_get_bpp(dsc->src_color_format);
    src_buf += image_dsc.src_stride * (blend_area.y1 - dsc->src_area->y1);
    src_buf += ((blend_area.x1 - dsc->src_area->x1) * src_px_size) >> 3;
    image_dsc.src_buf = src_buf;

    if (dsc->mask_buf == nullptr || dsc->mask_res == LV_DRAW_SW_MASK_RES_FULL_COVER) {
      image_dsc.mask_buf = nullptr;
      image_dsc.mask_stride = 0;
    } else {
      image_dsc.mask_buf = dsc->mask_buf;
      image_dsc.mask_stride = dsc->mask_stride ? dsc->mask_stride : lv_area_get_width(dsc->mask_area);
      image_dsc.mask_buf += image_dsc.mask_stride * (blend_area.y1 - dsc->mask_area->y1) +
                            (blend_area.x1 - dsc->mask_area->x1);
    }

    image_dsc.relative_area = blend_area;
    lv_area_move(&image_dsc.relative_area, -layer->buf_area.x1, -layer->buf_area.y1);
    image_dsc.src_area = *dsc->src_area;
    lv_area_move(&image_dsc.src_area, -layer->buf_area.x1, -layer->buf_area.y1);
    image_dsc.dest_buf = lv_draw_layer_go_to_xy(layer, blend_area.x1 - layer->buf_area.x1,
                                                blend_area.y1 - layer->buf_area.y1);

    image(&image_dsc);
  }
}

static void IRAM_ATTR rgb565_blend_handler(lv_draw_task_t *t, const lv_draw_sw_blend_dsc_t *dsc) {
  blend_rgb565(t, dsc, blend_fill, lv_draw_sw_blend_image_to_rgb565);
}

}  // namespace detail

inline void set_enabled(bool en) {
  detail::enabled_flag() = en;
  ESP_LOGI(detail::TAG, "PIE SIMD RGB565 blend %s", en ? "enabled" : "disabled");
}


inline void install() {
  lv_draw_sw_custom_blend_handler_t h{};
  h.dest_cf = LV_COLOR_FORMAT_RGB565;
  h.handler = detail::rgb565_blend_handler;
  const bool ok = lv_draw_sw_register_blend_handler(&h);
  ESP_LOGI(detail::TAG, "PIE SIMD RGB565 blend handler %s", ok ? "installed" : "FAILED");
}

}  // namespace lvgl_pie_blend

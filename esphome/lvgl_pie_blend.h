// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// ESP32-P4 PIE 128-bit SIMD custom RGB565 blend handler for LVGL 9.
//
// Accelerates unmasked RGB565 color fills completely from IRAM:
//   1. Solid fills (mask == nullptr, opa >= LV_OPA_MAX): 4x unrolled 128-bit PIE
//      vector stores (32 pixels / 64 bytes per iteration; 4.2 -> 2.1 ms on 1280x800).
//   2. Translucent fills (mask == nullptr, opa < LV_OPA_MAX): 8-pixel 128-bit PIE QACC
//      constant-alpha RB+G blend (verified via boot self_test).
// Masked fills delegate directly to LVGL's scalar 32-bit fast path, which outperformed
// custom PIE masked loops on both narrow glyphs and rounded corners (5.2 vs 6.3-8.2 ms).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>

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

inline bool &IRAM_ATTR enabled_flag() {
  static bool en = true;
  return en;
}

inline bool &IRAM_ATTR opa_ok_flag() {
  static bool ok = false;
  return ok;
}

// Bit-exact match for LVGL's LV_COLOR_MIX_16_TO_16_PREPARED:
// fg_prep = (color16 | (color16 << 16)) & 0x07E0F81FU.
static inline uint16_t IRAM_ATTR mix_rgb565_scalar(uint32_t fg_prep, uint16_t bg, uint32_t a) {
  const uint32_t bg_prep = (static_cast<uint32_t>(bg) | (static_cast<uint32_t>(bg) << 16)) & 0x07E0F81FU;
  const uint32_t a5 = (a + 4U) >> 3;
  const uint32_t res = ((((fg_prep - bg_prep) * a5) >> 5) + bg_prep) & 0x07E0F81FU;
  return static_cast<uint16_t>((res >> 16) | res);
}

// Fast 128-bit PIE solid RGB565 span fill. Assumes q0 already holds 8x color16.
// Note: esp.vst.128.ip requires a PIE-capable AR (a0..a5, s0..s1, s8..s11, t3..t6), so pin pointers explicitly.
inline void IRAM_ATTR fill_span_pie_q0(uint16_t *dst, int32_t count, uint16_t color16, uint32_t c32) {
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

struct PieBlendConsts {
  uint16_t fg_rb;
  uint16_t fg_g;
  uint16_t mask_rb;
  uint16_t mask_g;
  uint16_t four;
  int16_t neg3;
  uint16_t thirty2;
  uint16_t a5;
  uint16_t inva5;
  uint16_t pad;
};

static inline PieBlendConsts IRAM_ATTR make_consts(uint16_t color16, uint16_t a5 = 0) {
  return {
      static_cast<uint16_t>(color16 & 0xF81FU),
      static_cast<uint16_t>(color16 & 0x07E0U),
      0xF81FU,
      0x07E0U,
      4U,
      -3,
      32U,
      a5,
      static_cast<uint16_t>(32U - a5),
      0U,
  };
}

// 128-bit PIE translucent unmasked fill: processes 8 pixels/iter using QACC RB+G blend (SAR = 5).
static __attribute__((noinline)) void IRAM_ATTR fill_opa_pie(uint16_t *dest_u16, int32_t w, int32_t h,
                                                            int32_t dest_stride, uint16_t color16, uint8_t opa) {
  const uint32_t a5 = (static_cast<uint32_t>(opa) + 4U) >> 3;
  if (a5 == 0) return;
  if (a5 >= 32U) {
    const uint32_t c32 = static_cast<uint32_t>(color16) | (static_cast<uint32_t>(color16) << 16);
    register const uint16_t *cptr asm("a0") = &color16;
    asm volatile("esp.vldbc.16.ip q0, %0, 0\n" : "+r"(cptr) : "m"(color16) : "memory");
    if (dest_stride == w * 2) {
      fill_span_pie_q0(dest_u16, w * h, color16, c32);
    } else {
      for (int32_t y = 0; y < h; y++) {
        fill_span_pie_q0(dest_u16, w, color16, c32);
        dest_u16 = reinterpret_cast<uint16_t *>(reinterpret_cast<uint8_t *>(dest_u16) + dest_stride);
      }
    }
    return;
  }

  const uint32_t fg_prep = (static_cast<uint32_t>(color16) | (static_cast<uint32_t>(color16) << 16)) & 0x07E0F81FU;
  const PieBlendConsts c = make_consts(color16, static_cast<uint16_t>(a5));
  {
    register const uint16_t *cp asm("a0") = &c.fg_rb;
    asm volatile(
        "esp.vldbc.16.ip q4, %0, 2\n"   // fg_rb
        "esp.vldbc.16.ip q5, %0, 2\n"   // fg_g
        "esp.vldbc.16.ip q6, %0, 2\n"   // 0xF81F
        "esp.vldbc.16.ip q7, %0, 8\n"   // 0x07E0, advance to a5 (+8 = 4 halfwords)
        "esp.vldbc.16.ip q0, %0, 2\n"   // a5
        "esp.vldbc.16.ip q1, %0, 0\n"   // 32 - a5
        : "+r"(cp)
        : "m"(c)
        : "memory");
  }

  if (dest_stride == w * 2) {
    w *= h;
    h = 1;
  }

  register const uint32_t sh5 asm("a4") = 5;
  for (int32_t y = 0; y < h; y++) {
    uint16_t *dp_cur = dest_u16;
    int32_t n = w;
    while (n > 0 && (reinterpret_cast<uintptr_t>(dp_cur) & 15U) != 0) {
      *dp_cur = mix_rgb565_scalar(fg_prep, *dp_cur, opa);
      dp_cur++;
      n--;
    }
    int32_t n8 = n >> 3;
    if (n8 > 0) {
      register uint16_t *dp asm("a0") = dp_cur;
      while (n8-- > 0) {
        asm volatile(
            "esp.vld.128.ip     q2, %0, 0\n"
            "esp.andq           q3, q2, q6\n"
            "esp.andq           q2, q2, q7\n"
            "esp.zero.qacc\n"
            "esp.vmulas.u16.qacc q4, q0\n"
            "esp.vmulas.u16.qacc q3, q1\n"
            "esp.srcmb.u16.qacc q3, %1, 0\n"
            "esp.andq           q3, q3, q6\n"
            "esp.zero.qacc\n"
            "esp.vmulas.u16.qacc q5, q0\n"
            "esp.vmulas.u16.qacc q2, q1\n"
            "esp.srcmb.u16.qacc q2, %1, 0\n"
            "esp.andq           q2, q2, q7\n"
            "esp.orq            q2, q3, q2\n"
            "esp.vst.128.ip     q2, %0, 16\n"
            : "+r"(dp)
            : "r"(sh5)
            : "memory");
      }
      dp_cur = dp;
    }
    n &= 7;
    while (n-- > 0) {
      *dp_cur = mix_rgb565_scalar(fg_prep, *dp_cur, opa);
      dp_cur++;
    }
    dest_u16 = reinterpret_cast<uint16_t *>(reinterpret_cast<uint8_t *>(dest_u16) + dest_stride);
  }
}

inline bool self_test() {
  alignas(16) uint16_t buf[32]{};
  const uint16_t fgs[] = {0x0000, 0xFFFF, 0xF800, 0x07E0, 0x001F, 0x6B4D, 0xA3C9, 0xEFE2};
  const uint16_t bgs[] = {0xFFFF, 0x0000, 0x1234, 0xF81F, 0x07E0, 0x39E7, 0xCE79, 0xEFE2};
  int max_dr = 0, max_dg = 0, max_db = 0;

  for (int off = 0; off < 4; off++) {
    const int w = 24 - off;
    for (uint16_t fg : fgs) {
      const uint32_t fg_prep = (static_cast<uint32_t>(fg) | (static_cast<uint32_t>(fg) << 16)) & 0x07E0F81FU;
      for (int opa = 8; opa < 252; opa += 15) {
        for (int i = 0; i < w; i++) buf[off + i] = bgs[(i + opa) & 7];
        fill_opa_pie(buf + off, w, 1, w * 2, fg, static_cast<uint8_t>(opa));
        for (int i = 0; i < w; i++) {
          const uint16_t ref = mix_rgb565_scalar(fg_prep, bgs[(i + opa) & 7], static_cast<uint32_t>(opa));
          const uint16_t got = buf[off + i];
          max_dr = std::max(max_dr, std::abs(static_cast<int>((got >> 11) & 31) - static_cast<int>((ref >> 11) & 31)));
          max_dg = std::max(max_dg, std::abs(static_cast<int>((got >> 5) & 63) - static_cast<int>((ref >> 5) & 63)));
          max_db = std::max(max_db, std::abs(static_cast<int>(got & 31) - static_cast<int>(ref & 31)));
        }
      }
    }
  }
  const bool pass = max_dr <= 1 && max_dg <= 1 && max_db <= 1;
  ESP_LOGI(TAG, "PIE opa self_test %s (max diff R=%d G=%d B=%d LSB)", pass ? "PASS" : "FAIL", max_dr, max_dg, max_db);
  return pass;
}

inline void IRAM_ATTR blend_color_pie(lv_draw_sw_blend_fill_dsc_t *dsc) {
  const int32_t w = dsc->dest_w;
  const int32_t h = dsc->dest_h;
  if (w <= 0 || h <= 0) {
    return;
  }

  if (dsc->mask_buf != nullptr) {
    lv_draw_sw_blend_color_to_rgb565(dsc);
    return;
  }

  const uint16_t color16 = lv_color_to_u16(dsc->color);
  auto *dest_u16 = static_cast<uint16_t *>(dsc->dest_buf);
  const int32_t dest_stride = dsc->dest_stride;

  if (dsc->opa >= LV_OPA_MAX) {
    const uint32_t c32 = static_cast<uint32_t>(color16) | (static_cast<uint32_t>(color16) << 16);
    register const uint16_t *cptr asm("a0") = &color16;
    asm volatile("esp.vldbc.16.ip q0, %0, 0\n" : "+r"(cptr) : "m"(color16) : "memory");
    if (dest_stride == w * 2) {
      fill_span_pie_q0(dest_u16, w * h, color16, c32);
      return;
    }
    for (int32_t y = 0; y < h; y++) {
      fill_span_pie_q0(dest_u16, w, color16, c32);
      dest_u16 = reinterpret_cast<uint16_t *>(reinterpret_cast<uint8_t *>(dest_u16) + dest_stride);
    }
    return;
  }

  if (opa_ok_flag()) {
    fill_opa_pie(dest_u16, w, h, dest_stride, color16, dsc->opa);
  } else {
    lv_draw_sw_blend_color_to_rgb565(dsc);
  }
}

inline void IRAM_ATTR blend_fill(lv_draw_sw_blend_fill_dsc_t *dsc) {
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

inline void IRAM_ATTR rgb565_blend_handler(lv_draw_task_t *t, const lv_draw_sw_blend_dsc_t *dsc) {
  blend_rgb565(t, dsc, blend_fill, lv_draw_sw_blend_image_to_rgb565);
}

}  // namespace detail

inline void set_enabled(bool en) {
  detail::enabled_flag() = en;
  ESP_LOGI(detail::TAG, "PIE SIMD RGB565 blend %s (opa_pie=%s)", en ? "enabled" : "disabled",
           detail::opa_ok_flag() ? "ok" : "off");
}

inline void install() {
  detail::opa_ok_flag() = detail::self_test();
  lv_draw_sw_custom_blend_handler_t h{};
  h.dest_cf = LV_COLOR_FORMAT_RGB565;
  h.handler = detail::rgb565_blend_handler;
  const bool ok = lv_draw_sw_register_blend_handler(&h);
  ESP_LOGI(detail::TAG, "PIE SIMD RGB565 blend handler %s", ok ? "installed" : "FAILED");
}

}  // namespace lvgl_pie_blend

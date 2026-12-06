// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Live hardware framebuffer screenshot endpoints (/screen.jpg and /screen.bmp) for Guition JC8012P4A1.
//
// Reads the live 800x1280 MIPI-DSI RGB565 framebuffer exposed by lvgl_rotation::framebuffer(),
// un-rotates it back to 1280x800 landscape, and serves it through ESPHome's web_server_base
// (inheriting its configured Digest authentication and origin checks):
//   - GET /screen.jpg : ESP32-P4 hardware JPEG encoder (quality 85, ~80-150 KB, fast over Wi-Fi)
//   - GET /screen.bmp : lossless 24-bit BMP streamed row-by-row (~3.8 KB row buffer)
#pragma once

#include <algorithm>
#include <cstdint>

#include "driver/jpeg_encode.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "lvgl_rotation.h"

namespace screen_capture {

namespace detail {

static const char *const TAG = "screen_capture";
constexpr uint32_t JPEG_QUALITY = 85;
constexpr int JPEG_TIMEOUT_MS = 2000;
constexpr size_t JPEG_OUT_MAX_BYTES = 512 * 1024;

inline void unpack_rgb565_bgr(uint16_t c, uint8_t *dst_bgr) {
  uint8_t r = static_cast<uint8_t>((c >> 11) & 0x1FU);
  uint8_t g = static_cast<uint8_t>((c >> 5) & 0x3FU);
  uint8_t b = static_cast<uint8_t>(c & 0x1FU);
  dst_bgr[0] = static_cast<uint8_t>((b << 3) | (b >> 2));
  dst_bgr[1] = static_cast<uint8_t>((g << 2) | (g >> 4));
  dst_bgr[2] = static_cast<uint8_t>((r << 3) | (r >> 2));
}

// Un-rotate 90° CW native framebuffer (fb_w=800 x fb_h=1280) back to landscape (out_w=1280 x out_h=800)
// in 32x32 tiles so PSRAM reads stay cache-friendly. Output is BGR888 as expected by IDF's JPEG encoder.
inline void unrotate_to_bgr888(const uint16_t *fb, uint32_t fb_w, uint32_t fb_h, uint8_t *dst) {
  const uint32_t out_w = fb_h;
  const uint32_t out_h = fb_w;
  const size_t dst_stride = static_cast<size_t>(out_w) * 3U;
  constexpr uint32_t TILE = 32;

  for (uint32_t lx0 = 0; lx0 < out_w; lx0 += TILE) {
    const uint32_t lx_end = std::min(lx0 + TILE, out_w);
    for (uint32_t ly0 = 0; ly0 < out_h; ly0 += TILE) {
      const uint32_t ly_end = std::min(ly0 + TILE, out_h);
      for (uint32_t lx = lx0; lx < lx_end; lx++) {
        const uint16_t *fb_row = fb + static_cast<size_t>(lx) * fb_w;
        for (uint32_t ly = ly0; ly < ly_end; ly++) {
          const uint16_t px = fb_row[fb_w - 1U - ly];
          unpack_rgb565_bgr(px, dst + static_cast<size_t>(ly) * dst_stride + static_cast<size_t>(lx) * 3U);
        }
      }
    }
  }
}

inline void serve_jpeg(esphome::web_server_idf::AsyncWebServerRequest *request, uint16_t *fb, uint32_t fb_w,
                       uint32_t fb_h) {
  const uint32_t t0 = esphome::millis();
  const uint32_t out_w = fb_h;
  const uint32_t out_h = fb_w;
  const size_t raw_size = static_cast<size_t>(out_w) * out_h * 3U;

  // Synchronize with Core 1 CPU-direct flushes so M2C invalidation never discards dirty L2 cache lines.
  const bool locked = lvgl_rotation::lock_fb(200);
  esp_cache_msync(fb, static_cast<size_t>(fb_w) * fb_h * sizeof(uint16_t),
                  ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  if (locked) lvgl_rotation::unlock_fb();

  jpeg_encode_memory_alloc_cfg_t in_cfg{};
  in_cfg.buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER;
  jpeg_encode_memory_alloc_cfg_t out_cfg{};
  out_cfg.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER;

  size_t in_cap = 0;
  size_t out_cap = 0;
  auto *in_buf = static_cast<uint8_t *>(jpeg_alloc_encoder_mem(raw_size, &in_cfg, &in_cap));
  auto *out_buf =
      in_buf != nullptr ? static_cast<uint8_t *>(jpeg_alloc_encoder_mem(JPEG_OUT_MAX_BYTES, &out_cfg, &out_cap))
                        : nullptr;
  if (in_buf == nullptr || out_buf == nullptr) {
    if (in_buf != nullptr) heap_caps_free(in_buf);
    if (out_buf != nullptr) heap_caps_free(out_buf);
    request->send(503, "text/plain", "Out of PSRAM for JPEG capture");
    return;
  }

  unrotate_to_bgr888(fb, fb_w, fb_h, in_buf);

  jpeg_encoder_handle_t enc = nullptr;
  jpeg_encode_engine_cfg_t eng_cfg{};
  eng_cfg.timeout_ms = JPEG_TIMEOUT_MS;
  jpeg_encode_cfg_t cfg{};
  cfg.width = out_w;
  cfg.height = out_h;
  cfg.src_type = JPEG_ENCODE_IN_FORMAT_RGB888;
  cfg.sub_sample = JPEG_DOWN_SAMPLING_YUV420;
  cfg.image_quality = JPEG_QUALITY;

  uint32_t jpg_len = 0;
  esp_err_t err = jpeg_new_encoder_engine(&eng_cfg, &enc);
  if (err == ESP_OK) {
    err = jpeg_encoder_process(enc, &cfg, in_buf, static_cast<uint32_t>(raw_size), out_buf,
                               static_cast<uint32_t>(out_cap), &jpg_len);
  }
  if (enc != nullptr) {
    jpeg_del_encoder_engine(enc);
  }
  heap_caps_free(in_buf);

  if (err != ESP_OK || jpg_len == 0) {
    ESP_LOGW(TAG, "HW JPEG encode failed: %s", esp_err_to_name(err));
    heap_caps_free(out_buf);
    request->send(500, "text/plain", "Hardware JPEG encode failed");
    return;
  }

  httpd_req_t *r = *request;
  httpd_resp_set_type(r, "image/jpeg");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  httpd_resp_send(r, reinterpret_cast<const char *>(out_buf), static_cast<ssize_t>(jpg_len));
  heap_caps_free(out_buf);

  ESP_LOGI(TAG, "Captured /screen.jpg (%lux%lu, %lu B) in %lu ms", static_cast<unsigned long>(out_w),
           static_cast<unsigned long>(out_h), static_cast<unsigned long>(jpg_len),
           static_cast<unsigned long>(esphome::millis() - t0));
}

inline void serve_bmp(esphome::web_server_idf::AsyncWebServerRequest *request, uint16_t *fb, uint32_t fb_w,
                      uint32_t fb_h) {
  const uint32_t out_w = fb_h;
  const uint32_t out_h = fb_w;
  const uint32_t row_bytes = (out_w * 3U + 3U) & ~3U;
  const uint32_t img_bytes = row_bytes * out_h;
  const uint32_t file_bytes = 54U + img_bytes;

  const bool locked = lvgl_rotation::lock_fb(200);
  esp_cache_msync(fb, static_cast<size_t>(fb_w) * fb_h * sizeof(uint16_t),
                  ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  if (locked) lvgl_rotation::unlock_fb();

  auto *row = static_cast<uint8_t *>(heap_caps_calloc(1, row_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (row == nullptr) {
    request->send(503, "text/plain", "Out of memory for BMP row");
    return;
  }

  uint8_t hdr[54] = {};
  hdr[0] = 'B';
  hdr[1] = 'M';
  hdr[2] = file_bytes & 0xFFU;
  hdr[3] = (file_bytes >> 8) & 0xFFU;
  hdr[4] = (file_bytes >> 16) & 0xFFU;
  hdr[5] = (file_bytes >> 24) & 0xFFU;
  hdr[10] = 54;
  hdr[14] = 40;
  hdr[18] = out_w & 0xFFU;
  hdr[19] = (out_w >> 8) & 0xFFU;
  hdr[22] = out_h & 0xFFU;
  hdr[23] = (out_h >> 8) & 0xFFU;
  hdr[26] = 1;
  hdr[28] = 24;
  hdr[34] = img_bytes & 0xFFU;
  hdr[35] = (img_bytes >> 8) & 0xFFU;
  hdr[36] = (img_bytes >> 16) & 0xFFU;
  hdr[37] = (img_bytes >> 24) & 0xFFU;

  httpd_req_t *r = *request;
  httpd_resp_set_type(r, "image/bmp");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");

  bool ok = httpd_resp_send_chunk(r, reinterpret_cast<const char *>(hdr), sizeof(hdr)) == ESP_OK;
  for (int32_t ly = static_cast<int32_t>(out_h) - 1; ly >= 0 && ok; ly--) {
    const uint32_t fb_x = fb_w - 1U - static_cast<uint32_t>(ly);
    for (uint32_t lx = 0; lx < out_w; lx++) {
      unpack_rgb565_bgr(fb[static_cast<size_t>(lx) * fb_w + fb_x], row + static_cast<size_t>(lx) * 3U);
    }
    ok = httpd_resp_send_chunk(r, reinterpret_cast<const char *>(row), static_cast<ssize_t>(row_bytes)) == ESP_OK;
  }
  if (ok) {
    httpd_resp_send_chunk(r, nullptr, 0);
  }
  heap_caps_free(row);
}

class ScreenCaptureHandler : public esphome::web_server_idf::AsyncWebHandler {
 public:
  bool canHandle(esphome::web_server_idf::AsyncWebServerRequest *request) const override {
    if (request->method() != HTTP_GET) {
      return false;
    }
    char buf[esphome::web_server_idf::AsyncWebServerRequest::URL_BUF_SIZE];
    auto url = request->url_to(buf);
    return url == "/screen.jpg" || url == "/screen.bmp";
  }

  void handleRequest(esphome::web_server_idf::AsyncWebServerRequest *request) override {
    uint16_t *fb = nullptr;
    uint32_t fb_w = 0;
    uint32_t fb_h = 0;
    if (!lvgl_rotation::framebuffer(fb, fb_w, fb_h)) {
      request->send(503, "text/plain", "Framebuffer unavailable");
      return;
    }
    char buf[esphome::web_server_idf::AsyncWebServerRequest::URL_BUF_SIZE];
    auto url = request->url_to(buf);
    if (url == "/screen.bmp") {
      serve_bmp(request, fb, fb_w, fb_h);
    } else {
      serve_jpeg(request, fb, fb_w, fb_h);
    }
  }
};

}  // namespace detail

inline void install() {
  static bool installed = false;
  if (installed || esphome::web_server_base::global_web_server_base == nullptr) {
    return;
  }
  esphome::web_server_base::global_web_server_base->add_handler(new detail::ScreenCaptureHandler());
  installed = true;
  ESP_LOGI(detail::TAG, "Registered /screen.jpg and /screen.bmp");
}

}  // namespace screen_capture

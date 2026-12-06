// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Off-loop HTTP JPEG image loader pinned to Core 0 (ESP32-P4).
//
// Why this exists: ESPHome's online_image downloads and decodes on loopTask (Core 1), blocking LVGL
// and touch for 200-970 ms on track changes, camera popups and radar refreshes. Here:
//  * Core 1 calls async_image::fetch(slot, url) -> enqueues the latest URL under a mutex (<10 us)
//    and wakes a persistent Core 0 FreeRTOS task.
//  * Core 0 downloads the JPEG via esp_http_client and decodes it straight into the slot's inactive
//    PSRAM RGB565 buffer using the ESP32-P4 hardware JPEG decoder when geometry/sampling match
//    (~3-5 ms for 480x640), falling back automatically to software JPEGDEC otherwise.
//  * Live view: start_stream(slot, url) runs a second Core 0 task that decodes an MJPEG stream frame by frame
//    into the same double buffer (skipping stale buffered frames; stop_stream() ends it; stream_stats() for the UI).
//  * Core 1 calls async_image::has_ready() / take_ready() (every 16 ms) to swap the double buffer and update
//    the LVGL image widget safely on the UI thread.
#pragma once

#include <JPEGDEC.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>

#include "driver/jpeg_decode.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "panel_task.h"

namespace async_image {

enum class Slot : uint8_t {
  RADAR = 0,   // 544x460
  CAMERA = 1,  // 480x640
  ART = 2,     // 288x288 (16-px aligned for HW JPEG)
  COUNT = 3,
};

namespace detail {

static const char *const TAG = "async_img";
constexpr size_t MAX_HTTP_BYTES = 256 * 1024;
constexpr int HTTP_TIMEOUT_MS = 4000;
constexpr uint32_t WORKER_STACK_BYTES = 8192;
constexpr int HW_JPEG_TIMEOUT_MS = 60;

struct DecodeTarget {
  uint16_t *dst{nullptr};
  int dst_w{0};
  int dst_h{0};
};

struct SlotState {
  const char *name{""};
  uint16_t max_w{0};
  uint16_t max_h{0};
  uint16_t *buf[2]{nullptr, nullptr};
  size_t buf_bytes{0};
  uint8_t active_idx{0};
  uint16_t active_w{0};
  uint16_t active_h{0};
  size_t active_jpg_len{0};
  uint64_t active_jpg_hash{0};
  lv_image_dsc_t dsc{};

  // Protected by RuntimeState::lock
  bool pending{false};
  std::string pending_url;
  uint32_t next_seq{0};     // last sequence number handed out by fetch()
  uint32_t pending_seq{0};  // request queued in pending_url
  uint32_t result_seq{0};   // request that produced the current ready/failed result (0 = stream frame)
  bool ready{false};
  bool ready_changed{false};
  bool failed{false};
  uint8_t ready_idx{0};
  uint16_t ready_w{0};
  uint16_t ready_h{0};
  size_t ready_jpg_len{0};
  uint64_t ready_jpg_hash{0};
  bool writing{false};  // a decoder (worker or stream task) owns the back buffer right now
};

struct RuntimeState {
  SemaphoreHandle_t lock{nullptr};
  SemaphoreHandle_t hw_lock{nullptr};
  TaskHandle_t worker{nullptr};
  uint8_t *http_buf{nullptr};
  JPEGDEC *decoder{nullptr};
  jpeg_decoder_handle_t hw_dec{nullptr};
  uint8_t *hw_in_buf{nullptr};
  size_t hw_in_cap{0};
  std::atomic<uint8_t> ready_mask{0};
  SlotState slots[static_cast<size_t>(Slot::COUNT)]{};
  bool initialized{false};
};

inline RuntimeState &state() {
  static RuntimeState s{};
  return s;
}

inline int jpeg_draw_cb(JPEGDRAW *p) {
  auto *t = static_cast<DecodeTarget *>(p->pUser);
  if (t == nullptr || t->dst == nullptr || p->pPixels == nullptr) {
    return 0;
  }
  const int copy_w = std::min(p->iWidthUsed, t->dst_w - p->x);
  const int copy_h = std::min(p->iHeight, t->dst_h - p->y);
  if (copy_w <= 0 || copy_h <= 0 || p->x < 0 || p->y < 0) {
    return 1;
  }
  const uint16_t *src = p->pPixels;
  for (int row = 0; row < copy_h; row++) {
    uint16_t *dst_row = t->dst + static_cast<size_t>(p->y + row) * t->dst_w + p->x;
    std::memcpy(dst_row, src + static_cast<size_t>(row) * p->iWidth, static_cast<size_t>(copy_w) * sizeof(uint16_t));
  }
  return 1;
}

inline bool allocate_slot_buffers(SlotState &sl) {
  // Pad to 16-pixel macroblock boundaries and use jpeg_alloc_decoder_mem() so buffers satisfy
  // 2D-DMA + L2 cache-line alignment for the ESP32-P4 hardware JPEG decoder.
  const uint32_t pad_w = (static_cast<uint32_t>(sl.max_w) + 15U) & ~15U;
  const uint32_t pad_h = (static_cast<uint32_t>(sl.max_h) + 15U) & ~15U;
  const size_t need = static_cast<size_t>(pad_w) * pad_h * sizeof(uint16_t);
  jpeg_decode_memory_alloc_cfg_t out_cfg{};
  out_cfg.buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER;
  for (int i = 0; i < 2; i++) {
    if (sl.buf[i] == nullptr) {
      size_t alloc_sz = 0;
      sl.buf[i] = static_cast<uint16_t *>(jpeg_alloc_decoder_mem(need, &out_cfg, &alloc_sz));
      if (sl.buf[i] == nullptr) {
        ESP_LOGE(TAG, "%s: failed to allocate %zu B in PSRAM", sl.name, need);
        return false;
      }
      sl.buf_bytes = alloc_sz;
    }
  }
  return true;
}

inline bool slot_ready_for_decode(const SlotState &sl) { return sl.buf[0] != nullptr && sl.buf[1] != nullptr; }

inline int download_url(const std::string &url, uint8_t *buf, size_t cap) {
  esp_http_client_config_t cfg{};
  cfg.url = url.c_str();
  cfg.method = HTTP_METHOD_GET;
  cfg.timeout_ms = HTTP_TIMEOUT_MS;
  cfg.buffer_size = 8192;
  cfg.buffer_size_tx = 1024;
  cfg.skip_cert_common_name_check = true;

  esp_http_client_handle_t client = esp_http_client_init(&cfg);
  if (client == nullptr) {
    return -1;
  }

  int total = -1;
  esp_err_t err = esp_http_client_open(client, 0);
  if (err == ESP_OK) {
    const int64_t content_len = esp_http_client_fetch_headers(client);
    const int status = esp_http_client_get_status_code(client);
    if (status == 200 && (content_len <= 0 || static_cast<size_t>(content_len) <= cap)) {
      total = 0;
      while (static_cast<size_t>(total) < cap) {
        const int n = esp_http_client_read(client, reinterpret_cast<char *>(buf + total),
                                           static_cast<int>(cap - static_cast<size_t>(total)));
        if (n < 0) {
          total = -1;
          break;
        }
        if (n == 0) {
          break;
        }
        total += n;
      }
      if (total > 0 && static_cast<size_t>(total) == cap) {
        // Check whether body exceeded cap
        char extra = 0;
        if (esp_http_client_read(client, &extra, 1) > 0) {
          ESP_LOGW(TAG, "Response >%zu B truncated for %s", cap, url.c_str());
          total = -1;
        }
      }
      if (total >= 0 && (content_len > 0 || esp_http_client_is_chunked_response(client)) &&
          !esp_http_client_is_complete_data_received(client)) {
        ESP_LOGW(TAG, "Incomplete response (%d/%lld B) for %s", total, static_cast<long long>(content_len),
                 url.c_str());
        total = -1;
      }
    } else {
      ESP_LOGW(TAG, "HTTP %d (len=%lld) for %s", status, static_cast<long long>(content_len), url.c_str());
    }
  } else {
    ESP_LOGW(TAG, "HTTP open failed (%s) for %s", esp_err_to_name(err), url.c_str());
  }

  esp_http_client_close(client);
  esp_http_client_cleanup(client);
  return total;
}

inline uint64_t fnv1a_64(const uint8_t *data, size_t len) {
  uint64_t h = 14695981039346656037ULL;
  for (size_t i = 0; i < len; i++) {
    h ^= data[i];
    h *= 1099511628211ULL;
  }
  return h;
}

// Take a slot's back buffer for decoding. Waits while the other decoder (worker or stream task) holds it.
// If the incoming JPEG matches the frame already queued or displayed in this slot, sets `out_unchanged = true`
// and skips claiming/decoding (while still notifying Core 1 so a newly shown widget can bind the existing frame
// without advancing its "Last frame" timestamp). Never returns the buffer on screen.
inline uint8_t claim_back_buffer(SlotState &sl, size_t jpg_len, uint64_t jpg_hash, bool &out_unchanged,
                                 bool skip_dedup = false, uint32_t seq = 0) {
  auto &st = state();
  const uint8_t bit = static_cast<uint8_t>(1U << static_cast<size_t>(&sl - st.slots));
  out_unchanged = false;
  xSemaphoreTake(st.lock, portMAX_DELAY);
  while (sl.writing) {
    xSemaphoreGive(st.lock);
    vTaskDelay(pdMS_TO_TICKS(2));
    xSemaphoreTake(st.lock, portMAX_DELAY);
  }
  if (!skip_dedup && sl.ready && sl.ready_jpg_len == jpg_len && sl.ready_jpg_hash == jpg_hash) {
    sl.result_seq = seq;
    out_unchanged = true;
    xSemaphoreGive(st.lock);
    return sl.ready_idx;
  }
  if (!skip_dedup && !sl.ready && sl.active_w > 0 && sl.active_jpg_len == jpg_len && sl.active_jpg_hash == jpg_hash) {
    sl.ready_idx = sl.active_idx;
    sl.ready_w = sl.active_w;
    sl.ready_h = sl.active_h;
    sl.ready_jpg_len = jpg_len;
    sl.ready_jpg_hash = jpg_hash;
    sl.ready_changed = false;
    sl.ready = true;
    sl.failed = false;
    sl.result_seq = seq;
    st.ready_mask.fetch_or(bit, std::memory_order_release);
    out_unchanged = true;
    xSemaphoreGive(st.lock);
    return sl.active_idx;
  }
  sl.writing = true;
  uint8_t idx;
  if (sl.ready && sl.ready_idx != sl.active_idx) {
    idx = sl.ready_idx;
  } else {
    idx = static_cast<uint8_t>(1 - sl.active_idx);
  }
  if (sl.ready) {
    sl.ready = false;
    if (!sl.failed) {
      st.ready_mask.fetch_and(static_cast<uint8_t>(~bit), std::memory_order_release);
    }
  }
  xSemaphoreGive(st.lock);
  return idx;
}

// Release the back buffer claimed with claim_back_buffer(); on success it becomes the slot's ready frame.
inline void publish_locked(SlotState &sl, bool ok, uint8_t idx, uint16_t w, uint16_t h, size_t jpg_len,
                           uint64_t jpg_hash, uint32_t seq = 0) {
  auto &st = state();
  const uint8_t bit = static_cast<uint8_t>(1U << static_cast<size_t>(&sl - st.slots));
  sl.result_seq = seq;
  if (ok) {
    sl.ready_idx = idx;
    sl.ready_w = w;
    sl.ready_h = h;
    sl.ready_jpg_len = jpg_len;
    sl.ready_jpg_hash = jpg_hash;
    sl.ready_changed = true;
    sl.ready = true;
    sl.failed = false;
  } else {
    sl.ready = false;
    sl.ready_changed = false;
    sl.failed = true;
  }
  st.ready_mask.fetch_or(bit, std::memory_order_release);
}

inline void publish(SlotState &sl, bool ok, uint8_t idx, uint16_t w, uint16_t h, size_t jpg_len, uint64_t jpg_hash,
                    bool claimed, uint32_t seq = 0) {
  auto &st = state();
  xSemaphoreTake(st.lock, portMAX_DELAY);
  if (claimed) {
    sl.writing = false;
  }
  publish_locked(sl, ok, idx, w, h, jpg_len, jpg_hash, seq);
  xSemaphoreGive(st.lock);
}

inline bool decode_hw(const uint8_t *data, int len, SlotState &sl, uint8_t idx, uint16_t &out_w, uint16_t &out_h) {
  auto &st = state();
  if (st.hw_dec == nullptr || st.hw_in_buf == nullptr || st.hw_lock == nullptr || len <= 0 ||
      static_cast<size_t>(len) > st.hw_in_cap) {
    return false;
  }
  jpeg_decode_picture_info_t info{};
  if (jpeg_decoder_get_info(data, static_cast<uint32_t>(len), &info) != ESP_OK) {
    return false;
  }
  // Require 16-pixel width alignment so decoded stride == width * 2 with zero row padding,
  // and color sampling (HW decoder only converts YUV420/422/444 -> RGB565).
  if (info.width == 0 || info.height == 0 || info.width > sl.max_w || info.height > sl.max_h ||
      (info.width & 15U) != 0 || info.sample_method == JPEG_DOWN_SAMPLING_GRAY) {
    return false;
  }
  const uint32_t pad_h = (info.height + 15U) & ~15U;
  if (static_cast<size_t>(info.width) * pad_h * sizeof(uint16_t) > sl.buf_bytes) {
    return false;
  }

  xSemaphoreTake(st.hw_lock, portMAX_DELAY);
  std::memcpy(st.hw_in_buf, data, static_cast<size_t>(len));
  jpeg_decode_cfg_t cfg{};
  cfg.output_format = JPEG_DECODE_OUT_FORMAT_RGB565;
  cfg.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR;  // little-endian RGB565 for LVGL
  cfg.conv_std = JPEG_YUV_RGB_CONV_STD_BT601;
  uint32_t out_size = 0;
  const esp_err_t ret = jpeg_decoder_process(st.hw_dec, &cfg, st.hw_in_buf, static_cast<uint32_t>(len),
                                             reinterpret_cast<uint8_t *>(sl.buf[idx]),
                                             static_cast<uint32_t>(sl.buf_bytes), &out_size);
  static uint32_t warn_cnt = 0;
  const bool warn = ret != ESP_OK && warn_cnt < 5;
  if (warn) ++warn_cnt;
  xSemaphoreGive(st.hw_lock);
  if (ret == ESP_OK) {
    out_w = static_cast<uint16_t>(info.width);
    out_h = static_cast<uint16_t>(info.height);
    return true;
  }
  if (warn) {
    ESP_LOGW(TAG, "%s: HW JPEG decode failed (%s), falling back to SW", sl.name, esp_err_to_name(ret));
  }
  return false;
}

inline bool decode_sw(JPEGDEC *decoder, uint8_t *data, int len, SlotState &sl, uint8_t idx, uint16_t &out_w,
                      uint16_t &out_h) {
  bool ok = false;
  if (decoder->openRAM(data, len, jpeg_draw_cb) == 1) {
    const int iw = decoder->getWidth();
    const int ih = decoder->getHeight();
    if (iw > 0 && ih > 0) {
      out_w = static_cast<uint16_t>(std::min<int>(iw, sl.max_w));
      out_h = static_cast<uint16_t>(std::min<int>(ih, sl.max_h));
      DecodeTarget target{sl.buf[idx], out_w, out_h};
      decoder->setUserPointer(&target);
      decoder->setPixelType(RGB565_LITTLE_ENDIAN);
      ok = (decoder->decode(0, 0, 0) == 1);
    }
    decoder->close();
  } else {
    ESP_LOGW(TAG, "%s: JPEG open failed (%d B)", sl.name, len);
  }
  return ok;
}

inline bool decode_into(JPEGDEC *decoder, uint8_t *data, int len, SlotState &sl, uint8_t idx, uint16_t &out_w,
                        uint16_t &out_h, bool *used_hw = nullptr) {
  if (decode_hw(data, len, sl, idx, out_w, out_h)) {
    if (used_hw != nullptr) {
      *used_hw = true;
    }
    return true;
  }
  if (used_hw != nullptr) {
    *used_hw = false;
  }
  return decode_sw(decoder, data, len, sl, idx, out_w, out_h);
}

inline void worker_task(void * /*arg*/) {
  auto &st = state();
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

    bool did_work = true;
    while (did_work) {
      did_work = false;
      for (size_t i = 0; i < static_cast<size_t>(Slot::COUNT); i++) {
        auto &sl = st.slots[i];
        std::string url;
        uint32_t seq = 0;

        xSemaphoreTake(st.lock, portMAX_DELAY);
        if (sl.pending) {
          url = sl.pending_url;
          seq = sl.pending_seq;
          sl.pending = false;
          did_work = true;
        }
        xSemaphoreGive(st.lock);

        if (url.empty()) {
          continue;
        }

        const uint32_t t0 = esphome::millis();
        const int len = download_url(url, st.http_buf, MAX_HTTP_BYTES);
        const uint32_t t_http = esphome::millis() - t0;

        bool ok = false;
        bool used_hw = false;
        bool unchanged = false;
        uint16_t out_w = 0;
        uint16_t out_h = 0;
        uint32_t t_dec = 0;
        uint8_t idx = 0;
        const bool can_decode = len > 0 && slot_ready_for_decode(sl);
        size_t jpg_len = 0;
        uint64_t jpg_hash = 0;
        if (can_decode) {
          jpg_len = static_cast<size_t>(len);
          jpg_hash = fnv1a_64(st.http_buf, jpg_len);
          idx = claim_back_buffer(sl, jpg_len, jpg_hash, unchanged, false, seq);
          if (!unchanged) {
            const uint32_t td0 = esphome::millis();
            ok = decode_into(st.decoder, st.http_buf, len, sl, idx, out_w, out_h, &used_hw);
            t_dec = esphome::millis() - td0;
            publish(sl, ok, idx, out_w, out_h, jpg_len, jpg_hash, true, seq);
          }
        } else {
          publish(sl, false, 0, 0, 0, 0, 0, false, seq);
        }

        if (unchanged) {
          ESP_LOGI(TAG, "%s unchanged (%d B) in %lu ms on Core %d", sl.name, len,
                   static_cast<unsigned long>(t_http), xPortGetCoreID());
        } else if (ok) {
          ESP_LOGI(TAG, "%s loaded %ux%u (%d B) in %lu ms [http %lu + %s dec %lu] on Core %d", sl.name,
                   static_cast<unsigned>(out_w), static_cast<unsigned>(out_h), len,
                   static_cast<unsigned long>(t_http + t_dec), static_cast<unsigned long>(t_http),
                   used_hw ? "HW" : "SW", static_cast<unsigned long>(t_dec), xPortGetCoreID());
        }
      }
    }
  }
}

// ---------- Live stream (MJPEG over HTTP) ----------
// A second core-0 task reads a multipart/x-mixed-replace stream from the companion and decodes each frame into
// the slot's back buffer, with its own HTTP buffer and decoder so radar/art downloads keep working meanwhile.
constexpr size_t STREAM_BUF_BYTES = 192 * 1024;
constexpr int STREAM_READ_TIMEOUT_MS = 500;
constexpr uint32_t STREAM_IDLE_RECONNECT_MS = 6000;

struct StreamState {
  TaskHandle_t task{nullptr};
  uint8_t *buf{nullptr};
  JPEGDEC *decoder{nullptr};
  // Protected by RuntimeState::lock
  bool want{false};
  uint32_t generation{0};
  std::string url;
  Slot slot{Slot::CAMERA};
  // Written by the stream task (and reset on start_stream), read by the UI via atomics
  std::atomic<bool> connected{false};
  std::atomic<uint32_t> frames{0};
  std::atomic<uint32_t> last_frame_ms{0};
  std::atomic<uint32_t> last_dec_us{0};
  std::atomic<bool> hw_decode{false};
};

inline StreamState &stream_state() {
  static StreamState s{};
  return s;
}

inline bool stream_current(uint32_t generation) {
  auto &st = state();
  auto &ss = stream_state();
  xSemaphoreTake(st.lock, portMAX_DELAY);
  const bool current = ss.want && ss.generation == generation;
  xSemaphoreGive(st.lock);
  return current;
}

// Release the back buffer for a stream frame, publishing it only if `generation` is still active so a frame
// decoded while stopping or switching cameras can never flash on screen.
inline bool publish_stream(SlotState &sl, uint32_t generation, bool ok, uint8_t idx, uint16_t w, uint16_t h,
                           size_t jpg_len, uint64_t jpg_hash) {
  auto &st = state();
  auto &ss = stream_state();
  xSemaphoreTake(st.lock, portMAX_DELAY);
  sl.writing = false;
  const bool current = ss.want && ss.generation == generation;
  if (current) {
    publish_locked(sl, ok, idx, w, h, jpg_len, jpg_hash);
  }
  xSemaphoreGive(st.lock);
  return current;
}

// Parse "Content-Length: N" from one part's header block (case-insensitive key, bounded to hdr[0..n)). -1 if missing.
inline int part_length(const char *hdr, size_t n) {
  static const char KEY[] = "content-length:";
  constexpr size_t KEY_LEN = sizeof(KEY) - 1;
  for (size_t i = 0; i + KEY_LEN <= n; i++) {
    size_t k = 0;
    while (k < KEY_LEN && std::tolower(static_cast<unsigned char>(hdr[i + k])) == KEY[k]) k++;
    if (k == KEY_LEN) {
      size_t j = i + KEY_LEN;
      while (j < n && (hdr[j] == ' ' || hdr[j] == '\t')) j++;
      if (j >= n || !std::isdigit(static_cast<unsigned char>(hdr[j]))) {
        return -1;
      }
      uint32_t val = 0;
      while (j < n && std::isdigit(static_cast<unsigned char>(hdr[j]))) {
        const uint32_t digit = static_cast<uint32_t>(hdr[j] - '0');
        if (val > (STREAM_BUF_BYTES / 10U) + 1U) {
          return -1;
        }
        val = val * 10U + digit;
        j++;
      }
      return static_cast<int>(val);
    }
  }
  return -1;
}

// Inspect one multipart part starting at `offset` in `buf[0..fill)`.
// Returns:  1 = complete frame (out_jpg_off, out_jpg_len, out_part_end set)
//           0 = header parsed (out_part_end > 0) or header incomplete (out_part_end == 0); need more bytes
//          -1 = invalid header/length; caller should resync
inline int parse_part(const uint8_t *buf, size_t fill, size_t offset, size_t &out_jpg_off, size_t &out_jpg_len,
                      size_t &out_part_end) {
  const char *data = reinterpret_cast<const char *>(buf);
  out_jpg_off = 0;
  out_jpg_len = 0;
  out_part_end = 0;
  size_t hdr_end = 0;
  bool found = false;
  for (size_t i = offset; i + 3 < fill; i++) {
    if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n') {
      hdr_end = i;
      found = true;
      break;
    }
  }
  if (!found) {
    return (fill - offset > 2048) ? -1 : 0;
  }
  const int len = part_length(data + offset, hdr_end - offset);
  if (len <= 0 || (hdr_end - offset) + 4 + static_cast<size_t>(len) > STREAM_BUF_BYTES) {
    return -1;
  }
  out_jpg_off = hdr_end + 4;
  out_jpg_len = static_cast<size_t>(len);
  out_part_end = out_jpg_off + out_jpg_len;
  return (fill >= out_part_end) ? 1 : 0;
}

inline void run_stream(const std::string &url, uint32_t generation, SlotState &sl) {
  auto &ss = stream_state();
  esp_http_client_config_t cfg{};
  cfg.url = url.c_str();
  cfg.method = HTTP_METHOD_GET;
  cfg.timeout_ms = STREAM_READ_TIMEOUT_MS;
  cfg.buffer_size = 16384;
  cfg.buffer_size_tx = 1024;
  esp_http_client_handle_t client = esp_http_client_init(&cfg);
  if (client == nullptr) {
    return;
  }
  if (esp_http_client_open(client, 0) != ESP_OK) {
    ESP_LOGW(TAG, "stream: connect failed (%s)", url.c_str());
    esp_http_client_cleanup(client);
    return;
  }
  esp_http_client_fetch_headers(client);
  if (esp_http_client_get_status_code(client) != 200) {
    ESP_LOGW(TAG, "stream: HTTP %d (%s)", esp_http_client_get_status_code(client), url.c_str());
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return;
  }
  ss.connected.store(true, std::memory_order_relaxed);
  ESP_LOGI(TAG, "stream: connected (%s)", url.c_str());

  size_t fill = 0;
  size_t cached_jpg_off = 0;
  size_t cached_jpg_len = 0;
  size_t cached_need = 0;
  uint32_t idle_since = esphome::millis();
  int64_t part_read_start_us = 0;
  uint32_t eagain_streak = 0;
  uint64_t stream_seq = 1;
  while (stream_current(generation)) {
    if (cached_need == 0) {
      const int pr = parse_part(ss.buf, fill, 0, cached_jpg_off, cached_jpg_len, cached_need);
      if (pr < 0) {
        ESP_LOGW(TAG, "stream: bad part, resyncing");
        fill = 0;
        cached_need = 0;
        part_read_start_us = 0;
        continue;
      }
    }

    if (cached_need > 0 && fill >= cached_need) {
      if (part_read_start_us > 0) {
        const long read_ms = static_cast<long>((esp_timer_get_time() - part_read_start_us) / 1000);
        if (read_ms > 500) {
          ESP_LOGW(TAG, "stream: slow frame read (%ld ms, %u B, eagain=%lu)", read_ms,
                   static_cast<unsigned>(cached_jpg_len), static_cast<unsigned long>(eagain_streak));
        }
        part_read_start_us = 0;
        eagain_streak = 0;
      }
      // If newer complete frames are already buffered behind this one, skip straight to the latest.
      size_t best_off = cached_jpg_off;
      size_t best_len = cached_jpg_len;
      size_t consumed = cached_need;
      while (consumed < fill) {
        size_t next_off = 0, next_len = 0, next_end = 0;
        if (parse_part(ss.buf, fill, consumed, next_off, next_len, next_end) == 1) {
          best_off = next_off;
          best_len = next_len;
          consumed = next_end;
        } else {
          break;
        }
      }

      uint8_t *jpeg = ss.buf + best_off;
      uint16_t w = 0, h = 0;
      if (slot_ready_for_decode(sl)) {
        // Companion already deduplicates MJPEG frames: skip per-frame PSRAM fnv1a_64 hashing here.
        const uint64_t seq_tag = stream_seq++;
        bool unchanged = false;
        const uint8_t idx = claim_back_buffer(sl, best_len, seq_tag, unchanged, true);
        bool used_hw = false;
        const int64_t t0 = esp_timer_get_time();
        const bool ok = decode_into(ss.decoder, jpeg, static_cast<int>(best_len), sl, idx, w, h, &used_hw);
        const uint32_t dec_us = static_cast<uint32_t>(esp_timer_get_time() - t0);
        const bool current = publish_stream(sl, generation, ok, idx, w, h, best_len, seq_tag);
        if (ok && current) {
          ss.last_dec_us.store(dec_us, std::memory_order_relaxed);
          ss.hw_decode.store(used_hw, std::memory_order_relaxed);
          ss.frames.fetch_add(1, std::memory_order_relaxed);
          ss.last_frame_ms.store(esphome::millis(), std::memory_order_relaxed);
        }
      }
      if (fill > consumed) {
        std::memmove(ss.buf, ss.buf + consumed, fill - consumed);
      }
      fill -= consumed;
      cached_need = 0;
      idle_since = esphome::millis();
      continue;
    }

    // Read only what is needed for the current part: esp_http_client_read() loops on chunked streams until
    // the requested byte count arrives or timeout_ms expires, so passing the full buffer size stalls for
    // multiple frames (500+ ms). Requesting 256 B for the header and the exact remaining Content-Length
    // bytes for the body returns the instant each JPEG completes.
    const size_t avail = STREAM_BUF_BYTES - fill;
    const size_t to_read = (cached_need > fill) ? std::min(cached_need - fill, avail)
                                                : std::min<size_t>(256, avail);
    const int64_t r0 = esp_timer_get_time();
    if (part_read_start_us == 0 && cached_need > 0) {
      part_read_start_us = r0;
    }
    const int n = esp_http_client_read(client, reinterpret_cast<char *>(ss.buf) + fill, static_cast<int>(to_read));
    if (n > 0) {
      if (part_read_start_us == 0) {
        part_read_start_us = r0;
      }
      fill += static_cast<size_t>(n);
      idle_since = esphome::millis();
    } else if (n == 0) {
      // A clean peer close returns 0 immediately (instead of blocking for STREAM_READ_TIMEOUT_MS).
      // Break right away so Core 0 never busy-spins waiting for STREAM_IDLE_RECONNECT_MS.
      if (esp_http_client_is_complete_data_received(client) || (esp_timer_get_time() - r0) < 50000) {
        ESP_LOGW(TAG, "stream: EOF, reconnecting");
        break;
      }
      if (esphome::millis() - idle_since > STREAM_IDLE_RECONNECT_MS) {
        ESP_LOGW(TAG, "stream: no data, reconnecting");
        break;
      }
      vTaskDelay(pdMS_TO_TICKS(10));
    } else if (n != -ESP_ERR_HTTP_EAGAIN) {
      ESP_LOGW(TAG, "stream: read error %d, reconnecting", n);
      break;
    } else {
      eagain_streak++;
      if (eagain_streak == 1 || (eagain_streak % 4) == 0) {
        ESP_LOGW(TAG, "stream: read timeout (EAGAIN #%lu, fill=%u/%u B, idle=%lu ms)",
                 static_cast<unsigned long>(eagain_streak), static_cast<unsigned>(fill),
                 static_cast<unsigned>(cached_need), static_cast<unsigned long>(esphome::millis() - idle_since));
      }
      if (esphome::millis() - idle_since > STREAM_IDLE_RECONNECT_MS) {
        ESP_LOGW(TAG, "stream: no data, reconnecting");
        break;
      }
    }
  }
  ss.connected.store(false, std::memory_order_relaxed);
  esp_http_client_close(client);
  esp_http_client_cleanup(client);
}

inline void stream_task(void * /*arg*/) {
  auto &st = state();
  auto &ss = stream_state();
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    for (;;) {
      xSemaphoreTake(st.lock, portMAX_DELAY);
      const bool want = ss.want;
      const uint32_t generation = ss.generation;
      const std::string url = ss.url;
      SlotState &sl = st.slots[static_cast<size_t>(ss.slot)];
      xSemaphoreGive(st.lock);
      if (!want) {
        break;
      }
      run_stream(url, generation, sl);
      if (stream_current(generation)) {
        vTaskDelay(pdMS_TO_TICKS(1000));  // dropped or failed: retry while still wanted
      }
    }
  }
}

}  // namespace detail

// Call once at boot (on_boot, priority -100). Allocates PSRAM workspaces, starts HW JPEG decoder and Core 0 workers.
inline void init() {
  auto &st = detail::state();
  if (st.initialized) {
    return;
  }
  st.lock = xSemaphoreCreateMutex();
  st.hw_lock = xSemaphoreCreateMutex();
  st.http_buf = static_cast<uint8_t *>(heap_caps_malloc(detail::MAX_HTTP_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  void *dec_mem = heap_caps_malloc(sizeof(JPEGDEC), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (st.lock == nullptr || st.hw_lock == nullptr || st.http_buf == nullptr || dec_mem == nullptr) {
    ESP_LOGE(detail::TAG, "Failed to allocate Core 0 image worker resources");
    if (st.lock != nullptr) { vSemaphoreDelete(st.lock); st.lock = nullptr; }
    if (st.hw_lock != nullptr) { vSemaphoreDelete(st.hw_lock); st.hw_lock = nullptr; }
    if (st.http_buf != nullptr) { heap_caps_free(st.http_buf); st.http_buf = nullptr; }
    if (dec_mem != nullptr) heap_caps_free(dec_mem);
    return;
  }
  st.decoder = new (dec_mem) JPEGDEC();

  // Initialize ESP32-P4 hardware JPEG decoder (optional: software JPEGDEC remains fallback).
  jpeg_decode_engine_cfg_t eng_cfg{};
  eng_cfg.intr_priority = 0;
  eng_cfg.timeout_ms = detail::HW_JPEG_TIMEOUT_MS;
  jpeg_decode_memory_alloc_cfg_t in_cfg{};
  in_cfg.buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER;
  if (jpeg_new_decoder_engine(&eng_cfg, &st.hw_dec) == ESP_OK) {
    st.hw_in_buf =
        static_cast<uint8_t *>(jpeg_alloc_decoder_mem(detail::MAX_HTTP_BYTES, &in_cfg, &st.hw_in_cap));
    if (st.hw_in_buf == nullptr) {
      jpeg_del_decoder_engine(st.hw_dec);
      st.hw_dec = nullptr;
    }
  } else {
    st.hw_dec = nullptr;
  }

  st.slots[static_cast<size_t>(Slot::RADAR)].name = "radar";
  st.slots[static_cast<size_t>(Slot::RADAR)].max_w = 544;
  st.slots[static_cast<size_t>(Slot::RADAR)].max_h = 460;

  st.slots[static_cast<size_t>(Slot::CAMERA)].name = "camera";
  st.slots[static_cast<size_t>(Slot::CAMERA)].max_w = 480;
  st.slots[static_cast<size_t>(Slot::CAMERA)].max_h = 640;

  st.slots[static_cast<size_t>(Slot::ART)].name = "art";
  st.slots[static_cast<size_t>(Slot::ART)].max_w = 288;
  st.slots[static_cast<size_t>(Slot::ART)].max_h = 288;

  // Pre-allocate all six PSRAM double buffers up front (~2.6 MB of 32 MB) before starting either Core 0 task,
  // avoiding any worker/stream allocation race or runtime fragmentation.
  for (size_t i = 0; i < static_cast<size_t>(Slot::COUNT); i++) {
    detail::allocate_slot_buffers(st.slots[i]);
  }

  // Pin to Core 0 (LVGL & ESPHome loopTask run on Core 1), stack in PSRAM to preserve internal SRAM.
  if (!panel_task::start(detail::worker_task, "async_img", detail::WORKER_STACK_BYTES, 2, &st.worker)) {
    ESP_LOGE(detail::TAG, "Failed to start async_img task on Core 0");
    st.worker = nullptr;
    for (auto &slot : st.slots) {
      for (int i = 0; i < 2; i++) {
        if (slot.buf[i] != nullptr) { heap_caps_free(slot.buf[i]); slot.buf[i] = nullptr; }
      }
    }
    if (st.hw_dec != nullptr) { jpeg_del_decoder_engine(st.hw_dec); st.hw_dec = nullptr; }
    if (st.hw_in_buf != nullptr) { heap_caps_free(st.hw_in_buf); st.hw_in_buf = nullptr; }
    st.decoder->~JPEGDEC();
    heap_caps_free(st.decoder);
    st.decoder = nullptr;
    heap_caps_free(st.http_buf);
    st.http_buf = nullptr;
    vSemaphoreDelete(st.hw_lock);
    st.hw_lock = nullptr;
    vSemaphoreDelete(st.lock);
    st.lock = nullptr;
    return;
  }
  auto &ss = detail::stream_state();
  ss.buf = static_cast<uint8_t *>(heap_caps_malloc(detail::STREAM_BUF_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  void *sdec = heap_caps_malloc(sizeof(JPEGDEC), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (ss.buf != nullptr && sdec != nullptr) {
    ss.decoder = new (sdec) JPEGDEC();
    if (!panel_task::start(detail::stream_task, "async_stream", detail::WORKER_STACK_BYTES, 2, &ss.task)) {
      ss.decoder->~JPEGDEC();
      ss.decoder = nullptr;
    }
  }
  if (ss.task == nullptr) {
    heap_caps_free(ss.buf);
    heap_caps_free(sdec);
    ss.buf = nullptr;
    ESP_LOGE(detail::TAG, "Failed to start the live stream task");
  }
  st.initialized = true;
  ESP_LOGI(detail::TAG, "Core 0 async JPEG worker ready (%s)",
           st.hw_dec != nullptr ? "ESP32-P4 HW decoder + SW fallback" : "SW decoder");
}

// Fast lock-free check for Core 1's 16 ms poll.
inline bool has_ready() { return detail::state().ready_mask.load(std::memory_order_acquire) != 0; }

// Non-blocking enqueue from Core 1 (<10 us). Rapid calls coalesce to the latest URL.
// Returns the request's sequence number (never 0; 0 if nothing was queued): take_ready() reports the sequence
// that produced each result, so the caller can drop a late answer to a request it has since replaced.
inline uint32_t fetch(Slot slot, const std::string &url) {
  auto &st = detail::state();
  if (!st.initialized || slot >= Slot::COUNT || url.empty()) {
    return 0;
  }
  auto &sl = st.slots[static_cast<size_t>(slot)];
  xSemaphoreTake(st.lock, portMAX_DELAY);
  if (++sl.next_seq == 0) sl.next_seq = 1;
  const uint32_t seq = sl.next_seq;
  sl.pending_url = url;
  sl.pending_seq = seq;
  sl.pending = true;
  sl.failed = false;
  xSemaphoreGive(st.lock);
  xTaskNotifyGive(st.worker);
  return seq;
}

// Returns a pointer to the updated lv_image_dsc_t when a decoded frame is ready for `slot` (Core 1 only).
// Sets `out_failed = true` if the last fetch failed; `out_changed = true` only when the JPEG bytes changed.
// With `only_seq`, a result that does not answer fetch() request *only_seq is consumed and dropped without
// touching the slot's descriptor (which a widget may still be showing); pass 0 there to drop everything.
inline const lv_image_dsc_t *take_ready(Slot slot, bool *out_failed = nullptr, bool *out_changed = nullptr,
                                        const uint32_t *only_seq = nullptr) {
  auto &st = detail::state();
  if (out_failed != nullptr) {
    *out_failed = false;
  }
  if (out_changed != nullptr) {
    *out_changed = false;
  }
  if (!st.initialized || slot >= Slot::COUNT) {
    return nullptr;
  }
  const uint8_t bit = static_cast<uint8_t>(1U << static_cast<size_t>(slot));
  if ((st.ready_mask.load(std::memory_order_acquire) & bit) == 0) {
    return nullptr;
  }
  auto &sl = st.slots[static_cast<size_t>(slot)];
  bool ready = false;
  bool changed = false;
  bool failed = false;
  uint8_t idx = 0;
  uint16_t w = 0;
  uint16_t h = 0;

  xSemaphoreTake(st.lock, portMAX_DELAY);
  if (only_seq != nullptr && (*only_seq == 0 || sl.result_seq != *only_seq)) {
    // Stale: the ready frame stays in the back buffer and is overwritten by the next download.
    sl.ready = false;
    sl.ready_changed = false;
    sl.failed = false;
    st.ready_mask.fetch_and(static_cast<uint8_t>(~bit), std::memory_order_release);
    xSemaphoreGive(st.lock);
    return nullptr;
  }
  if (sl.ready) {
    ready = true;
    changed = sl.ready_changed;
    idx = sl.ready_idx;
    w = sl.ready_w;
    h = sl.ready_h;
    if (changed) {
      sl.active_idx = idx;
      sl.active_w = w;
      sl.active_h = h;
      sl.active_jpg_len = sl.ready_jpg_len;
      sl.active_jpg_hash = sl.ready_jpg_hash;
    }
    sl.ready = false;
    sl.ready_changed = false;
  } else if (sl.failed) {
    failed = true;
    sl.failed = false;
  }
  if (!sl.ready && !sl.failed) {
    st.ready_mask.fetch_and(static_cast<uint8_t>(~bit), std::memory_order_release);
  }
  xSemaphoreGive(st.lock);

  if (out_failed != nullptr) {
    *out_failed = failed;
  }
  if (out_changed != nullptr) {
    *out_changed = changed;
  }
  if (!ready) {
    return nullptr;
  }

  sl.dsc = {};
  sl.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
  sl.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
  sl.dsc.header.w = w;
  sl.dsc.header.h = h;
  sl.dsc.header.stride = static_cast<uint32_t>(w) * sizeof(uint16_t);
  sl.dsc.data_size = static_cast<uint32_t>(w) * h * sizeof(uint16_t);
  sl.dsc.data = reinterpret_cast<const uint8_t *>(sl.buf[idx]);
  return &sl.dsc;
}

// take_ready() for a one-shot slot whose caller tracks its latest fetch(): returns the image only if it
// answers request `seq`; an answer to an older request is discarded (0 = nothing wanted, discard all).
inline const lv_image_dsc_t *take_ready_for(Slot slot, uint32_t seq, bool *out_failed = nullptr) {
  return take_ready(slot, out_failed, nullptr, &seq);
}

// Start (or switch) a live MJPEG stream into `slot`. Frames arrive through take_ready() like any other image.
inline void start_stream(Slot slot, const std::string &url) {
  auto &st = detail::state();
  auto &ss = detail::stream_state();
  if (!st.initialized || ss.task == nullptr || slot >= Slot::COUNT || url.empty()) {
    return;
  }
  xSemaphoreTake(st.lock, portMAX_DELAY);
  const bool same = ss.want && ss.url == url && ss.slot == slot;
  if (!same) {
    ss.want = true;
    ss.url = url;
    ss.slot = slot;
    ss.generation++;
  }
  xSemaphoreGive(st.lock);
  if (!same) {
    ss.frames.store(0, std::memory_order_relaxed);
    ss.last_dec_us.store(0, std::memory_order_relaxed);
    xTaskNotifyGive(ss.task);
  }
}

// Stop the live stream (the connection closes within ~0.5 s; the last frame stays on screen).
inline void stop_stream() {
  auto &st = detail::state();
  auto &ss = detail::stream_state();
  if (!st.initialized) {
    return;
  }
  xSemaphoreTake(st.lock, portMAX_DELAY);
  ss.want = false;
  ss.generation++;
  xSemaphoreGive(st.lock);
}

struct StreamStats {
  bool active;           // a stream is wanted
  bool connected;        // HTTP stream open
  uint32_t frames;       // frames decoded since start_stream()
  uint32_t last_frame_ms;
  uint32_t last_dec_us;  // decode time of last frame in microseconds
  bool hw_decode;        // true when ESP32-P4 HW JPEG decoder decoded the last frame
};

inline StreamStats stream_stats() {
  auto &st = detail::state();
  auto &ss = detail::stream_state();
  StreamStats out{false, false, 0, 0, 0, false};
  if (!st.initialized) {
    return out;
  }
  xSemaphoreTake(st.lock, portMAX_DELAY);
  out.active = ss.want;
  xSemaphoreGive(st.lock);
  out.connected = ss.connected.load(std::memory_order_relaxed);
  out.frames = ss.frames.load(std::memory_order_relaxed);
  out.last_frame_ms = ss.last_frame_ms.load(std::memory_order_relaxed);
  out.last_dec_us = ss.last_dec_us.load(std::memory_order_relaxed);
  out.hw_decode = ss.hw_decode.load(std::memory_order_relaxed);
  return out;
}

}  // namespace async_image

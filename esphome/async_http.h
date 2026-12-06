// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Off-loop HTTP JSON fetcher pinned to Core 0 (ESP32-P4).
//
// Moves all companion JSON GET requests (/api/proxmox, /api/rail/board, /api/stations,
// /api/rail/train, /api/music/browse, /api/cameras) off loopTask (Core 1) so network
// latency (e.g. ~370 ms cold Transit fetches or companion timeouts) never stalls LVGL
// rendering, 60 fps page slides, or touch input.
//
// Usage:
//   - Core 1 calls async_http::fetch(Slot::..., url, max_bytes) -> <5 us, coalesces rapid
//     requests per slot and discards stale in-flight responses via a per-slot sequence number.
//   - Core 0 downloads the response body via esp_http_client into a PSRAM buffer.
//   - Core 1 polls async_http::has_ready() (single atomic load) and calls take_ready() to
//     parse JSON and update LVGL widgets safely on the UI thread.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "esphome/core/log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "panel_task.h"

namespace async_http {

enum class Slot : uint8_t {
  CAM_LIST = 0,
  PROXMOX = 1,
  RAIL_BOARD = 2,
  RAIL_SEARCH = 3,
  RAIL_TRAIN = 4,
  MUSIC_BROWSE = 5,
  HEALTH = 6,
  TODAY = 7,
  COUNT = 8,
};

namespace detail {

static const char *const TAG = "async_http";
constexpr size_t MAX_HTTP_BYTES = 16 * 1024;
constexpr int HTTP_TIMEOUT_MS = 4000;
constexpr uint32_t WORKER_STACK_BYTES = 6144;

struct SlotState {
  const char *name{""};
  uint32_t req_seq{0};
  bool pending{false};
  std::string pending_url;
  size_t pending_max_bytes{MAX_HTTP_BYTES};

  bool ready{false};
  int ready_status{0};  // HTTP status (>0) or <=0 on transport/network error
  char *ready_buf{nullptr};
  size_t ready_len{0};
};

struct RuntimeState {
  SemaphoreHandle_t lock{nullptr};
  TaskHandle_t worker{nullptr};
  uint8_t *rx_buf{nullptr};
  std::atomic<uint8_t> ready_mask{0};
  std::atomic<int8_t> companion_ok{-1};     // -1 = unknown, 0 = unreachable, 1 = reachable
  std::atomic<uint32_t> last_ok_ms{0};
  std::atomic<int32_t> last_ms{-1};
  char companion_version[24]{};  // from /healthz {"version": "..."}; guarded by lock
  SlotState slots[static_cast<size_t>(Slot::COUNT)]{};
  bool initialized{false};
};

inline RuntimeState &state() {
  static RuntimeState s{};
  return s;
}

inline int http_get_body(const std::string &url, uint8_t *rx_buf, size_t max_bytes, size_t &out_len,
                         bool &out_reached) {
  out_len = 0;
  out_reached = false;
  esp_http_client_config_t cfg{};
  cfg.url = url.c_str();
  cfg.method = HTTP_METHOD_GET;
  cfg.timeout_ms = HTTP_TIMEOUT_MS;
  cfg.buffer_size = 1024;
  cfg.buffer_size_tx = 512;
  cfg.disable_auto_redirect = false;
  cfg.max_redirection_count = 3;

  esp_http_client_handle_t client = esp_http_client_init(&cfg);
  if (client == nullptr) {
    return -1;
  }

  int status = -1;
  esp_err_t err = esp_http_client_open(client, 0);
  if (err == ESP_OK) {
    int64_t content_len = esp_http_client_fetch_headers(client);
    status = esp_http_client_get_status_code(client);
    if (status > 0) {
      out_reached = true;
    }
    if (content_len > static_cast<int64_t>(max_bytes)) {
      ESP_LOGW(TAG, "Response too large (%lld > %u B): %s", static_cast<long long>(content_len),
               static_cast<unsigned>(max_bytes), url.c_str());
      status = -2;
    } else if (status > 0) {
      size_t total = 0;
      for (;;) {
        const size_t space = max_bytes - total;
        if (space == 0) {
          // Drain/check if more bytes remain (truncate guard).
          uint8_t probe = 0;
          int extra = esp_http_client_read(client, reinterpret_cast<char *>(&probe), 1);
          if (extra > 0) {
            ESP_LOGW(TAG, "Response exceeded %u B cap: %s", static_cast<unsigned>(max_bytes), url.c_str());
            status = -2;
            total = 0;
          } else if (extra < 0) {
            status = -3;
            total = 0;
          }
          break;
        }
        const int r = esp_http_client_read(client, reinterpret_cast<char *>(rx_buf + total), static_cast<int>(space));
        if (r < 0) {
          status = -3;
          total = 0;
          break;
        }
        if (r == 0) {
          break;
        }
        total += static_cast<size_t>(r);
      }
      if (status > 0 && (content_len > 0 || esp_http_client_is_chunked_response(client)) &&
          !esp_http_client_is_complete_data_received(client)) {
        status = -3;
        total = 0;
      }
      out_len = total;
    }
    esp_http_client_close(client);
  }
  esp_http_client_cleanup(client);
  return status;
}

inline void worker_task(void * /*arg*/) {
  auto &st = state();
  for (;;) {
    int picked = -1;
    std::string url;
    size_t max_bytes = MAX_HTTP_BYTES;
    uint32_t seq = 0;
    const char *name = "";

    xSemaphoreTake(st.lock, portMAX_DELAY);
    for (size_t i = 0; i < static_cast<size_t>(Slot::COUNT); i++) {
      if (st.slots[i].pending) {
        picked = static_cast<int>(i);
        url = st.slots[i].pending_url;
        max_bytes = st.slots[i].pending_max_bytes;
        seq = st.slots[i].req_seq;
        name = st.slots[i].name;
        st.slots[i].pending = false;
        break;
      }
    }
    xSemaphoreGive(st.lock);

    if (picked < 0) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
      continue;
    }

    const int64_t t0 = esp_timer_get_time();
    size_t body_len = 0;
    bool reached = false;
    const int status = http_get_body(url, st.rx_buf, std::min(max_bytes, MAX_HTTP_BYTES), body_len, reached);
    const long ms = static_cast<long>((esp_timer_get_time() - t0) / 1000);

    // Every companion call updates live reachability (an oversized HTTP response still reached the server).
    if (reached) {
      st.companion_ok.store(1, std::memory_order_release);
      st.last_ok_ms.store(static_cast<uint32_t>(esp_timer_get_time() / 1000ULL), std::memory_order_release);
      st.last_ms.store(static_cast<int32_t>(ms), std::memory_order_release);
    } else {
      st.companion_ok.store(0, std::memory_order_release);
    }

    if (status <= 0 || status >= 400) {
      ESP_LOGW(TAG, "%s failed (status %d) in %ld ms on Core 0", name, status, ms);
    } else if (ms >= 50) {
      ESP_LOGI(TAG, "%s HTTP %d (%u B) in %ld ms on Core 0", name, status, static_cast<unsigned>(body_len), ms);
    } else {
      ESP_LOGD(TAG, "%s HTTP %d (%u B) in %ld ms on Core 0", name, status, static_cast<unsigned>(body_len), ms);
    }

    if (picked == static_cast<int>(Slot::HEALTH)) {
      // The companion puts "version" first in /healthz; keep it for the Settings version line.
      if (status == 200) {
        static const char KEY[] = "\"version\":";
        const char *b = reinterpret_cast<const char *>(st.rx_buf);
        const char *end = b + body_len;
        const char *k = std::search(b, end, KEY, KEY + sizeof(KEY) - 1);
        if (k != end) {
          const char *q1 = std::find(k + sizeof(KEY) - 1, end, '"');
          const char *q2 = q1 == end ? end : std::find(q1 + 1, end, '"');
          if (q2 != end) {
            const size_t n = std::min(static_cast<size_t>(q2 - q1 - 1), sizeof(st.companion_version) - 1);
            xSemaphoreTake(st.lock, portMAX_DELAY);
            memcpy(st.companion_version, q1 + 1, n);
            st.companion_version[n] = '\0';
            xSemaphoreGive(st.lock);
          }
        }
      }
      continue;
    }

    char *psram_buf = nullptr;
    int final_status = status;
    size_t final_len = 0;
    if (body_len > 0) {
      psram_buf = static_cast<char *>(heap_caps_malloc(body_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      if (psram_buf != nullptr) {
        std::memcpy(psram_buf, st.rx_buf, body_len);
        final_len = body_len;
      } else {
        ESP_LOGW(TAG, "%s: PSRAM alloc failed (%u B)", name, static_cast<unsigned>(body_len));
        final_status = -4;
      }
    }

    char *old_buf = nullptr;
    xSemaphoreTake(st.lock, portMAX_DELAY);
    auto &slot = st.slots[picked];
    // Drop stale response if Core 1 already queued a newer request for this slot.
    if (slot.req_seq == seq) {
      slot.ready_status = final_status;
      old_buf = slot.ready_buf;
      slot.ready_buf = psram_buf;
      slot.ready_len = final_len;
      slot.ready = true;
      st.ready_mask.fetch_or(static_cast<uint8_t>(1U << picked), std::memory_order_release);
    } else {
      old_buf = psram_buf;
    }
    xSemaphoreGive(st.lock);
    if (old_buf != nullptr) {
      heap_caps_free(old_buf);
    }
  }
}

}  // namespace detail

inline void init() {
  auto &st = detail::state();
  if (st.initialized) {
    return;
  }
  static const char *const NAMES[static_cast<size_t>(Slot::COUNT)] = {
      "cam_list", "proxmox", "rail_board", "rail_search", "rail_train", "music_browse", "health", "today",
  };
  for (size_t i = 0; i < static_cast<size_t>(Slot::COUNT); i++) {
    st.slots[i].name = NAMES[i];
  }

  st.lock = xSemaphoreCreateMutex();
  st.rx_buf = static_cast<uint8_t *>(heap_caps_malloc(detail::MAX_HTTP_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (st.lock == nullptr || st.rx_buf == nullptr) {
    ESP_LOGE(detail::TAG, "Failed to allocate async_http resources");
    if (st.lock != nullptr) { vSemaphoreDelete(st.lock); st.lock = nullptr; }
    if (st.rx_buf != nullptr) { heap_caps_free(st.rx_buf); st.rx_buf = nullptr; }
    return;
  }

  if (!panel_task::start(detail::worker_task, "async_http", detail::WORKER_STACK_BYTES, 2, &st.worker)) {
    ESP_LOGE(detail::TAG, "Failed to start Core 0 async_http task");
    st.worker = nullptr;
    heap_caps_free(st.rx_buf);
    st.rx_buf = nullptr;
    vSemaphoreDelete(st.lock);
    st.lock = nullptr;
    return;
  }
  st.initialized = true;
  ESP_LOGI(detail::TAG, "Core 0 async JSON worker ready (%u slots, %u KB PSRAM buf)",
           static_cast<unsigned>(Slot::COUNT), static_cast<unsigned>(detail::MAX_HTTP_BYTES / 1024));
}

inline void fetch(Slot slot_id, const std::string &url, size_t max_bytes = detail::MAX_HTTP_BYTES) {
  auto &st = detail::state();
  const size_t idx = static_cast<size_t>(slot_id);
  if (!st.initialized || idx >= static_cast<size_t>(Slot::COUNT) || url.empty()) {
    return;
  }
  xSemaphoreTake(st.lock, portMAX_DELAY);
  auto &slot = st.slots[idx];
  slot.req_seq++;
  slot.pending_url = url;
  slot.pending_max_bytes = std::min(max_bytes, detail::MAX_HTTP_BYTES);
  slot.pending = true;
  slot.ready = false;
  char *old_buf = slot.ready_buf;
  slot.ready_buf = nullptr;
  slot.ready_len = 0;
  st.ready_mask.fetch_and(static_cast<uint8_t>(~(1U << idx)), std::memory_order_acq_rel);
  xSemaphoreGive(st.lock);
  if (old_buf != nullptr) {
    heap_caps_free(old_buf);
  }
  xTaskNotifyGive(st.worker);
}

inline bool has_ready() { return detail::state().ready_mask.load(std::memory_order_acquire) != 0; }

// -1 = unchecked, 0 = unreachable, 1 = reachable.
inline int8_t companion_state() { return detail::state().companion_ok.load(std::memory_order_acquire); }

inline uint32_t last_ok_age_ms() {
  const uint32_t last = detail::state().last_ok_ms.load(std::memory_order_acquire);
  if (last == 0) {
    return UINT32_MAX;
  }
  const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
  return now - last;
}

// Companion add-on version from the last successful /healthz ("" until the first one).
inline std::string companion_version() {
  auto &st = detail::state();
  if (st.lock == nullptr) return {};
  xSemaphoreTake(st.lock, portMAX_DELAY);
  std::string v(st.companion_version);
  xSemaphoreGive(st.lock);
  return v;
}

inline int32_t last_latency_ms() { return detail::state().last_ms.load(std::memory_order_acquire); }

inline bool take_ready(Slot slot_id, int &out_status, std::string &out_body) {
  auto &st = detail::state();
  const size_t idx = static_cast<size_t>(slot_id);
  if (!st.initialized || idx >= static_cast<size_t>(Slot::COUNT)) {
    return false;
  }
  const uint8_t bit = static_cast<uint8_t>(1U << idx);
  if ((st.ready_mask.load(std::memory_order_acquire) & bit) == 0) {
    return false;
  }
  xSemaphoreTake(st.lock, portMAX_DELAY);
  auto &slot = st.slots[idx];
  bool ok = false;
  char *buf = nullptr;
  size_t len = 0;
  if (slot.ready) {
    out_status = slot.ready_status;
    buf = slot.ready_buf;
    len = slot.ready_len;
    slot.ready_buf = nullptr;
    slot.ready_len = 0;
    slot.ready = false;
    ok = true;
  }
  st.ready_mask.fetch_and(static_cast<uint8_t>(~bit), std::memory_order_release);
  xSemaphoreGive(st.lock);
  if (ok) {
    if (buf != nullptr && len > 0) {
      out_body.assign(buf, len);
    } else {
      out_body.clear();
    }
  }
  if (buf != nullptr) {
    heap_caps_free(buf);
  }
  return ok;
}

}  // namespace async_http

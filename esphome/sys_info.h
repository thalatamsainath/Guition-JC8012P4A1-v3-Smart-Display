// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Settings > Advanced: storage and memory figures (firmware slot, NVS, flash size, heap low-water marks).
// The firmware size is read once from the running image's header (cheap, no hashing) and cached.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

#ifdef USE_ESP32
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "nvs.h"
#endif

namespace sys_info {

struct Storage {
  uint32_t app_used{0};    // bytes of the running firmware image
  uint32_t app_slot{0};    // size of the partition it runs from
  char app_label[17]{};    // e.g. "ota_0"
  uint32_t flash_size{0};  // whole flash chip
  size_t nvs_used{0};      // NVS entries in use / total (default "nvs" partition)
  size_t nvs_total{0};
};

struct Heap {
  size_t free{0};
  size_t total{0};
  size_t largest{0};   // only filled for internal RAM (see heap())
  size_t min_free{0};  // lowest free since boot
};

#ifdef USE_ESP32

inline Storage storage() {
  static Storage cached{};
  static bool have_static = false;
  Storage s = cached;
  if (!have_static) {
    have_static = true;
    if (const esp_partition_t *run = esp_ota_get_running_partition()) {
      s.app_slot = run->size;
      snprintf(s.app_label, sizeof(s.app_label), "%s", run->label);
      const esp_partition_pos_t pos{run->address, run->size};
      esp_image_metadata_t meta{};
      if (esp_image_get_metadata(&pos, &meta) == ESP_OK) s.app_used = meta.image_len;
    }
    uint32_t fs = 0;
    if (esp_flash_get_size(nullptr, &fs) == ESP_OK) s.flash_size = fs;
    cached = s;
  }
  nvs_stats_t st{};
  if (nvs_get_stats(nullptr, &st) == ESP_OK) {
    s.nvs_used = st.used_entries;
    s.nvs_total = st.total_entries;
  }
  return s;
}

namespace detail {

// The largest free block needs a walk over every heap block with the heap lock held (interrupts off). That is
// ~0.09 ms for internal RAM but ~3 ms for the 32 MB PSRAM heap, long enough to make the display skip a refresh
// (visible flashing), so PSRAM only reports the O(1) figures.
inline Heap heap(uint32_t caps, bool walk) {
  Heap h;
  h.free = heap_caps_get_free_size(caps);
  h.total = heap_caps_get_total_size(caps);
  if (walk) h.largest = heap_caps_get_largest_free_block(caps);
  h.min_free = heap_caps_get_minimum_free_size(caps);
  return h;
}

}  // namespace detail

inline Heap internal() { return detail::heap(MALLOC_CAP_INTERNAL, true); }
inline Heap psram() { return detail::heap(MALLOC_CAP_SPIRAM, false); }

#else  // Host preview: representative figures

inline Storage storage() {
  Storage s;
  s.app_used = 5431456;
  s.app_slot = 7 * 1024 * 1024;
  snprintf(s.app_label, sizeof(s.app_label), "%s", "ota_0");
  s.flash_size = 16 * 1024 * 1024;
  s.nvs_used = 214;
  s.nvs_total = 756;
  return s;
}
inline Heap internal() { return {185 * 1024, 500 * 1024, 144 * 1024, 98 * 1024}; }
inline Heap psram() { return {19 * 1024 * 1024, 32 * 1024 * 1024, 0, 17 * 1024 * 1024}; }

#endif

inline std::string mb(uint32_t bytes) {
  char b[16];
  snprintf(b, sizeof(b), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  return b;
}

}  // namespace sys_info

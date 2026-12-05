// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

namespace panel_task {

inline bool start(TaskFunction_t function, const char *name, uint32_t stack_bytes, UBaseType_t priority,
                  TaskHandle_t *task) {
  return xTaskCreatePinnedToCoreWithCaps(function, name, stack_bytes, nullptr, priority, task, 0,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS ||
         xTaskCreatePinnedToCore(function, name, stack_bytes, nullptr, priority, task, 0) == pdPASS;
}

}  // namespace panel_task

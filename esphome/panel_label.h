// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <string>

#include "lvgl.h"

namespace panel_label {

inline void set_text(lv_obj_t *label, const std::string &text) {
  if (label == nullptr) return;
  const char *current = lv_label_get_text(label);
  if (current == nullptr || text != current) lv_label_set_text(label, text.c_str());
}

}  // namespace panel_label

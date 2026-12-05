// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace home_light {

inline float attribute_number(const std::string &attribute) {
  const char *start = attribute.c_str();
  char *end = nullptr;
  const float value = std::strtof(start, &end);
  return end != start && std::isfinite(value) ? value : NAN;
}

inline int brightness_percent(float brightness) {
  if (!std::isfinite(brightness)) return 1;
  const auto bounded = std::clamp(brightness, 0.0f, 255.0f);
  return std::max(1, static_cast<int>(bounded * 100.0f / 255.0f + 0.5f));
}

}  // namespace home_light

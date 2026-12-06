// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

#pragma once
// Material Symbols Outlined glyphs shared by Today, Home and Nightstand.
// Keep the font_wx glyph list in ui_theme_shell.yaml in sync with this table.

#include <string_view>

namespace weather_icons {

enum class Tone { NEUTRAL, SUNNY, WET };

struct Condition {
  std::string_view key;
  const char *glyph;
  const char *name;
  Tone tone{Tone::NEUTRAL};
};

namespace detail {

constexpr Condition CONDITIONS[] = {
    {"sunny", "\uE81A", "Sunny", Tone::SUNNY},
    {"clear-night", "\uF159", "Clear"},
    {"partlycloudy", "\uF172", "Partly cloudy"},
    {"partlycloudy-night", "\uF174", "Partly cloudy"},
    {"cloudy", "\uF15C", "Cloudy"},
    {"rainy-light", "\uF61E", "Light rain", Tone::WET},
    {"rainy", "\uF176", "Rain", Tone::WET},
    {"pouring", "\uF61F", "Heavy rain", Tone::WET},
    {"lightning", "\uEBDB", "Storms", Tone::WET},
    {"lightning-rainy", "\uEBDB", "Storms", Tone::WET},
    {"snowy", "\uE2CD", "Snow"},
    {"snowy-rainy", "\uF61D", "Sleet", Tone::WET},
    {"hail", "\uF67F", "Hail", Tone::WET},
    {"fog", "\uE818", "Fog"},
    {"windy", "\uEFD8", "Windy"},
    {"windy-variant", "\uEFD8", "Windy"},
    {"exceptional", "\uF15C", "Warning"},
};
constexpr Condition FALLBACK{"", "\uF15C", "--"};

}  // namespace detail

inline const Condition &lookup(std::string_view key) {
  for (const auto &condition : detail::CONDITIONS) {
    if (condition.key == key) return condition;
  }
  return detail::FALLBACK;
}

inline const char *glyph(std::string_view key, bool night = false) {
  return lookup(night && key == "partlycloudy" ? "partlycloudy-night" : key).glyph;
}

inline const char *name(std::string_view key) { return lookup(key).name; }

}  // namespace weather_icons

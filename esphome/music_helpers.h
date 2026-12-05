// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Small helpers for the Music page: track progress and the library browser's URL building.
#pragma once

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <string>

namespace music_helpers {

// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm).
inline int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

// Parse Home Assistant's ISO 8601 timestamp ("2026-11-26T19:57:05.123456+00:00") to a UTC epoch.
// Returns 0 if it can't be parsed.
inline int64_t parse_iso_utc(const std::string &s) {
  int y, mo, d, h, mi, se;
  if (std::sscanf(s.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &se) != 6)
    return 0;
  int64_t t = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
  // Timezone offset after the seconds (and optional fraction): +HH:MM, -HH:MM or Z.
  size_t pos = s.find_first_of("+-Z", 19);
  if (pos != std::string::npos && s[pos] != 'Z') {
    int oh = 0, om = 0;
    if (std::sscanf(s.c_str() + pos + 1, "%2d:%2d", &oh, &om) >= 1) {
      int64_t off = oh * 3600 + om * 60;
      t += s[pos] == '+' ? -off : off;
    }
  }
  return t;
}

// 83 -> "1:23", 3725 -> "1:02:05"
inline std::string mmss(float seconds) {
  if (!(seconds >= 0))
    return "--:--";
  auto total = static_cast<unsigned>(seconds);
  char buf[16];
  if (total >= 3600)
    std::snprintf(buf, sizeof buf, "%u:%02u:%02u", total / 3600, (total / 60) % 60, total % 60);
  else
    std::snprintf(buf, sizeof buf, "%u:%02u", total / 60, total % 60);
  return buf;
}

// Percent-encode a query-string value.
inline std::string url_encode(const std::string &in) {
  static const char *hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : in) {
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

}  // namespace music_helpers

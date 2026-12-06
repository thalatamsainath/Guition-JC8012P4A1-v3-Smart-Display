// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Settings > Network: Wi-Fi scan list, Bluetooth LE device list and connection details.
//
// The static parts of the section (headers, buttons, switches, the password sheet) are YAML widgets in
// ui_theme_shell.yaml. This header owns the dynamic parts: it keeps the latest Wi-Fi scan and the BLE devices
// seen recently, and draws them into list containers as a pool of reusable rows (so a refresh never resets the
// scroll position). Everything runs on the loop task (Core 1), like the rest of the LVGL code.
//
// Wi-Fi scans: ESPHome only scans while it is connecting, so scan() starts one itself with esp_wifi_scan_start()
// while connected. ESPHome's own WIFI_EVENT_SCAN_DONE handler still collects the records; we read them through a
// WiFiScanResultsListener (enabled by the internal wifi_info scan_results sensor in panel_settings.yaml, which
// also makes ESPHome keep every network, not just the configured one).
//
// Colours use the shared light palette; the runtime theme recolours them at draw time.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <type_traits>
#include <vector>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "lvgl.h"
#include "theme_palette.h"
#include "panel_label.h"

#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#if defined(USE_WIFI) && defined(USE_ESP32)
#include "esp_netif.h"
#include "esp_wifi.h"
#endif

namespace net_panel {

using esphome::millis;
using esphome::str_sprintf;

// Material Icons code points (must be in font_material_icons' glyph list).
#define NET_ICON_WIFI_4 "\uE1D8"
#define NET_ICON_WIFI_3 "\uEBE1"
#define NET_ICON_WIFI_2 "\uEBD6"
#define NET_ICON_WIFI_1 "\uEBE4"
#define NET_ICON_LOCK "\uE897"
#define NET_ICON_SIG_3 "\uE202"
#define NET_ICON_SIG_2 "\uEBE3"
#define NET_ICON_SIG_1 "\uEBDF"
#define NET_ICON_DEVICE "\uE337"
#define NET_ICON_PHONE "\uE32C"
#define NET_ICON_WATCH "\uE334"
#define NET_ICON_SPEAKER "\uE32D"
#define NET_ICON_HEADPHONES "\uF01F"
#define NET_ICON_SENSOR "\uE51E"
#define NET_ICON_THERMO "\uF076"
#define NET_ICON_SEARCH "\uEB31"


struct Fonts {
  const lv_font_t *title, *sub, *icons;
};

struct Net {
  std::string ssid;
  int8_t rssi;
  uint8_t channel;
  bool secure;
};

struct Dev {
  uint64_t addr;
  std::string mac;
  std::string name;  // empty when the device never advertised one
  std::string vendor;
  const char *icon;
  int8_t rssi;
  bool random;
  uint32_t seen_ms;
};

enum class ScanState : uint8_t { IDLE, SCANNING, DONE, FAILED };
enum class ConnState : uint8_t { IDLE, CONNECTING, OK, FAILED };

namespace detail {

static const char *const TAG = "net_panel";
constexpr size_t MAX_NETS = 24;
constexpr size_t MAX_DEVS = 40;
constexpr uint32_t DEV_TTL_MS = 60000;  // drop devices not heard from for a minute
constexpr uint32_t SCAN_TIMEOUT_MS = 30000;  // a full 2.4 + 5 GHz sweep through the C6 can take 10+ s

struct Row {
  lv_obj_t *obj{nullptr};
  lv_obj_t *icon{nullptr};
  lv_obj_t *title{nullptr};
  lv_obj_t *sub{nullptr};
  lv_obj_t *right{nullptr};
  int network_index{-1};
};

struct State {
  Fonts fonts{};
  bool ui_ready{false};

  // Wi-Fi scan
  std::vector<Net> nets;
  ScanState scan{ScanState::IDLE};
  uint32_t scan_started_ms{0};
  uint32_t scan_done_ms{0};
  uint32_t driver_done_at_ms{0};
  bool nets_dirty{true};
  lv_obj_t *wifi_list{nullptr};
  std::vector<Row> wifi_rows;
  std::function<void(int)> on_pick;

  // Connect attempt
  ConnState conn{ConnState::IDLE};
  std::string conn_ssid;
  uint32_t conn_started_ms{0};
  uint32_t conn_done_ms{0};

  // BLE
  std::vector<Dev> devs;
  uint32_t last_ble_prune_ms{0};
  bool devs_dirty{true};
  lv_obj_t *bt_list{nullptr};
  std::vector<Row> bt_rows;

  bool bt_last_enabled{false};
  bool bt_last_active{false};
  bool bt_last_scanning{false};
  uint32_t bt_last_draw{0};

  // Details
  lv_obj_t *info_vals[12]{};
  bool was_connected{false};
  uint32_t connected_since_ms{0};
  uint32_t last_got_ip_ms{0};
  std::string last_ssid;
  std::string security;
};

inline State &state() {
  static State s;
  return s;
}

// Set from the Wi-Fi driver's event task when a scan finishes (status 0 = OK), read on the loop task.
struct DriverScan {
  std::atomic<bool> done{false};
  std::atomic<uint32_t> status{0};
  std::atomic<uint32_t> got_ip_ms{0};
};
inline DriverScan &driver_scan() {
  static DriverScan d;
  return d;
}

inline std::string dbm(int rssi) {
  // U+2212 minus sign, like the rest of the UI.
  return rssi < 0 ? str_sprintf("\xE2\x88\x92%d dBm", -rssi) : str_sprintf("%d dBm", rssi);
}

inline const char *wifi_bars(int rssi) {
  return rssi >= -60 ? NET_ICON_WIFI_4 : rssi >= -70 ? NET_ICON_WIFI_3 : rssi >= -80 ? NET_ICON_WIFI_2 : NET_ICON_WIFI_1;
}

inline const char *sig_bars(int rssi) { return rssi >= -65 ? NET_ICON_SIG_3 : rssi >= -80 ? NET_ICON_SIG_2 : NET_ICON_SIG_1; }

using panel_label::set_text;

inline lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color) {
  return panel_label::label(parent, "", font, color);
}

inline void row_clicked(lv_event_t *e) {
  auto &s = state();
  const auto row = static_cast<size_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)));
  if (row >= s.wifi_rows.size()) return;
  const int idx = s.wifi_rows[row].network_index;
  if (s.on_pick && idx >= 0 && static_cast<size_t>(idx) < s.nets.size()) s.on_pick(idx);
}

// One list row: [icon] title / sub ............ [right]. 64 px tall with a hairline under it.
inline Row make_row(lv_obj_t *list, bool clickable, int index) {
  const auto &s = state();
  Row r;
  r.obj = lv_obj_create(list);
  lv_obj_remove_style_all(r.obj);
  lv_obj_set_size(r.obj, lv_pct(100), 64);
  lv_obj_set_style_radius(r.obj, 20, 0);
  lv_obj_set_style_pad_left(r.obj, 12, 0);
  lv_obj_set_style_pad_right(r.obj, 12, 0);
  lv_obj_set_style_border_side(r.obj, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(r.obj, 1, 0);
  lv_obj_set_style_border_color(r.obj, lv_color_hex(theme_palette::key(theme_palette::HAIRLINE)), 0);
  lv_obj_set_scrollable(r.obj, false);
  if (clickable) {
    lv_obj_set_clickable(r.obj, true);
    lv_obj_set_style_bg_color(r.obj, lv_color_hex(theme_palette::key(theme_palette::PRESSED)), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r.obj, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(r.obj, row_clicked, LV_EVENT_CLICKED, reinterpret_cast<void *>(static_cast<intptr_t>(index)));
  } else {
    lv_obj_set_clickable(r.obj, false);
  }
  r.icon = make_label(r.obj, s.fonts.icons, theme_palette::key(theme_palette::INK));
  lv_obj_align(r.icon, LV_ALIGN_LEFT_MID, 0, 0);
  r.title = make_label(r.obj, s.fonts.title, theme_palette::key(theme_palette::INK));
  lv_label_set_long_mode(r.title, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_size(r.title, 470, 28);
  lv_obj_align(r.title, LV_ALIGN_LEFT_MID, 44, -11);
  r.sub = make_label(r.obj, s.fonts.sub, theme_palette::key(theme_palette::MUTED));
  lv_label_set_long_mode(r.sub, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_size(r.sub, 470, 20);
  lv_obj_align(r.sub, LV_ALIGN_LEFT_MID, 44, 13);
  r.right = make_label(r.obj, s.fonts.icons, theme_palette::key(theme_palette::MUTED));
  lv_obj_align(r.right, LV_ALIGN_RIGHT_MID, 0, 0);
  return r;
}

inline void ensure_rows(std::vector<Row> &rows, lv_obj_t *list, size_t n, bool clickable) {
  while (rows.size() < n) rows.push_back(make_row(list, clickable, static_cast<int>(rows.size())));
  for (size_t i = 0; i < rows.size(); i++) lv_obj_set_hidden(rows[i].obj, i >= n);
}

inline void set_placeholder(Row &r, const char *icon, const std::string &title, const std::string &sub) {
  set_text(r.icon, icon);
  lv_obj_set_style_text_color(r.title, lv_color_hex(theme_palette::key(theme_palette::INK)), 0);
  set_text(r.title, title);
  set_text(r.sub, sub);
  set_text(r.right, "");
  lv_obj_set_clickable(r.obj, false);
}

inline void prune_stale_devs(State &s, uint32_t now) {
  const size_t before = s.devs.size();
  s.devs.erase(std::remove_if(s.devs.begin(), s.devs.end(),
                              [now](const Dev &d) { return now - d.seen_ms > DEV_TTL_MS; }),
               s.devs.end());
  s.last_ble_prune_ms = now;
  if (s.devs.size() != before) s.devs_dirty = true;
}

inline void add_net(const std::string &ssid, int8_t rssi, uint8_t channel, bool secure) {
  auto &s = state();
  if (ssid.empty()) return;  // hidden networks can't be joined from a list
  for (auto &n : s.nets) {
    if (n.ssid == ssid) {  // one row per network name: keep the strongest access point
      if (rssi > n.rssi) n = Net{ssid, rssi, channel, secure};
      return;
    }
  }
  s.nets.push_back(Net{ssid, rssi, channel, secure});
}

inline void finish_scan() {
  auto &s = state();
  std::sort(s.nets.begin(), s.nets.end(), [](const Net &a, const Net &b) { return a.rssi > b.rssi; });
  if (s.nets.size() > MAX_NETS) s.nets.resize(MAX_NETS);
  s.scan = ScanState::DONE;
  s.scan_done_ms = millis();
  s.driver_done_at_ms = 0;
  driver_scan().done.store(false, std::memory_order_release);
  s.nets_dirty = true;
}

#ifdef USE_WIFI_SCAN_RESULTS_LISTENERS
class ScanListener : public esphome::wifi::WiFiScanResultsListener {
 public:
  void on_wifi_scan_results(const esphome::wifi::wifi_scan_vector_t<esphome::wifi::WiFiScanResult> &results) override {
    auto &s = state();
    // ESPHome also scans on its own (reconnects, roaming checks); only take those when we have nothing yet.
    if (s.scan != ScanState::SCANNING && !s.nets.empty()) return;
    s.nets.clear();
    for (const auto &r : results) {
      if (r.get_is_hidden()) continue;
      add_net(std::string(r.get_ssid().c_str(), r.get_ssid().size()), r.get_rssi(), r.get_channel(), r.get_with_auth());
    }
    finish_scan();
    ESP_LOGI(TAG, "Wi-Fi scan: %u networks", (unsigned) s.nets.size());
  }
};

inline ScanListener &listener() {
  static ScanListener l;
  return l;
}
#endif

// Read ESPHome's stored results directly (used if the listener didn't deliver after the driver said "done").
inline void take_stored_results() {
#ifdef USE_WIFI
  auto *w = esphome::wifi::global_wifi_component;
  if (w == nullptr) return;
  auto &s = state();
  s.nets.clear();
  {
    esphome::wifi::ScanResultsLock lock(w);
    for (const auto &r : w->get_scan_result()) {
      if (r.get_is_hidden()) continue;
      add_net(std::string(r.get_ssid().c_str(), r.get_ssid().size()), r.get_rssi(), r.get_channel(), r.get_with_auth());
    }
  }
  finish_scan();
  ESP_LOGI(TAG, "Wi-Fi scan: %u networks (read from stored results)", (unsigned) s.nets.size());
#endif
}

#if defined(USE_WIFI) && defined(USE_ESP32)
inline void on_scan_done_event(void *, esp_event_base_t, int32_t, void *data) {
  auto &d = driver_scan();
  const auto *ev = static_cast<const wifi_event_sta_scan_done_t *>(data);
  d.status.store(ev != nullptr ? ev->status : 1, std::memory_order_relaxed);
  d.done.store(true, std::memory_order_release);
}

inline void on_got_ip_event(void *, esp_event_base_t, int32_t, void *) {
  const uint32_t now = millis();
  driver_scan().got_ip_ms.store(now == 0 ? 1U : now, std::memory_order_release);
}
#endif

inline std::string connected_ssid() {
#ifdef USE_WIFI
  auto *w = esphome::wifi::global_wifi_component;
  if (w == nullptr || !w->is_connected()) return "";
  char buf[esphome::wifi::SSID_BUFFER_SIZE];
  return w->wifi_ssid_to(buf);
#else
  return "HomeNet-5G";
#endif
}

inline int connected_rssi() {
#ifdef USE_WIFI
  auto *w = esphome::wifi::global_wifi_component;
  return (w != nullptr && w->is_connected()) ? w->wifi_rssi() : 0;
#else
  return -58;
#endif
}

inline int connected_channel() {
#ifdef USE_WIFI
  auto *w = esphome::wifi::global_wifi_component;
  return (w != nullptr && w->is_connected()) ? static_cast<int>(w->get_wifi_channel()) : 0;
#else
  return 36;
#endif
}

inline std::string ip_address() {
#ifdef USE_WIFI
  auto *w = esphome::wifi::global_wifi_component;
  if (w == nullptr || !w->is_connected()) return "";
  for (auto &ip : w->get_ip_addresses()) {
    if (ip.is_ip4() && ip.is_set()) {
      char buf[network::IP_ADDRESS_BUFFER_SIZE];
      return ip.str_to(buf);
    }
  }
  return "";
#else
  return "192.168.1.50";
#endif
}

}  // namespace detail

// ---------------------------------------------------------------- setup

// Call once at boot with the list containers (scrollable flex columns) and the two details cards.
inline void init(lv_obj_t *wifi_list, lv_obj_t *bt_list, lv_obj_t *info_left, lv_obj_t *info_right,
                 const Fonts &fonts, std::function<void(int)> on_pick) {
  auto &s = detail::state();
  if (s.ui_ready) return;
  s.fonts = fonts;
  s.wifi_list = wifi_list;
  s.bt_list = bt_list;
  for (lv_obj_t *list : {wifi_list, bt_list}) {  // rows stack top to bottom and scroll (YAML can't flex an empty obj)
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 0, 0);
  }
  s.on_pick = std::move(on_pick);

  static const char *const KEYS[12] = {"Network",    "Signal",  "Channel",     "Security",
                                       "Access point", "Connected for", "IP address", "Subnet mask",
                                       "Gateway",    "DNS",     "MAC address", "Hostname"};
  for (int i = 0; i < 12; i++) {
    lv_obj_t *card = i < 6 ? info_left : info_right;
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), 54);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(theme_palette::key(theme_palette::HAIRLINE)), 0);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_clickable(row, false);
    lv_obj_t *k = detail::make_label(row, fonts.sub, theme_palette::key(theme_palette::MUTED));
    lv_label_set_text(k, KEYS[i]);
    lv_obj_align(k, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *v = detail::make_label(row, fonts.sub, theme_palette::key(theme_palette::INK));
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(v, 210);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_label_set_text(v, "--");
    s.info_vals[i] = v;
  }

#ifdef USE_WIFI_SCAN_RESULTS_LISTENERS
  if (esphome::wifi::global_wifi_component != nullptr)
    esphome::wifi::global_wifi_component->add_scan_results_listener(&detail::listener());
#endif
#if defined(USE_WIFI) && defined(USE_ESP32)
  esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, detail::on_scan_done_event, nullptr);
  esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, detail::on_got_ip_event, nullptr);
#endif
  s.ui_ready = true;
}

#ifndef USE_ESP32
// Sample data for the host preview (no radio there).
inline void demo() {
  auto &s = detail::state();
  s.nets = {{"HomeNet-IoT", -61, 6, true}, {"Garden-AP", -71, 11, true},        {"BT-Hub-7F2A", -76, 1, true},
            {"Guest", -79, 6, false},       {"DIRECT-41-Printer", -84, 11, true}, {"Neighbour_2.4", -88, 1, true}};
  s.scan = ScanState::DONE;
  s.scan_done_ms = millis();
  s.nets_dirty = true;
  const uint32_t now = millis();
  s.devs = {{1, "A4:C1:38:5E:21:9B", "LYWSD03MMC", "", NET_ICON_THERMO, -54, false, now},
            {2, "6C:2F:8A:11:04:E3", "Galaxy Watch6", "", NET_ICON_WATCH, -63, false, now},
            {3, "E3:60:59:2C:7A:10", "Govee H5075", "", NET_ICON_SENSOR, -69, false, now},
            {4, "0C:47:C9:3B:88:5D", "Echo Dot", "", NET_ICON_SPEAKER, -74, false, now},
            {5, "5A:9E:12:C4:07:F1", "", "Apple", NET_ICON_PHONE, -81, true, now},
            {6, "71:0B:D5:6E:44:A8", "", "", NET_ICON_DEVICE, -91, true, now}};
  s.devs_dirty = true;
}
#endif

// ---------------------------------------------------------------- Wi-Fi

// Start a scan of nearby networks (results arrive a few seconds later). Returns false if one can't start now.
inline bool scan() {
  auto &s = detail::state();
  if (s.scan == ScanState::SCANNING) return true;
#if defined(USE_WIFI) && defined(USE_ESP32)
  auto *w = esphome::wifi::global_wifi_component;
  if (w == nullptr || !w->is_connected() || w->is_roaming_scan_active() || s.conn == ConnState::CONNECTING) {
    // Not connected: ESPHome is scanning by itself while it reconnects; the listener picks those results up.
    ESP_LOGW(detail::TAG, "Wi-Fi scan skipped (connected=%d, roaming=%d, joining=%d)", w != nullptr && w->is_connected(),
             w != nullptr && w->is_roaming_scan_active(), s.conn == ConnState::CONNECTING);
    s.scan = ScanState::FAILED;
    s.nets_dirty = true;
    return false;
  }
  wifi_scan_config_t cfg{};
  cfg.show_hidden = false;
  cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  cfg.scan_time.active.min = 80;
  cfg.scan_time.active.max = 160;  // short dwell per channel keeps the connection responsive
  detail::driver_scan().done.store(false, std::memory_order_release);
  s.driver_done_at_ms = 0;
  const esp_err_t err = esp_wifi_scan_start(&cfg, false);
  if (err != ESP_OK) {
    ESP_LOGW(detail::TAG, "Wi-Fi scan didn't start: %s", esp_err_to_name(err));
    s.scan = ScanState::FAILED;
    s.nets_dirty = true;
    return false;
  }
  s.scan = ScanState::SCANNING;
  s.scan_started_ms = millis();
  s.nets_dirty = true;
  ESP_LOGI(detail::TAG, "Wi-Fi scan started");
  return true;
#else
  demo();
  return true;
#endif
}


// Results older than this many ms (or none yet) mean the list should be refreshed when the page opens.
inline bool scan_stale(uint32_t max_age_ms) {
  const auto &s = detail::state();
  return s.scan != ScanState::SCANNING && (s.nets.empty() || millis() - s.scan_done_ms > max_age_ms);
}

namespace detail {
inline const Net *net_at(int idx) {
  const auto &s = state();
  return (idx >= 0 && static_cast<size_t>(idx) < s.nets.size()) ? &s.nets[idx] : nullptr;
}
}  // namespace detail

inline std::string net_ssid(int idx) {
  const Net *n = detail::net_at(idx);
  return n ? n->ssid : std::string();
}

inline bool net_secure(int idx) {
  const Net *n = detail::net_at(idx);
  return n == nullptr || n->secure;
}

inline std::string net_summary(int idx) {
  const Net *n = detail::net_at(idx);
  if (n == nullptr) return "";
  return std::string(n->secure ? "Secured" : "Open") + " · " + detail::dbm(n->rssi) + " · Channel " +
         std::to_string(n->channel);
}

// Track a wifi.configure attempt (the action itself lives in YAML).
inline void connect_started(const std::string &ssid) {
  auto &s = detail::state();
  s.conn = ConnState::CONNECTING;
  s.conn_ssid = ssid;
  s.conn_started_ms = millis();
}
inline void connect_finished(bool ok) {
  auto &s = detail::state();
  s.conn = ok ? ConnState::OK : ConnState::FAILED;
  s.conn_done_ms = millis();
  if (ok) {
    s.nets.clear();  // the old list was taken from the previous network's position; rescan on next visit
    s.security.clear();
    s.last_ssid.clear();
    s.connected_since_ms = s.conn_done_ms;
  }
  s.nets_dirty = true;
}
inline bool connecting() { return detail::state().conn == ConnState::CONNECTING; }

// ---------------------------------------------------------------- BLE

// Feed every advertisement here (esp32_ble_tracker on_ble_advertise). Template so this header needn't include
// the BLE tracker (the host preview has none).
template<typename D> void ble_seen(const D &d) {
  auto &s = detail::state();
  const uint64_t addr = d.address_uint64();
  const uint32_t now = millis();
  if (!s.devs.empty() && (now - s.last_ble_prune_ms >= 5000U || s.devs.size() >= detail::MAX_DEVS)) {
    detail::prune_stale_devs(s, now);
  }
  Dev *dev = nullptr;
  for (auto &x : s.devs) {
    if (x.addr == addr) {
      dev = &x;
      break;
    }
  }
  if (dev == nullptr) {
    if (s.devs.size() >= detail::MAX_DEVS) {
      // Full: replace the weakest device, but only with a stronger one.
      auto weakest = std::min_element(s.devs.begin(), s.devs.end(), [](const Dev &a, const Dev &b) { return a.rssi < b.rssi; });
      if (weakest == s.devs.end() || weakest->rssi >= d.get_rssi()) return;
      s.devs.erase(weakest);
    }
    s.devs.push_back(Dev{addr, "", "", "", NET_ICON_DEVICE, 0, false, now});
    dev = &s.devs.back();
    char mac[18];
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", (unsigned) ((addr >> 40) & 0xFF),
             (unsigned) ((addr >> 32) & 0xFF), (unsigned) ((addr >> 24) & 0xFF), (unsigned) ((addr >> 16) & 0xFF),
             (unsigned) ((addr >> 8) & 0xFF), (unsigned) (addr & 0xFF));
    dev->mac = mac;
    dev->random = static_cast<int>(d.get_address_type()) != 0;  // non-public (random / RPA)
  }
  dev->rssi = static_cast<int8_t>(d.get_rssi());
  dev->seen_ms = now;
  const auto name = d.get_name();
  if (name.size() > 0) dev->name.assign(name.c_str(), name.size());

  // Best-effort device type and maker from the advertisement.
  const char *icon = nullptr;
  for (const auto &md : d.get_manufacturer_datas()) {
    if (md.uuid.type() != std::decay_t<decltype(md.uuid)>::Type::UUID16) continue;
    switch (md.uuid.uuid16()) {
      case 0x004C: dev->vendor = "Apple"; break;
      case 0x0006: dev->vendor = "Microsoft"; break;
      case 0x0075: dev->vendor = "Samsung"; break;
      case 0x00E0: dev->vendor = "Google"; break;
      case 0x0171: dev->vendor = "Amazon"; break;
      case 0xEC88: dev->vendor = "Govee"; icon = NET_ICON_SENSOR; break;
      default: break;
    }
  }
  for (const auto &u : d.get_service_uuids()) {
    if (u.type() != std::decay_t<decltype(u)>::Type::UUID16) continue;
    const uint16_t v = u.uuid16();
    if (v == 0x181A || v == 0xFCD2 || v == 0xFE95) icon = NET_ICON_THERMO;  // environment / BTHome / Xiaomi
  }
  for (const auto &sd : d.get_service_datas()) {
    if (sd.uuid.type() != std::decay_t<decltype(sd.uuid)>::Type::UUID16) continue;
    const uint16_t v = sd.uuid.uuid16();
    if (v == 0x181A || v == 0xFCD2 || v == 0xFE95) icon = NET_ICON_THERMO;  // BTHome / Xiaomi advertise via service data
  }
  const auto &app = d.get_appearance();
  if (icon == nullptr && app.has_value()) {
    switch (*app >> 6) {
      case 0x01: icon = NET_ICON_PHONE; break;
      case 0x03: icon = NET_ICON_WATCH; break;
      case 0x0C: icon = NET_ICON_THERMO; break;
      case 0x15: icon = NET_ICON_SENSOR; break;
      case 0x21: case 0x25: icon = NET_ICON_HEADPHONES; break;
      default: break;
    }
  }
  if (icon == nullptr && !dev->name.empty()) {
    const std::string &n = dev->name;
    if (n.find("Watch") != std::string::npos) icon = NET_ICON_WATCH;
    else if (n.find("Buds") != std::string::npos || n.find("AirPods") != std::string::npos ||
             n.find("WH-") != std::string::npos || n.find("WF-") != std::string::npos)
      icon = NET_ICON_HEADPHONES;
    else if (n.find("Echo") != std::string::npos || n.find("Speaker") != std::string::npos) icon = NET_ICON_SPEAKER;
    else if (n.find("Phone") != std::string::npos || n.find("Pixel") != std::string::npos) icon = NET_ICON_PHONE;
  }
  if (icon == nullptr && dev->vendor == "Apple") icon = NET_ICON_PHONE;
  if (icon != nullptr) dev->icon = icon;
  s.devs_dirty = true;
}

inline void ble_clear() {
  auto &s = detail::state();
  s.devs.clear();
  s.devs_dirty = true;
}

inline size_t ble_count(bool prune = false) {
  auto &s = detail::state();
  if (prune) detail::prune_stale_devs(s, millis());
  return s.devs.size();
}

// ---------------------------------------------------------------- refresh

// Wi-Fi page: scan status text for the Scan button, list rows, and the "current connection" card.
inline void refresh_wifi(lv_obj_t *scan_icon, lv_obj_t *scan_label, lv_obj_t *count_label, lv_obj_t *cur_icon,
                         lv_obj_t *cur_name, lv_obj_t *cur_sub, lv_obj_t *cur_chip, lv_obj_t *cur_chip_l) {
  auto &s = detail::state();
  if (!s.ui_ready) return;
  const uint32_t now = millis();
  if (s.scan == ScanState::SCANNING) {
    auto &d = detail::driver_scan();
    const bool drv_done = d.done.load(std::memory_order_acquire);
    const uint32_t drv_status = drv_done ? d.status.load(std::memory_order_relaxed) : 0;
    if (drv_done && s.driver_done_at_ms == 0) s.driver_done_at_ms = now;
    if (drv_done && drv_status != 0) {
      ESP_LOGW(detail::TAG, "Wi-Fi scan failed in the driver (status %u)", (unsigned) drv_status);
      s.scan = ScanState::FAILED;
      s.nets_dirty = true;
    } else if (drv_done && now - s.driver_done_at_ms > 1500) {
      detail::take_stored_results();  // the listener should have run by now; read what ESPHome kept
    } else if (now - s.scan_started_ms > detail::SCAN_TIMEOUT_MS) {
      ESP_LOGW(detail::TAG, "Wi-Fi scan timed out (driver done=%d)", (int) drv_done);
      s.scan = ScanState::FAILED;  // never heard back (e.g. the driver dropped it during a reconnect)
      s.nets_dirty = true;
    }
    if (s.scan != ScanState::SCANNING) {
      d.done.store(false, std::memory_order_release);
      s.driver_done_at_ms = 0;
    }
  }
  detail::set_text(scan_icon, s.scan == ScanState::SCANNING ? "\uE88B" : "\uE5D5");  // hourglass / refresh
  detail::set_text(scan_label, s.scan == ScanState::SCANNING ? "Scanning\xE2\x80\xA6" : "Scan");

  // Current connection, or the attempt in progress.
  const std::string ssid = detail::connected_ssid();
  if (s.conn == ConnState::CONNECTING) {
    const uint32_t secs = (now - s.conn_started_ms) / 1000;
    detail::set_text(cur_icon, NET_ICON_SEARCH);
    detail::set_text(cur_name, s.conn_ssid);
    detail::set_text(cur_sub, str_sprintf("Connecting\xE2\x80\xA6 %u s \xC2\xB7 goes back to the previous network if it fails",
                                          (unsigned) secs));
    detail::set_text(cur_chip_l, "Connecting");
  } else if (!ssid.empty()) {
    const int rssi = detail::connected_rssi();
    detail::set_text(cur_icon, detail::wifi_bars(rssi));
    detail::set_text(cur_name, ssid);
    std::string sub = detail::ip_address() + " \xC2\xB7 " + detail::dbm(rssi) + " \xC2\xB7 Channel " +
                      std::to_string(detail::connected_channel());
    if (s.conn == ConnState::FAILED && now - s.conn_done_ms < 60000)
      sub = "Couldn\xE2\x80\x99t join " + s.conn_ssid + " \xC2\xB7 back on " + ssid;
    detail::set_text(cur_sub, sub);
    detail::set_text(cur_chip_l, "Connected");
  } else {
    detail::set_text(cur_icon, "\uE648");  // wifi_off
    detail::set_text(cur_name, "Not connected");
    detail::set_text(cur_sub, "Reconnecting\xE2\x80\xA6 the \xE2\x80\x9CGuition-Hub-Setup\xE2\x80\x9D hotspot starts after 1 minute");
    detail::set_text(cur_chip_l, "Offline");
  }
  lv_obj_set_hidden(cur_chip, false);

  if (!s.nets_dirty) return;
  s.nets_dirty = false;

  // Show every network except the one we're on.
  std::vector<int> shown;
  for (size_t i = 0; i < s.nets.size(); i++)
    if (s.nets[i].ssid != ssid) shown.push_back(static_cast<int>(i));

  if (shown.empty()) {
    detail::set_text(count_label, "Available networks");
    detail::ensure_rows(s.wifi_rows, s.wifi_list, 1, true);
    auto &r = s.wifi_rows[0];
    if (s.scan == ScanState::SCANNING)
      detail::set_placeholder(r, "\uE88B", "Looking for networks\xE2\x80\xA6", "This takes a few seconds");
    else if (s.scan == ScanState::FAILED)
      detail::set_placeholder(r, "\uE648", "Couldn\xE2\x80\x99t scan right now", "Try again in a moment");
    else
      detail::set_placeholder(r, "\uE5D5", "No other networks found", "Tap Scan to look again");
    return;
  }

  detail::set_text(count_label, str_sprintf("Available networks \xC2\xB7 %u", (unsigned) shown.size()));
  detail::ensure_rows(s.wifi_rows, s.wifi_list, shown.size(), true);
  for (size_t i = 0; i < shown.size(); i++) {
    const Net &n = s.nets[shown[i]];
    auto &r = s.wifi_rows[i];
    r.network_index = shown[i];
    lv_obj_set_clickable(r.obj, true);
    detail::set_text(r.icon, detail::wifi_bars(n.rssi));
    detail::set_text(r.title, n.ssid);
    detail::set_text(r.sub, net_summary(r.network_index));
    detail::set_text(r.right, n.secure ? NET_ICON_LOCK : "");
  }
}

// Bluetooth page list. `active` = the BLE stack is running; `scanning` = the scanner is on.
inline void refresh_bt(lv_obj_t *count_label, bool enabled, bool active, bool scanning) {
  auto &s = detail::state();
  if (!s.ui_ready) return;
  const uint32_t now = millis();
  // Age out devices we haven't heard from (only while scanning, so the list doesn't empty itself when paused).
  if (scanning) {
    detail::prune_stale_devs(s, now);
  }
  const bool state_changed =
      enabled != s.bt_last_enabled || active != s.bt_last_active || scanning != s.bt_last_scanning;
  if (state_changed) s.devs_dirty = true;
  s.bt_last_enabled = enabled;
  s.bt_last_active = active;
  s.bt_last_scanning = scanning;
  if (!s.devs_dirty || (!state_changed && s.bt_last_draw != 0 && now - s.bt_last_draw < 1000)) return;
  s.devs_dirty = false;
  s.bt_last_draw = now;

  if (!enabled || !active || s.devs.empty()) {
    detail::set_text(count_label, "Nearby devices");
    detail::ensure_rows(s.bt_rows, s.bt_list, 1, false);
    auto &r = s.bt_rows[0];
    if (!enabled)
      detail::set_placeholder(r, "\uE1A9", "Bluetooth is off", "Turn it on to see nearby Bluetooth LE devices");
    else if (!active)
      detail::set_placeholder(r, "\uE88B", "Starting Bluetooth\xE2\x80\xA6", "The radio on the ESP32-C6 is coming up");
    else if (scanning)
      detail::set_placeholder(r, "\uE1AA", "Looking for devices\xE2\x80\xA6", "Devices appear as they advertise");
    else
      detail::set_placeholder(r, "\uE5D5", "No devices yet", "Tap Scan to look for nearby devices");
    return;
  }

  std::vector<const Dev *> order;
  order.reserve(s.devs.size());
  for (const auto &d : s.devs) order.push_back(&d);
  std::sort(order.begin(), order.end(), [](const Dev *a, const Dev *b) { return a->rssi > b->rssi; });

  detail::set_text(count_label, str_sprintf("Nearby devices \xC2\xB7 %u \xC2\xB7 strongest first", (unsigned) order.size()));
  detail::ensure_rows(s.bt_rows, s.bt_list, order.size(), false);
  for (size_t i = 0; i < order.size(); i++) {
    const Dev &d = *order[i];
    auto &r = s.bt_rows[i];
    detail::set_text(r.icon, d.icon);
    const bool named = !d.name.empty();
    detail::set_text(r.title, named ? d.name : (d.vendor.empty() ? std::string("Unknown device") : d.vendor + " device"));
    lv_obj_set_style_text_color(r.title, lv_color_hex(named ? theme_palette::key(theme_palette::INK) : theme_palette::key(theme_palette::MUTED)), 0);
    detail::set_text(r.sub, d.mac + (d.random ? " \xC2\xB7 random address" : "") + " \xC2\xB7 " + detail::dbm(d.rssi));
    detail::set_text(r.right, detail::sig_bars(d.rssi));
  }
}

// Network overview card + details page values.
inline void refresh_info(lv_obj_t *hero_ssid, lv_obj_t *hero_sub, lv_obj_t *hero_chip_l, lv_obj_t *ov_wifi_sub) {
  auto &s = detail::state();
  if (!s.ui_ready) return;
  const std::string ssid = detail::connected_ssid();
  const bool up = !ssid.empty();
  const uint32_t now = millis();
  const uint32_t ev_ip_ms = detail::driver_scan().got_ip_ms.load(std::memory_order_acquire);
  if (up && (!s.was_connected || ssid != s.last_ssid || (ev_ip_ms != 0 && ev_ip_ms != s.last_got_ip_ms))) {
    s.connected_since_ms = (ev_ip_ms != 0) ? ev_ip_ms : now;
    s.last_got_ip_ms = ev_ip_ms;
    s.last_ssid = ssid;
    s.security.clear();
  } else if (!up) {
    s.last_ssid.clear();
    s.security.clear();
  }
  s.was_connected = up;

  const std::string ip = up ? detail::ip_address() : std::string();
  const int rssi = up ? detail::connected_rssi() : 0;
  const int ch = up ? detail::connected_channel() : 0;

  if (s.conn == ConnState::CONNECTING) {
    detail::set_text(hero_ssid, s.conn_ssid);
    detail::set_text(hero_sub, "Connecting\xE2\x80\xA6");
    detail::set_text(hero_chip_l, "Connecting");
  } else if (up) {
    detail::set_text(hero_ssid, ssid);
    detail::set_text(hero_sub, ip + " \xC2\xB7 " + detail::dbm(rssi) + " \xC2\xB7 Channel " + std::to_string(ch));
    detail::set_text(hero_chip_l, "Online");
  } else {
    detail::set_text(hero_ssid, "Not connected");
    detail::set_text(hero_sub, "Reconnecting\xE2\x80\xA6");
    detail::set_text(hero_chip_l, "Offline");
  }
  detail::set_text(ov_wifi_sub, up ? ssid + " \xC2\xB7 scan and join another network" : "Scan and join a network");

  if (s.info_vals[0] == nullptr) return;
  std::string v[12];
  for (auto &x : v) x = "--";
  if (up) {
    v[0] = ssid;
    v[1] = detail::dbm(rssi) + (rssi >= -60 ? " \xC2\xB7 Excellent" : rssi >= -70 ? " \xC2\xB7 Good" : rssi >= -80 ? " \xC2\xB7 Fair" : " \xC2\xB7 Weak");
    v[2] = std::to_string(ch) + (ch > 14 ? " \xC2\xB7 5 GHz" : " \xC2\xB7 2.4 GHz");
    const uint32_t mins = (now - s.connected_since_ms) / 60000;
    v[5] = mins >= 60 ? str_sprintf("%u h %u min", (unsigned) (mins / 60), (unsigned) (mins % 60))
                      : str_sprintf("%u min", (unsigned) mins);
    v[6] = ip;
#if defined(USE_WIFI) && defined(USE_ESP32)
    auto *w = esphome::wifi::global_wifi_component;
    const auto bssid = w->wifi_bssid();
    v[4] = str_sprintf("%02X:%02X:%02X:%02X:%02X:%02X", bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5]);
    if (s.security.empty()) {
      // One RPC to the C6, only when the security type isn't known for this connection yet.
      wifi_ap_record_t ap{};
      if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        switch (ap.authmode) {
          case WIFI_AUTH_OPEN: s.security = "Open"; break;
          case WIFI_AUTH_WEP: s.security = "WEP"; break;
          case WIFI_AUTH_WPA_PSK: s.security = "WPA-Personal"; break;
          case WIFI_AUTH_WPA2_PSK: s.security = "WPA2-Personal"; break;
          case WIFI_AUTH_WPA_WPA2_PSK: s.security = "WPA/WPA2-Personal"; break;
          case WIFI_AUTH_WPA3_PSK: s.security = "WPA3-Personal"; break;
          case WIFI_AUTH_WPA2_WPA3_PSK: s.security = "WPA2/WPA3-Personal"; break;
          case WIFI_AUTH_WPA2_ENTERPRISE: s.security = "WPA2-Enterprise"; break;
          default: s.security = "Secured"; break;
        }
      }
    }
    v[3] = s.security.empty() ? "--" : s.security;
    esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ipi{};
    if (nif != nullptr && esp_netif_get_ip_info(nif, &ipi) == ESP_OK) {
      char buf[16];
      esp_ip4addr_ntoa(&ipi.netmask, buf, sizeof(buf));
      v[7] = buf;
      esp_ip4addr_ntoa(&ipi.gw, buf, sizeof(buf));
      v[8] = buf;
    }
    char dbuf[network::IP_ADDRESS_BUFFER_SIZE];
    v[9] = w->get_dns_address(0).str_to(dbuf);
#else
    v[3] = "WPA2-Personal";
    v[4] = "9C:53:22:4E:0A:17";
    v[7] = "255.255.255.0";
    v[8] = "192.168.1.1";
    v[9] = "192.168.1.1";
#endif
  }
  char mac[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  v[10] = get_mac_address_pretty_into_buffer(mac);
  v[11] = std::string(App.get_name().c_str(), App.get_name().size());
  for (int i = 0; i < 12; i++) detail::set_text(s.info_vals[i], v[i]);
}

}  // namespace net_panel

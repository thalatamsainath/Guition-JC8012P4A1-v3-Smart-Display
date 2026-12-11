// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

// Settings > Thread: status, mode (Off / Router / Border router), neighbours, network details and the C6 radio.
//
// The static parts of the section are YAML widgets in overlay_settings.yaml; this header owns the data and the
// dynamic rows (neighbour list, details key/value rows). Everything runs on the loop task (Core 1), like the rest
// of the LVGL code. OpenThread data is read under the OpenThread API lock with a short timeout, so a busy stack
// skips a refresh instead of stalling the UI.
//
// Builds without the thread package (no USE_OPENTHREAD) compile the same calls against empty data, so the
// Settings dialog doesn't depend on the package; the page then says Thread isn't in this build.
//
// Mode follows the "Thread Mode" select (thread_router.yaml), index 0 Router, 1 Border router, 2 Off; tick()
// gets the select from that package's interval and keeps the stack in line with it.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "lvgl.h"
#include "panel_label.h"
#include "theme_palette.h"

#ifdef USE_OPENTHREAD
#include "esphome/components/openthread/openthread.h"
#include <openthread/error.h>
#include <openthread/ip6.h>
#include <openthread/link.h>
#include <openthread/netdata.h>
#include <openthread/platform/radio.h>
#include <openthread/thread.h>
#include <openthread/thread_ftd.h>
#endif
#ifdef USE_SELECT
#include "esphome/components/select/select.h"
#endif

namespace thread_panel {

using esphome::millis;
using esphome::str_sprintf;

// Material Icons code points (in font_material_icons' glyph list).
#define THR_ICON_STAR "\uE838"
#define THR_ICON_ROUTER "\uEBBA"   // cell_tower
#define THR_ICON_CHILD "\uE51E"    // sensors
#define THR_ICON_SIG_3 "\uE202"
#define THR_ICON_SIG_2 "\uEBE3"
#define THR_ICON_SIG_1 "\uEBDF"
#define THR_ICON_INFO "\uE88E"

// Select indices of "Thread Mode".
enum Mode : int { MODE_ROUTER = 0, MODE_BORDER = 1, MODE_OFF = 2 };

struct Fonts {
  const lv_font_t *title, *sub, *icons, *caption;
};

struct Neighbor {
  uint16_t rloc16;
  bool child;       // attached to this panel
  bool rx_on;       // false = sleepy end device
  bool ftd;
  int8_t rssi;
  uint32_t age_s;
  bool leader;
  bool border_router;
};

struct Info {
  bool built{false};      // thread package in this build
  bool stack_up{false};   // lock usable and task running
  bool rcp_failed{false}; // C6 firmware has no Thread radio (task gave up)
  bool snap_ok{false};    // last snapshot succeeded
  int role{0};            // otDeviceRole
  std::string name;
  uint8_t channel{0};
  uint16_t pan_id{0};
  std::string ext_pan_id;
  std::string mesh_prefix;
  uint32_t partition{0};
  uint16_t leader_rloc{0xFFFF};
  uint16_t rloc16{0xFFFF};
  std::string ext_addr;
  std::string ml_eid;
  int routers{0};
  int border_routers{0};
  bool other_border_router{false};
  uint32_t tx_retry{0}, tx_cca{0}, partition_changes{0};
  bool border_routing_active{false};
  std::vector<Neighbor> nbrs;
  uint32_t snap_ms{0};
};

namespace detail {

static const char *const TAG = "thread_panel";
constexpr int KV_LEFT = 11;   // Network (7) + This panel (4)
constexpr int KV_RIGHT = 5;
constexpr int8_t RSSI_INVALID = 127;

struct Row {
  lv_obj_t *obj{nullptr}, *icon{nullptr}, *title{nullptr}, *sub{nullptr}, *val{nullptr}, *bars{nullptr};
};

struct State {
  Fonts fonts{};
  bool ui_ready{false};
  Info info;
  int mode{MODE_ROUTER};
  bool mode_known{false};
  bool we_disabled{false};         // we turned Thread off for mode Off (only then do we turn it back on)
  bool reconciled_stack{false};    // true once Thread enable state matched mode after stack_up
  int reconciled_mode{-1};
  bool reconciled_left{false};
  bool left{false};                // left the network; stays out until restart
  int last_role{-1};
  uint32_t role_since_ms{0};
  std::function<void(int)> set_select;
  lv_obj_t *nb_list{nullptr};
  std::vector<Row> nb_rows;
  lv_obj_t *kv_l[KV_LEFT]{};
  lv_obj_t *kv_r[KV_RIGHT]{};
};

inline State &state() {
  static State s;
  return s;
}

using panel_label::set_bg_color;
using panel_label::set_text;
using panel_label::set_text_color;

inline lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color) {
  return panel_label::label(parent, "", font, color);
}

inline uint32_t role_age_ms() {
#ifdef USE_OPENTHREAD
  if (auto *c = esphome::openthread::global_openthread_component; c != nullptr) {
    const uint32_t since = c->get_role_since_ms();
    if (since != 0) return millis() - since;
  }
#endif
  return millis() - state().role_since_ms;
}

inline const char *role_name(int role) {
  switch (role) {
    case 1: return "Detached";
    case 2: return "Child";
    case 3: return "Router";
    case 4: return "Leader";
    default: return "Off";
  }
}

inline int count_routers(const Info &in) {
  return static_cast<int>(std::count_if(in.nbrs.begin(), in.nbrs.end(), [](const Neighbor &n) { return !n.child; }));
}
inline int count_children(const Info &in) { return static_cast<int>(in.nbrs.size()) - count_routers(in); }

inline bool valid_rssi(int8_t rssi) { return rssi != RSSI_INVALID && rssi != 0; }

inline std::string hex_bytes(const uint8_t *b, size_t n) {
  std::string out;
  char buf[3];
  for (size_t i = 0; i < n; i++) {
    snprintf(buf, sizeof(buf), "%02x", b[i]);
    out += buf;
  }
  return out;
}

// "3f1c…9d20": the ends of a long hex id, enough to tell two apart.
inline std::string short_hex(const std::string &h) {
  return h.size() <= 10 ? h : h.substr(0, 4) + "…" + h.substr(h.size() - 4);
}

inline std::string dbm(int rssi) {
  if (!valid_rssi(static_cast<int8_t>(rssi))) return "--";
  return rssi < 0 ? str_sprintf("\xE2\x88\x92%d dBm", -rssi) : str_sprintf("%d dBm", rssi);
}

inline const char *sig_bars(int rssi) {
  if (!valid_rssi(static_cast<int8_t>(rssi))) return "";
  return rssi >= -65 ? THR_ICON_SIG_3 : rssi >= -80 ? THR_ICON_SIG_2 : THR_ICON_SIG_1;
}

inline std::string ago(uint32_t s) {
  if (s < 60) return str_sprintf("%u s ago", (unsigned) s);
  if (s < 3600) return str_sprintf("%u min ago", (unsigned) (s / 60));
  return str_sprintf("%u h ago", (unsigned) (s / 3600));
}

inline std::string duration(uint32_t ms) {
  const uint32_t m = ms / 60000;
  if (m < 1) return "just now";
  if (m < 60) return str_sprintf("%u min", (unsigned) m);
  if (m < 60 * 48) return str_sprintf("%u h %u m", (unsigned) (m / 60), (unsigned) (m % 60));
  return str_sprintf("%u days", (unsigned) (m / 1440));
}

#ifdef USE_OPENTHREAD
inline std::string ip6_str(const otIp6Address &a) {
  char buf[OT_IP6_ADDRESS_STRING_SIZE];
  otIp6AddressToString(&a, buf, sizeof(buf));
  return buf;
}

// Copy what the page shows out of the stack. Returns false when the lock isn't free right now.
inline bool snapshot(Info &in) {
  using esphome::openthread::InstanceLock;
  auto lock = InstanceLock::try_acquire(20);
  if (!lock) return false;
  otInstance *ot = lock.get_instance();
  in.role = otThreadGetDeviceRole(ot);
  in.name = otThreadGetNetworkName(ot);
  in.channel = otLinkGetChannel(ot);
  in.pan_id = otLinkGetPanId(ot);
  in.ext_pan_id = hex_bytes(otThreadGetExtendedPanId(ot)->m8, OT_EXT_PAN_ID_SIZE);
  {
    const otMeshLocalPrefix *p = otThreadGetMeshLocalPrefix(ot);
    otIp6Prefix pfx{};
    memcpy(pfx.mPrefix.mFields.m8, p->m8, sizeof(p->m8));
    pfx.mLength = 64;
    char buf[OT_IP6_PREFIX_STRING_SIZE];
    otIp6PrefixToString(&pfx, buf, sizeof(buf));
    in.mesh_prefix = buf;
  }
  const bool attached = in.role >= OT_DEVICE_ROLE_CHILD;
  in.partition = attached ? otThreadGetPartitionId(ot) : 0;
  in.leader_rloc = 0xFFFF;
  if (attached) {
    otIp6Address la;
    if (otThreadGetLeaderRloc(ot, &la) == OT_ERROR_NONE) in.leader_rloc = (la.mFields.m8[14] << 8) | la.mFields.m8[15];
  }
  in.rloc16 = otThreadGetRloc16(ot);
  in.ext_addr = hex_bytes(otLinkGetExtendedAddress(ot)->m8, OT_EXT_ADDRESS_SIZE);
  in.ml_eid = ip6_str(*otThreadGetMeshLocalEid(ot));

  in.routers = 0;
  if (attached) {
    const uint8_t max_id = otThreadGetMaxRouterId(ot);
    for (uint8_t id = 0; id <= max_id; id++) {
      otRouterInfo ri;
      if (otThreadGetRouterInfo(ot, id, &ri) == OT_ERROR_NONE && ri.mAllocated) in.routers++;
    }
  }

  // Border routers: whoever publishes an on-mesh prefix or an external route in the network data.
  std::vector<uint16_t> brs;
  auto add_br = [&](uint16_t r) {
    if (std::find(brs.begin(), brs.end(), r) == brs.end()) brs.push_back(r);
  };
  {
    otNetworkDataIterator it = OT_NETWORK_DATA_ITERATOR_INIT;
    otBorderRouterConfig cfg;
    while (otNetDataGetNextOnMeshPrefix(ot, &it, &cfg) == OT_ERROR_NONE) add_br(cfg.mRloc16);
  }
  {
    otNetworkDataIterator it = OT_NETWORK_DATA_ITERATOR_INIT;
    otExternalRouteConfig rc;
    while (otNetDataGetNextRoute(ot, &it, &rc) == OT_ERROR_NONE) add_br(rc.mRloc16);
  }
  in.border_routers = static_cast<int>(brs.size());
  in.other_border_router = std::any_of(brs.begin(), brs.end(), [&](uint16_t r) { return r != in.rloc16; });

  in.nbrs.clear();
  {
    otNeighborInfoIterator it = OT_NEIGHBOR_INFO_ITERATOR_INIT;
    otNeighborInfo ni;
    while (otThreadGetNextNeighborInfo(ot, &it, &ni) == OT_ERROR_NONE && in.nbrs.size() < 32) {
      Neighbor n{};
      n.rloc16 = ni.mRloc16;
      n.child = ni.mIsChild;
      n.rx_on = ni.mRxOnWhenIdle;
      n.ftd = ni.mFullThreadDevice;
      n.rssi = ni.mAverageRssi != OT_RADIO_RSSI_INVALID && ni.mAverageRssi != 0 ? ni.mAverageRssi
               : (ni.mLastRssi != OT_RADIO_RSSI_INVALID && ni.mLastRssi != 0 ? ni.mLastRssi : RSSI_INVALID);
      n.age_s = ni.mAge;
      n.leader = ni.mRloc16 == in.leader_rloc;
      n.border_router = std::find(brs.begin(), brs.end(), ni.mRloc16) != brs.end();
      in.nbrs.push_back(n);
    }
  }
  // Routers first (leader on top, then strongest measured RSSI), then this panel's children.
  std::sort(in.nbrs.begin(), in.nbrs.end(), [](const Neighbor &a, const Neighbor &b) {
    if (a.child != b.child) return !a.child;
    if (a.leader != b.leader) return a.leader;
    const bool va = valid_rssi(a.rssi), vb = valid_rssi(b.rssi);
    if (va != vb) return va;
    return a.rssi > b.rssi;
  });

  const otMacCounters *mc = otLinkGetCounters(ot);
  in.tx_retry = mc->mTxRetry;
  in.tx_cca = mc->mTxErrCca;
  in.partition_changes = otThreadGetMleCounters(ot)->mPartitionIdChanges;
  return true;
}

// Turn the Thread interface / border routing on or off to match the mode. Returns early without locking
// unless something changed or the stack just came up.
inline void reconcile(State &s) {
  using esphome::openthread::InstanceLock;
  auto *c = esphome::openthread::global_openthread_component;
  if (c == nullptr || !c->is_lock_initialized() || c->is_task_exited()) {
    s.reconciled_stack = false;
    return;
  }
#ifdef USE_OPENTHREAD_BORDER_ROUTER
  const bool want_br = s.mode == MODE_BORDER && !s.left;
  if (c->get_border_routing() != want_br) c->set_border_routing(want_br);
#endif
  if (s.reconciled_stack && s.reconciled_mode == s.mode && s.reconciled_left == s.left) return;
  const bool want_on = s.mode != MODE_OFF && !s.left;
  if (want_on && !s.we_disabled) {
    s.reconciled_stack = true;
    s.reconciled_mode = s.mode;
    s.reconciled_left = s.left;
    return;
  }
  auto lock = InstanceLock::try_acquire(0);
  if (!lock) return;
  otInstance *ot = lock.get_instance();
  const bool is_on = otThreadGetDeviceRole(ot) != OT_DEVICE_ROLE_DISABLED;
  if (want_on != is_on && otThreadSetEnabled(ot, want_on) == OT_ERROR_NONE) {
    s.we_disabled = !want_on;
    ESP_LOGI(TAG, "Thread %s", want_on ? "on" : "off (mode Off)");
  }
  s.reconciled_stack = true;
  s.reconciled_mode = s.mode;
  s.reconciled_left = s.left;
}
#endif

}  // namespace detail

inline const Info &info() { return detail::state().info; }
inline int mode() { return detail::state().mode; }
inline bool left_network() { return detail::state().left; }

// Take a fresh snapshot now (called when Settings > Thread opens / refreshes).
inline void update() {
  auto &s = detail::state();
#ifdef USE_OPENTHREAD
  auto *c = esphome::openthread::global_openthread_component;
  s.info.built = true;
  s.info.rcp_failed = c != nullptr && c->is_task_exited() && c->is_failed();
  s.info.stack_up = c != nullptr && c->is_lock_initialized() && !c->is_task_exited();
  if (s.info.stack_up) {
    Info next = s.info;
    if (detail::snapshot(next)) {
      next.snap_ok = true;
      next.snap_ms = millis();
#ifdef USE_OPENTHREAD_BORDER_ROUTER
      next.border_routing_active = c->is_border_routing_active();
#endif
      s.info = std::move(next);
    }
  }
  if (s.info.role != s.last_role) {
    s.last_role = s.info.role;
    s.role_since_ms = millis();
  }
#else
  (void) s;
#endif
}

#ifdef USE_SELECT
inline void bind_select(esphome::select::Select *sel) {
  auto &s = detail::state();
  if (sel == nullptr) return;
  if (!s.set_select) s.set_select = [sel](int i) { sel->make_call().set_index(i).perform(); };
  const auto idx = sel->active_index();
  if (idx.has_value()) {
    s.mode = static_cast<int>(*idx);
    s.mode_known = true;
  }
}

inline void on_select_changed(esphome::select::Select *sel) {
  bind_select(sel);
#ifdef USE_OPENTHREAD
  auto &s = detail::state();
  if (s.mode_known) detail::reconcile(s);
#endif
}

// Lightweight 1 s check from thread_router.yaml: keeps mode/stack reconciled without locking in steady state.
inline void reconcile_tick(esphome::select::Select *sel) {
  bind_select(sel);
#ifdef USE_OPENTHREAD
  auto &s = detail::state();
  s.info.built = true;
  auto *c = esphome::openthread::global_openthread_component;
  s.info.rcp_failed = c != nullptr && c->is_task_exited() && c->is_failed();
  s.info.stack_up = c != nullptr && c->is_lock_initialized() && !c->is_task_exited();
  if (s.mode_known) detail::reconcile(s);
#endif
}

inline void tick(esphome::select::Select *sel) { reconcile_tick(sel); }
#endif

// UI: pick a mode (select index). Saved by the select (restore_value), applied immediately via on_select_changed.
inline void request_mode(int m) {
  auto &s = detail::state();
  if (s.set_select) s.set_select(m);
  s.mode = m;
  s.mode_known = true;
#ifdef USE_OPENTHREAD
  detail::reconcile(s);
#endif
}

// Leave the network: stop Thread and erase its stored dataset. The YAML dataset brings it back on restart.
inline bool leave() {
#ifdef USE_OPENTHREAD
  using esphome::openthread::InstanceLock;
  auto *c = esphome::openthread::global_openthread_component;
  if (c == nullptr || !c->is_lock_initialized() || c->is_task_exited()) return false;
#ifdef USE_OPENTHREAD_BORDER_ROUTER
  c->set_border_routing(false);
#endif
  auto lock = InstanceLock::try_acquire(200);
  if (!lock) return false;
  otInstance *ot = lock.get_instance();
  otThreadSetEnabled(ot, false);
  otIp6SetEnabled(ot, false);
  const otError err = otInstanceErasePersistentInfo(ot);
  auto &s = detail::state();
  s.left = true;
  s.info.role = OT_DEVICE_ROLE_DISABLED;
  s.info.border_routing_active = false;
  ESP_LOGW(detail::TAG, "Left the Thread network (erase %s); rejoins from the configured dataset on restart",
           err == OT_ERROR_NONE ? "ok" : otThreadErrorToString(err));
  return err == OT_ERROR_NONE;
#else
  return false;
#endif
}

// Build the dynamic rows once at boot. kv_left / kv_right are the two details cards.
inline void init(lv_obj_t *nb_list, lv_obj_t *kv_left, lv_obj_t *kv_right, const Fonts &fonts) {
  auto &s = detail::state();
  if (s.ui_ready) return;
  s.fonts = fonts;
  s.nb_list = nb_list;
  lv_obj_set_flex_flow(nb_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(nb_list, 0, 0);

  auto header = [&](lv_obj_t *card, const char *text) {
    lv_obj_t *h = detail::make_label(card, fonts.caption, theme_palette::key(theme_palette::MUTED));
    lv_label_set_text(h, text);
    lv_obj_set_style_pad_bottom(h, 4, 0);
  };
  auto kv = [&](lv_obj_t *card, const char *key, int key_w) {
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, lv_pct(100), 31);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_clickable(row, false);
    lv_obj_t *k = detail::make_label(row, fonts.sub, theme_palette::key(theme_palette::MUTED));
    lv_label_set_text(k, key);
    lv_obj_align(k, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *v = detail::make_label(row, fonts.sub, theme_palette::key(theme_palette::INK));
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(v, lv_pct(100), 26);
    lv_obj_set_style_pad_left(v, key_w, 0);
    lv_obj_align(v, LV_ALIGN_LEFT_MID, 0, 0);
    lv_label_set_text(v, "--");
    return v;
  };
  for (lv_obj_t *card : {kv_left, kv_right}) {
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 0, 0);
  }
  static const char *const LEFT[detail::KV_LEFT] = {"Name",      "Channel", "PAN ID", "Ext. PAN ID",
                                                    "Mesh prefix", "Partition", "Leader", "Role",
                                                    "RLOC16",    "Ext. address", "Mesh-local"};
  header(kv_left, "Network");
  for (int i = 0; i < detail::KV_LEFT; i++) {
    if (i == 7) {
      lv_obj_t *gap = lv_obj_create(kv_left);
      lv_obj_remove_style_all(gap);
      lv_obj_set_size(gap, 1, 12);
      header(kv_left, "This panel");
    }
    s.kv_l[i] = kv(kv_left, LEFT[i], 150);
  }
  static const char *const RIGHT[detail::KV_RIGHT] = {"Firmware", "Hosted", "TX retries", "CCA errors", "Re-partitions"};
  header(kv_right, "Radio · ESP32-C6");
  for (int i = 0; i < detail::KV_RIGHT; i++) s.kv_r[i] = kv(kv_right, RIGHT[i], 130);
  s.ui_ready = true;
}

#ifndef USE_ESP32
// Sample data for the host preview (no radio there).
inline void demo() {
  auto &s = detail::state();
  Info &in = s.info;
  in.built = in.stack_up = in.snap_ok = true;
  in.role = 3;  // router
  in.name = "HomeMesh";
  in.channel = 15;
  in.pan_id = 0x1A2B;
  in.ext_pan_id = "3f1c5a7e22b09d20";
  in.mesh_prefix = "fd4e:7a21:c03b::/64";
  in.partition = 0x5E10A4C2;
  in.leader_rloc = 0x5400;
  in.rloc16 = 0x0C00;
  in.ext_addr = "8a2f6610be0341c7";
  in.ml_eid = "fd4e:7a21:c03b:0:5c1d:4e0f:e1b2:9a03";
  in.routers = 6;
  in.border_routers = 1;
  in.other_border_router = true;
  in.partition_changes = 1;
  in.nbrs = {{0x5400, false, true, true, -48, 2, true, true},   {0x2C00, false, true, true, -61, 5, false, false},
             {0x9800, false, true, true, -70, 1, false, false}, {0xE400, false, true, true, -83, 9, false, false},
             {0x0C01, true, false, false, -55, 12, false, false}};
  in.snap_ms = millis();
  s.mode = MODE_ROUTER;
  s.mode_known = true;
  s.last_role = 3;
  s.role_since_ms = millis() - (2 * 3600 + 14 * 60) * 1000U;
}
#endif

// Overview texts. chip_color is ui_success (attached), ui_accent_ink (border router) or ui_muted/ui_error.
struct Overview {
  std::string name, sub, chip, mode_hint, nb_sub, det_sub, radio_sub;
  enum Tone { OK, ACCENT, IDLE, BAD } tone{IDLE};
  bool mode_hint_warn{false};
};

inline Overview overview() {
  const auto &s = detail::state();
  const Info &in = s.info;
  Overview o;
  const bool attached = in.role >= 2;
  if (!in.built) {
    o.name = "Not in this build";
    o.sub = "Enable the thread package in guition-hub.yaml";
    o.chip = "Off";
  } else if (in.rcp_failed) {
    o.name = "Radio not ready";
    o.sub = "The C6 firmware has no Thread radio · reinstall it under Details";
    o.chip = "No radio";
    o.tone = Overview::BAD;
  } else if (!in.stack_up) {
    o.name = "Starting…";
    o.sub = "Waiting for the C6 radio";
    o.chip = "Starting";
  } else {
    o.name = in.name.empty() ? std::string("--") : in.name;
    if (s.left) {
      o.sub = "Left the network · restart the panel to rejoin";
      o.chip = "Left";
    } else if (s.mode == MODE_OFF) {
      o.sub = "Thread is off on this panel";
      o.chip = "Off";
    } else if (!attached) {
      o.sub = str_sprintf("Channel %u · looking for the network", (unsigned) in.channel);
      o.chip = in.role == 1 ? "Detached" : "Joining";
      o.tone = in.role == 1 ? Overview::BAD : Overview::IDLE;
    } else {
      std::string sub = str_sprintf("Channel %u", (unsigned) in.channel);
      if (in.routers > 0) sub += str_sprintf(" · %d router%s", in.routers, in.routers == 1 ? "" : "s");
      if (s.mode == MODE_BORDER) {
        sub += str_sprintf(" · %d border router%s", in.border_routers, in.border_routers == 1 ? "" : "s");
        sub += in.border_routing_active ? " · Wi-Fi backbone up" : " · waiting for Wi-Fi";
      } else {
        const int kids = detail::count_children(in);
        if (kids > 0) sub += str_sprintf(" · %d child device%s", kids, kids == 1 ? "" : "s");
      }
      o.sub = sub;
      o.chip = s.mode == MODE_BORDER ? "Border router" : detail::role_name(in.role);
      o.tone = s.mode == MODE_BORDER ? Overview::ACCENT : Overview::OK;
    }
  }
  if (s.left) {
    o.mode_hint = "Left network · mode changes take effect after restart";
    o.mode_hint_warn = true;
  } else if (s.mode == MODE_BORDER && in.other_border_router) {
    o.mode_hint = "Another border router is already on this network";
    o.mode_hint_warn = true;
  } else if (s.mode == MODE_BORDER) {
    o.mode_hint = "Routes Thread to your Wi-Fi network";
  } else if (s.mode == MODE_OFF) {
    o.mode_hint = "The C6 keeps Wi-Fi and Bluetooth";
  } else {
    o.mode_hint = "Your border router keeps the link to Wi-Fi";
  }

  const int nr = detail::count_routers(in), nc = detail::count_children(in);
  if (!in.snap_ok || in.nbrs.empty()) {
    o.nb_sub = attached ? "No neighbours heard yet" : "Not attached";
  } else {
    int best = -128;
    bool have_best = false;
    for (const auto &n : in.nbrs) {
      if (detail::valid_rssi(n.rssi)) {
        best = have_best ? std::max<int>(best, n.rssi) : n.rssi;
        have_best = true;
      }
    }
    o.nb_sub = str_sprintf("%d router%s", nr, nr == 1 ? "" : "s");
    if (nc > 0) o.nb_sub += str_sprintf(" · %d child device%s", nc, nc == 1 ? "" : "s");
    if (have_best) o.nb_sub += " · best " + detail::dbm(best);
  }
  o.det_sub = s.mode == MODE_BORDER && in.border_routing_active ? "Border routing on Wi-Fi · PAN ID, mesh prefix"
                                                                  : "Channel, PAN ID, mesh prefix, addresses";
  if (in.rcp_failed) o.radio_sub = "ESP32-C6 · no Thread radio · reinstall the firmware";
  else if (!in.built) o.radio_sub = "ESP32-C6 · Wi-Fi and Bluetooth only";
  else
    o.radio_sub = str_sprintf("ESP32-C6 · OpenThread RCP · %u TX error%s", (unsigned) in.tx_cca,
                              in.tx_cca == 1 ? "" : "s");
  return o;
}

// Neighbour list: a pool of reusable rows (a refresh never resets the scroll position).
inline std::string refresh_neighbours() {
  auto &s = detail::state();
  if (!s.ui_ready) return "";
  const Info &in = s.info;
  const size_t n = std::max<size_t>(in.nbrs.size(), 1);
  while (s.nb_rows.size() < n) {
    detail::Row r;
    r.obj = panel_label::box(s.nb_list);
    lv_obj_set_size(r.obj, lv_pct(100), 68);
    lv_obj_set_style_pad_left(r.obj, 12, 0);
    lv_obj_set_style_pad_right(r.obj, 12, 0);
    lv_obj_set_style_border_side(r.obj, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r.obj, 1, 0);
    lv_obj_set_style_border_color(r.obj, lv_color_hex(theme_palette::key(theme_palette::HAIRLINE)), 0);
    r.icon = detail::make_label(r.obj, s.fonts.icons, theme_palette::key(theme_palette::MUTED));
    lv_obj_align(r.icon, LV_ALIGN_LEFT_MID, 0, 0);
    r.title = detail::make_label(r.obj, s.fonts.title, theme_palette::key(theme_palette::INK));
    lv_obj_align(r.title, LV_ALIGN_LEFT_MID, 44, -12);
    r.sub = detail::make_label(r.obj, s.fonts.sub, theme_palette::key(theme_palette::MUTED));
    lv_label_set_long_mode(r.sub, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(r.sub, 440, 24);
    lv_obj_align(r.sub, LV_ALIGN_LEFT_MID, 44, 14);
    r.bars = detail::make_label(r.obj, s.fonts.icons, theme_palette::key(theme_palette::ACCENT_INK));
    lv_obj_align(r.bars, LV_ALIGN_RIGHT_MID, 0, 0);
    r.val = detail::make_label(r.obj, s.fonts.sub, theme_palette::key(theme_palette::MUTED));
    lv_obj_align(r.val, LV_ALIGN_RIGHT_MID, -40, 0);
    s.nb_rows.push_back(r);
  }
  for (size_t i = 0; i < s.nb_rows.size(); i++) lv_obj_set_hidden(s.nb_rows[i].obj, i >= n);

  if (in.nbrs.empty()) {
    auto &r = s.nb_rows[0];
    detail::set_text(r.icon, THR_ICON_INFO);
    detail::set_text(r.title, in.role >= 2 ? "No neighbours heard yet" : "Not attached to a Thread network");
    detail::set_text(r.sub, in.role >= 2 ? "Routers appear here within a minute" : "Neighbours show once the panel joins");
    detail::set_text(r.val, "");
    detail::set_text(r.bars, "");
  } else {
    for (size_t i = 0; i < in.nbrs.size(); i++) {
      const auto &nb = in.nbrs[i];
      auto &r = s.nb_rows[i];
      detail::set_text(r.icon, nb.leader ? THR_ICON_STAR : nb.child ? THR_ICON_CHILD : THR_ICON_ROUTER);
      detail::set_text_color(r.icon, theme_palette::key(nb.leader ? theme_palette::ACCENT_INK : theme_palette::MUTED));
      detail::set_text(r.title, str_sprintf("%s 0x%04X", nb.child ? "Child" : "Router", nb.rloc16));
      std::string sub;
      if (nb.child) {
        sub = nb.rx_on ? (nb.ftd ? "Router-capable end device" : "End device") : "Sleepy end device";
        sub += " · attached to this panel";
      } else {
        if (nb.leader) sub = "Leader · ";
        if (nb.border_router) sub += "Border router · ";
        sub += "seen " + detail::ago(nb.age_s);
        sub[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(sub[0])));
      }
      detail::set_text(r.sub, sub);
      detail::set_text(r.val, detail::dbm(nb.rssi));
      detail::set_text(r.bars, detail::sig_bars(nb.rssi));
    }
  }
  const int nr = detail::count_routers(in), nc = detail::count_children(in);
  std::string cap = str_sprintf("%d router%s in range", nr, nr == 1 ? "" : "s");
  if (nc > 0) cap += str_sprintf(" · %d child device%s", nc, nc == 1 ? "" : "s");
  if (in.snap_ok) {
    const uint32_t age = (millis() - in.snap_ms) / 1000;
    cap += age < 2 ? std::string(" · updated just now") : " · updated " + detail::ago(age);
  }
  return cap;
}

// Details rows. hosted_version is the C6's ESP-Hosted version from the co-processor update entity.
inline void refresh_details(const std::string &hosted_version) {
  auto &s = detail::state();
  if (!s.ui_ready) return;
  const Info &in = s.info;
  const bool have = in.built && in.snap_ok;
  auto v = [&](int i, const std::string &t) { detail::set_text(s.kv_l[i], have ? t : std::string("--")); };
  v(0, in.name);
  v(1, in.channel >= 11 && in.channel <= 26 ? str_sprintf("%u (%u MHz)", (unsigned) in.channel, 2405U + 5U * (in.channel - 11U))
                                            : std::string("--"));
  v(2, str_sprintf("0x%04X", in.pan_id));
  v(3, detail::short_hex(in.ext_pan_id));
  v(4, in.mesh_prefix);
  v(5, in.partition ? str_sprintf("0x%08X", (unsigned) in.partition) : std::string("--"));
  v(6, in.leader_rloc != 0xFFFF ? str_sprintf("Router 0x%04X", in.leader_rloc) : std::string("--"));
  v(7, std::string(detail::role_name(in.role)) + (in.role >= 2 ? " · " + detail::duration(detail::role_age_ms()) : ""));
  v(8, in.rloc16 != 0xFFFF ? str_sprintf("0x%04X", in.rloc16) : std::string("--"));
  v(9, detail::short_hex(in.ext_addr));
  {
    // First group … last two groups: enough to recognise it, and fits one line
    const std::string &a = in.ml_eid;
    const size_t first = a.find(':'), last = a.rfind(':');
    const size_t last2 = last == std::string::npos || last == 0 ? std::string::npos : a.rfind(':', last - 1);
    v(10, first != std::string::npos && last2 != std::string::npos && last2 > first
              ? a.substr(0, first) + ":…" + a.substr(last2) : a);
  }

  std::string fw = !in.built ? "Wi-Fi + BLE" : in.rcp_failed ? "No Thread radio" : "Thread RCP";
  detail::set_text(s.kv_r[0], fw);
  detail::set_text_color(s.kv_r[0], theme_palette::key(in.rcp_failed ? theme_palette::ERROR : theme_palette::INK));
  detail::set_text(s.kv_r[1], (hosted_version.empty() || hosted_version == "unknown" ? std::string("--") : hosted_version) + " · SDIO");
  detail::set_text(s.kv_r[2], have ? str_sprintf("%u", (unsigned) in.tx_retry) : std::string("--"));
  detail::set_text(s.kv_r[3], have ? str_sprintf("%u", (unsigned) in.tx_cca) : std::string("--"));
  detail::set_text(s.kv_r[4], have ? str_sprintf("%u", (unsigned) in.partition_changes) : std::string("--"));
}

}  // namespace thread_panel

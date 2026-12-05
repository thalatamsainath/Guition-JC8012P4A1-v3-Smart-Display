# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Generate esphome/packages/page_2_homelab.yaml (layout "B · Health tiles").

Usage: python3 tools/ui/gen_homelab.py esphome/packages

Layout (content area 1224 x 682 at screen 28,90):
  * Status banner: one-line summary plus a dot per service (Proxmox, Kubernetes, NAS, DNS, Internet).
  * Six equal tiles (400 x 282/284, 12 px gaps):
      Proxmox totals | Rack power (24 h bars) | Synology NAS (volumes, last snapshot, power)
      Kubernetes checklist (nodes, pods, Longhorn, backups, alerts) | AdGuard Home (2 x 2) | Network
Data: the companion's /api/homelab (pve_load / pve_apply in homelab.yaml) plus HA plug power entities.
"""
from _common import generated, ind, write_files

MI = "font_material_icons"
TILE_W, GAP = 400, 12
COL_X = [0, TILE_W + GAP, 2 * (TILE_W + GAP)]
ROW1_Y, ROW1_H = 102, 282
ROW2_Y, ROW2_H = 398, 284
N_BARS = 24
SERVICES = [("pve", "Proxmox"), ("k8s", "Kubernetes"), ("nas", "NAS"), ("dns", "DNS"), ("net", "Internet")]

PLAIN = "bg_opa: TRANSP\nborder_width: 0\npad_all: 0\nclickable: false\nscrollable: false"


def card(x, y, h, body):
    return f"""\
- obj:
    styles: style_material_card
    x: {x}
    y: {y}
    width: {TILE_W}
    height: {h}
    radius: 32
    pad_top: 22
    pad_bottom: 20
    pad_left: 24
    pad_right: 24
    scrollable: false
    widgets:
{ind(body, 6)}"""


def header(icon, key, title, sub_id, sub):
    """Icon badge + title + one caption line (with an optional status dot before it)."""
    return f"""\
- obj:
    id: hl_{key}_badge
    width: 46
    height: 46
    radius: 23
    bg_color: ${{ui_inset}}
    bg_opa: COVER
    border_width: 0
    clickable: false
    scrollable: false
    widgets:
      - label: {{ id: hl_{key}_icon, text: "\\u{icon}", text_font: {MI}, text_color: "${{ui_muted}}", align: CENTER }}
- obj:
    x: 58
    y: -1
    width: 290
    height: SIZE_CONTENT
{ind(PLAIN, 4)}
    layout:
      type: FLEX
      flex_flow: COLUMN
      pad_row: 0
    widgets:
      - label: {{ text: "{title}", text_font: font_md }}
      - label: {{ id: {sub_id}, text: "{sub}", text_font: font_caption, text_color: "${{ui_muted}}", width: 290, long_mode: DOT }}
"""


def stat(x, y, value_id, caption, caption_id=None, value_font="font_lg", icon=None, icon_color=None):
    cap_id = f"id: {caption_id}, " if caption_id else ""
    icon_w = f"""\
      - label: {{ text: "\\u{icon}", text_font: {MI}, text_color: "${{{icon_color}}}" }}
""" if icon else ""
    return f"""\
- obj:
    x: {x}
    y: {y}
    width: SIZE_CONTENT
    height: SIZE_CONTENT
{ind(PLAIN, 4)}
    layout:
      type: FLEX
      flex_flow: COLUMN
      pad_row: 0
    widgets:
      - obj:
          width: SIZE_CONTENT
          height: SIZE_CONTENT
{ind(PLAIN, 10)}
          layout:
            type: FLEX
            flex_flow: ROW
            flex_align_cross: CENTER
            pad_column: 2
          widgets:
{ind(icon_w, 6)}            - label: {{ id: {value_id}, text: "--", text_font: {value_font} }}
      - label: {{ {cap_id}text: "{caption}", text_font: font_caption, text_color: "${{ui_muted}}" }}
"""


def pill(btn_id, icon, label_id, text, action):
    return f"""\
- button:
    id: {btn_id}
    align: BOTTOM_RIGHT
    width: SIZE_CONTENT
    height: 44
    radius: 22
    pad_left: 16
    pad_right: 18
    bg_color: ${{ui_inset}}
    bg_opa: COVER
    shadow_width: 0
    pressed: {{ bg_color: "${{ui_pressed}}" }}
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_cross: CENTER
      flex_align_track: CENTER
      pad_column: 6
    on_click:
{ind(action, 6)}
    widgets:
      - label: {{ id: {label_id}_icon, text: "\\u{icon}", text_font: font_icons_sm, text_color: "${{ui_ink}}" }}
      - label: {{ id: {label_id}, text: "{text}", text_font: font_btn, text_color: "${{ui_ink}}" }}
"""


# ---------------- Banner ----------------
def banner_dot(key, name):
    return f"""\
- obj:
    width: SIZE_CONTENT
    height: SIZE_CONTENT
{ind(PLAIN, 4)}
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_cross: CENTER
      pad_column: 6
    widgets:
      - obj: {{ id: hl_dot_{key}, width: 10, height: 10, radius: 5, bg_color: "${{ui_track}}", bg_opa: COVER, border_width: 0, clickable: false, scrollable: false }}
      - label: {{ text: "{name}", text_font: font_caption, text_color: "${{ui_muted}}" }}
"""


banner = f"""\
- obj:
    styles: style_material_card
    x: 0
    y: 0
    width: 1224
    height: 88
    radius: 32
    pad_left: 18
    pad_right: 24
    pad_top: 0
    pad_bottom: 0
    scrollable: false
    widgets:
      - obj:
          id: hl_banner_badge
          align: LEFT_MID
          width: 52
          height: 52
          radius: 26
          bg_color: ${{ui_inset}}
          bg_opa: COVER
          border_width: 0
          clickable: false
          scrollable: false
          widgets:
            - label: {{ id: hl_banner_icon, text: "\\uE5CA", text_font: {MI}, text_color: "${{ui_muted}}", align: CENTER }}
      - obj:
          x: 66
          align: LEFT_MID
          width: 640
          height: SIZE_CONTENT
{ind(PLAIN, 10)}
          layout:
            type: FLEX
            flex_flow: COLUMN
            pad_row: 0
          widgets:
            - label: {{ id: hl_banner_title, text: "Connecting...", text_font: font_md, width: 640, long_mode: DOT }}
            - label: {{ id: hl_banner_sub, text: "Waiting for the companion", text_font: font_caption, text_color: "${{ui_muted}}", width: 640, long_mode: DOT }}
      - obj:
          align: RIGHT_MID
          width: SIZE_CONTENT
          height: SIZE_CONTENT
{ind(PLAIN, 10)}
          layout:
            type: FLEX
            flex_flow: ROW
            flex_align_cross: CENTER
            pad_column: 18
          widgets:
{"".join(ind(banner_dot(k, n), 12) for k, n in SERVICES)}"""

# ---------------- Tiles ----------------
pve_tile = card(COL_X[0], ROW1_Y, ROW1_H, header("E875", "pve", "Proxmox", "hl_pve_sub", "--") + f"""\
- obj:
    x: 0
    y: 64
    width: SIZE_CONTENT
    height: SIZE_CONTENT
{ind(PLAIN, 4)}
    layout:
      type: FLEX
      flex_flow: ROW
      pad_column: 30
    widgets:
{ind(stat(0, 0, "hl_pve_cpu", "CPU", value_font="font_xl"), 6)}{ind(stat(0, 0, "hl_pve_ram", "RAM", caption_id="hl_pve_ram_cap", value_font="font_xl"), 6)}\
- label: {{ id: hl_pve_foot, text: "--", text_font: font_caption, text_color: "${{ui_muted}}", align: BOTTOM_LEFT, y: -6, width: 352, long_mode: DOT }}
""")

bars = "".join(
    f'      - obj: {{ id: hl_pw_bar_{i}, width: 11, height: 4, radius: 3, bg_color: "${{ui_sage_deep}}", bg_opa: COVER, border_width: 0, clickable: false, scrollable: false }}\n'
    for i in range(N_BARS))
power_tile = card(COL_X[1], ROW1_Y, ROW1_H, header("EA0B", "pw", "Rack power", "hl_pw_sub", "Last 24 h") + f"""\
- label: {{ id: hl_rack_w, text: "--", text_font: font_lg, align: TOP_RIGHT, y: 2 }}
- obj:
    x: 0
    y: 70
    width: 352
    height: 124
{ind(PLAIN, 4)}
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_main: SPACE_BETWEEN
      flex_align_cross: END
      flex_align_track: END
      pad_column: 0
    widgets:
{bars}- label: {{ id: hl_pw_t0, text: "", text_font: font_caption, text_color: "${{ui_muted}}", x: 0, y: 202 }}
- label: {{ id: hl_pw_t1, text: "", text_font: font_caption, text_color: "${{ui_muted}}", align: TOP_MID, y: 202 }}
- label: {{ id: hl_pw_now, text: "now", text_font: font_caption, text_color: "${{ui_muted}}", align: TOP_RIGHT, y: 202 }}
""")


def volume(n, y):
    return f"""\
- label: {{ text: "Volume {n}", text_font: font_sm, x: 0, y: {y} }}
- label: {{ id: hl_vol{n}_val, text: "--", text_font: font_caption, text_color: "${{ui_muted}}", align: TOP_RIGHT, y: {y + 2} }}
- bar:
    id: hl_vol{n}_bar
    x: 0
    y: {y + 28}
    width: 352
    height: 12
    min_value: 0
    max_value: 1000
    value: 0
    radius: 6
    bg_color: ${{ui_track}}
    bg_opa: COVER
    indicator:
      bg_color: ${{ui_sage_deep}}
      radius: 6
"""


nas_tile = card(COL_X[2], ROW1_Y, ROW1_H, header("E1DB", "nas", "Synology NAS", "hl_nas_sub", "--")
                + volume(2, 64) + volume(1, 120) + f"""\
- obj:
    align: BOTTOM_LEFT
    y: -12
    width: SIZE_CONTENT
    height: SIZE_CONTENT
{ind(PLAIN, 4)}
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_cross: CENTER
      pad_column: 4
    widgets:
      - label: {{ text: "\\uE889", text_font: font_icons_sm, text_color: "${{ui_muted}}" }}
      - label: {{ id: hl_nas_snap, text: "No snapshot yet", text_font: font_caption, text_color: "${{ui_muted}}" }}
""" + pill("nas_power_btn", "E8AC", "nas_power_lbl", "Shut down", "- script.execute: nas_power_pressed"))

K8S_ROWS = ["Nodes", "Pods", "Longhorn", "Backups", "Alerts"]


def k8s_row(i, name):
    border = (f"border_width: 1\n    border_side: TOP\n    border_color: ${{ui_hairline}}" if i else "border_width: 0")
    return f"""\
- obj:
    x: 0
    y: {61 + 34 * i}
    width: 352
    height: 34
    bg_opa: TRANSP
    {border}
    pad_all: 0
    clickable: false
    scrollable: false
    widgets:
      - obj: {{ id: hl_k8s_d{i}, align: LEFT_MID, width: 10, height: 10, radius: 5, bg_color: "${{ui_muted}}", bg_opa: COVER, border_width: 0, clickable: false, scrollable: false }}
      - label: {{ text: "{name}", text_font: font_sm, align: LEFT_MID, x: 20 }}
      - label: {{ id: hl_k8s_v{i}, text: "--", text_font: font_caption, text_color: "${{ui_muted}}", align: RIGHT_MID }}
"""


k8s_tile = card(COL_X[0], ROW2_Y, ROW2_H, header("E9F4", "k8s", "Kubernetes", "hl_k8s_sub", "Talos  ·  Longhorn")
                + "".join(k8s_row(i, n) for i, n in enumerate(K8S_ROWS)))

adg_tile = card(COL_X[1], ROW2_Y, ROW2_H, header("E9E0", "adg", "AdGuard Home", "hl_adg_sub", "--")
                + stat(0, 64, "hl_adg_q", "queries today")
                + stat(176, 64, "hl_adg_pct", "--", caption_id="hl_adg_blk")
                + stat(0, 138, "hl_adg_ms", "avg processing")
                + pill("adg_pause_btn", "E034", "adg_pause_lbl", "Pause 15 min",
                       "- script.execute: adg_toggle_pressed"))

net_tile = card(COL_X[2], ROW2_Y, ROW2_H, header("E328", "net", "Network", "hl_net_sub", "--")
                + stat(0, 64, "hl_net_up", "uptime")
                + stat(176, 64, "hl_net_gw", "gateway", caption_id="hl_net_gw_cap")
                + stat(0, 138, "hl_net_down", "Mbps down", icon="E5DB", icon_color="ui_sage_deep")
                + stat(176, 138, "hl_net_upl", "Mbps up", icon="E5D8", icon_color="ui_accent_ink"))

page = f"""\
# Homelab: status banner + six health tiles. Filled by pve_apply (packages/homelab.yaml) from the companion's
# /api/homelab, plus the rack / NAS plug power entities from Home Assistant.
id: tile_homelab
row: 0
column: 2
bg_opa: TRANSP
pad_top: 90
pad_left: 28
pad_right: 28
pad_bottom: 28
scrollable: false
widgets:
{ind(banner, 2)}{ind(pve_tile, 2)}{ind(power_tile, 2)}{ind(nas_tile, 2)}{ind(k8s_tile, 2)}{ind(adg_tile, 2)}{ind(net_tile, 2)}"""

if __name__ == "__main__":
    write_files({"page_2_homelab.yaml": generated(__file__, page)})

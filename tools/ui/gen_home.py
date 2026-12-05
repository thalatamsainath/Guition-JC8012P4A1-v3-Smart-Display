# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Generate esphome/packages/page_1_home.yaml and home_entities.yaml.

Usage: python3 tools/ui/gen_home.py esphome/packages

Layout (content area 1224 x 682 at screen 28,90):
  * 4 status chips: front door, indoor air, robot vacuum, lights on / all off.
  * Room cards. Every device button is 169 x 106 and each card is exactly as wide as its buttons,
    so the rows pack with no gaps: Living room | Guest room / Master Bedroom | Kitchen /
    Bathroom | Shower | Energy (7-day bar chart).
  * Right column: combi boiler (hallway thermostat) and the Rooms temperature list.
Entity IDs live in the substitutions at the top of guition-hub.yaml.
"""
from _common import generated, id_array, ind, round_btn, write_files

BTN_W, BTN_H, BTN_GAP, CARD_PAD = 169, 106, 10, 18
MI, MS = "font_material_icons", "font_ms_tile"   # classic Material Icons / Material Symbols (lamp, TV)

# index: (icon, font, kind). kind: dim = dimmable light (long press opens the light popover),
# switch = on/off light switch, script = stateless script button.
DEVICES = {
    1: ("F02A", MI, "dim"),      # Living room lights (Z2M group)
    2: ("F02A", MI, "dim"),      # Guest room ceiling (placeholder entity until it joins HA)
    3: ("E21E", MS, "dim"),      # Guest room lamp
    4: ("F02A", MI, "dim"),      # Master Bedroom ceiling
    5: ("E21E", MS, "dim"),      # Master Bedroom lamp
    6: ("E830", MS, "dim"),      # Master Bedroom TV backlight
    7: ("F02A", MI, "dim"),      # Kitchen lights (Z2M group)
    8: ("EA41", MI, "switch"),   # Bathroom light
    9: ("F061", MI, "switch"),   # Shower light
    10: ("EB3B", MI, "script"),  # Air con
}
DIMMABLE = [i for i, d in DEVICES.items() if d[2] == "dim"]
STATEFUL = [i for i, d in DEVICES.items() if d[2] != "script"]
SWITCHES = [i for i, d in DEVICES.items() if d[2] == "switch"]
N_DIM = len(DIMMABLE)
assert DIMMABLE == list(range(1, N_DIM + 1)), "dimmable lights must be numbered first (light popover indexes them)"


def card_w(n):
    return n * BTN_W + (n - 1) * BTN_GAP + 2 * CARD_PAD


# Room cards: (key, title, x, y, height, device indexes, presence id or None)
ROOMS = [
    ("living", "Living room", 0, 106, 183, [1, 10], "living"),
    ("guest", "Guest room", card_w(2) + 14, 106, 183, [2, 3], None),
    ("master", "Master Bedroom", 0, 303, 182, [4, 5, 6], "bed"),
    ("kitchen", "Kitchen", card_w(3) + 14, 303, 182, [7], None),
    ("bath", "Bathroom", 0, 499, 183, [8], None),
    ("shower", "Shower", card_w(1) + 14, 499, 183, [9], None),
]
LEFT_W = card_w(2) * 2 + 14                      # 784: every row of cards adds up to this
assert card_w(3) + 14 + card_w(1) == LEFT_W
ENERGY_X = 2 * (card_w(1) + 14)
ENERGY_W = LEFT_W - ENERGY_X
RIGHT_X, RIGHT_W = LEFT_W + 28, 1224 - LEFT_W - 28

# Rooms list rows: (index, title, has humidity). temp_N / rad_N substitutions follow this numbering.
TEMP_ROWS = [(1, "Living room", True), (2, "Kitchen", True), (3, "Master Bedroom", True),
             (4, "Guest room", True), (5, "Bathroom", False)]


def device_button(i):
    icon, font, kind = DEVICES[i]
    if kind == "dim":
        actions = f"""\
    on_short_click:
      - homeassistant.action:
          action: homeassistant.toggle
          data:
            entity_id: ${{light_{i}_entity}}
    on_long_press:
      - script.execute:
          id: open_light_ctrl
          idx: {i}"""
    elif kind == "switch":
        actions = f"""\
    on_click:
      - homeassistant.action:
          action: homeassistant.toggle
          data:
            entity_id: ${{light_{i}_entity}}"""
    else:
        actions = f"""\
    on_click:
      - homeassistant.action:
          action: script.turn_on
          data:
            entity_id: ${{light_{i}_entity}}"""
    state = "Tap to run" if kind == "script" else "Off"
    state_id = "" if kind == "script" else f"                id: lbl_light_{i}_state\n"
    return f"""\
- button:
    id: btn_light_{i}
    width: {BTN_W}
    height: {BTN_H}
    radius: 26
    bg_color: ${{ui_inset}}
    bg_opa: COVER
    border_width: 0
    shadow_width: 0
    pad_left: 12
    pad_right: 10
    pressed:
      bg_color: ${{ui_pressed}}
    checked:
      bg_color: ${{ui_peach_soft}}
{actions}
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_cross: CENTER
      flex_align_track: CENTER
      pad_column: 12
    widgets:
      - obj:
          id: icon_bg_light_{i}
          width: 44
          height: 44
          radius: 22
          bg_color: ${{ui_card}}
          bg_opa: COVER
          border_width: 0
          clickable: false
          scrollable: false
          widgets:
            - label:
                id: icon_light_{i}
                text: "\\u{icon}"
                text_font: {font}
                text_color: ${{ui_muted}}
                align: CENTER
      - obj:
          width: {BTN_W - 12 - 10 - 44 - 12}
          height: SIZE_CONTENT
          bg_opa: TRANSP
          border_width: 0
          pad_all: 0
          clickable: false
          scrollable: false
          layout:
            type: FLEX
            flex_flow: COLUMN
            pad_row: 0
          widgets:
            - label:
                text: "${{light_{i}_name}}"
                text_font: font_btn
                width: 100%
                height: 26
                long_mode: DOT
            - label:
{state_id}                text: "{state}"
                text_font: font_caption
                text_color: ${{ui_muted}}
"""


def presence(pid):
    return f"""\
- obj:
    align: TOP_RIGHT
    y: 6
    width: SIZE_CONTENT
    height: SIZE_CONTENT
    bg_opa: TRANSP
    border_width: 0
    pad_all: 0
    pad_right: 4
    clickable: false
    scrollable: false
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_cross: CENTER
      pad_column: 4
    widgets:
      - label: {{ text: "\\uE51E", text_font: font_icons_sm, text_color: "${{ui_muted}}" }}
      - label: {{ id: pres_{pid}_lbl, text: "--", text_font: font_caption, text_color: "${{ui_muted}}" }}
"""


def room_card(key, title, x, y, h, devs, pres):
    w = card_w(len(devs))
    buttons = "".join(ind(device_button(i), 8) for i in devs)
    pres_block = ind(presence(pres), 4) if pres else ""
    return f"""\
- obj:
    styles: style_material_card
    x: {x}
    y: {y}
    width: {w}
    height: {h}
    pad_top: 14
    pad_bottom: {CARD_PAD}
    pad_left: {CARD_PAD}
    pad_right: {CARD_PAD}
    scrollable: false
    widgets:
    - label:
        text: "{title}"
        text_font: font_md
        x: 6
        y: 2
{pres_block}    - obj:
        align: BOTTOM_LEFT
        width: SIZE_CONTENT
        height: {BTN_H}
        bg_opa: TRANSP
        border_width: 0
        pad_all: 0
        scrollable: false
        layout:
          type: FLEX
          flex_flow: ROW
          pad_column: {BTN_GAP}
        widgets:
{buttons}"""


def chip(cid, icon, caption, value, button=None):
    btn = ind(button, 6) if button else ""
    return f"""\
- obj:
    styles: style_material_card
    width: 295
    height: 88
    radius: 32
    pad_left: 16
    pad_right: 21
    scrollable: false
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_cross: CENTER
      flex_align_track: CENTER
      pad_column: 12
    widgets:
      - obj:
          id: chip_{cid}_icon_bg
          width: 46
          height: 46
          radius: 23
          bg_color: ${{ui_inset}}
          bg_opa: COVER
          border_width: 0
          clickable: false
          scrollable: false
          widgets:
            - label:
                id: chip_{cid}_icon
                text: "\\u{icon}"
                text_font: {MI}
                text_color: ${{ui_muted}}
                align: CENTER
      - obj:
          flex_grow: 1
          height: SIZE_CONTENT
          bg_opa: TRANSP
          border_width: 0
          pad_all: 0
          clickable: false
          scrollable: false
          layout:
            type: FLEX
            flex_flow: COLUMN
            pad_row: 2
          widgets:
            - label:
                id: chip_{cid}_cap
                text: "{caption}"
                text_font: font_caption
                text_color: ${{ui_muted}}
                width: 100%
                long_mode: DOT
            - label:
                id: chip_{cid}_val
                text: "{value}"
                text_font: font_md
                width: 100%
                long_mode: DOT
{btn}"""


vacuum_btn = round_btn("vacuum_btn", 46, "E037", MI, "ui_inset", """\
- if:
    condition:
      lambda: 'return id(ha_vacuum_state).state == "cleaning";'
    then:
      - homeassistant.action:
          action: vacuum.return_to_base
          data:
            entity_id: ${vacuum_entity}
    else:
      - homeassistant.action:
          action: vacuum.start
          data:
            entity_id: ${vacuum_entity}""", label_id="vacuum_btn_icon")

ALL_LIGHTS = ", ".join(f"${{light_{i}_entity}}" for i in DIMMABLE)
ALL_SWITCHES = ", ".join(f"${{light_{i}_entity}}" for i in SWITCHES)
lights_off_btn = round_btn("lights_off_btn", 46, "E8AC", MI, "ui_inset", f"""\
- homeassistant.action:
    action: light.turn_off
    data:
      entity_id: "{ALL_LIGHTS}"
- homeassistant.action:
    action: switch.turn_off
    data:
      entity_id: "{ALL_SWITCHES}\"""")


def heat_step(delta):
    return f"""\
- script.execute:
    id: nudge_heat_target
    delta: {delta}"""


heat_power = """\
- homeassistant.action:
    action: climate.set_hvac_mode
    data:
      entity_id: ${thermostat_entity}
      hvac_mode: !lambda 'return id(ha_thermo_mode).state == "off" ? std::string("heat") : std::string("off");'"""


def temp_row(n, title, has_hum, first):
    sep = "" if first else """\
- obj: { width: 100%, height: 1, bg_color: "${ui_hairline}", bg_opa: COVER, border_width: 0, pad_all: 0, clickable: false, scrollable: false }
"""
    hum = f"""\
      - obj:
          width: 70
          height: SIZE_CONTENT
          bg_opa: TRANSP
          border_width: 0
          pad_all: 0
          clickable: false
          scrollable: false
          layout:
            type: FLEX
            flex_flow: ROW
            flex_align_main: START
            flex_align_cross: CENTER
            pad_column: 2
          widgets:
            - label: {{ text: "\\uE798", text_font: font_icons_sm, text_color: "${{ui_muted}}" }}
            - label: {{ id: hum_row_{n}, text: "--", text_font: font_caption, text_color: "${{ui_muted}}" }}
""" if has_hum else """\
      - obj: { width: 70, height: 1, bg_opa: TRANSP, border_width: 0, clickable: false }
"""
    return sep + f"""\
- obj:
    width: 100%
    height: 40
    flex_grow: 1
    bg_opa: TRANSP
    border_width: 0
    pad_all: 0
    clickable: false
    scrollable: false
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_cross: CENTER
      flex_align_track: CENTER
      pad_column: 0
    widgets:
      - label: {{ text: "{title}", text_font: font_sm, flex_grow: 1, long_mode: DOT }}
{hum}      - label: {{ id: temp_row_{n}, text: "--.-°", text_font: font_md, width: 84, text_align: RIGHT }}
      - label: {{ id: rad_flame_{n}, text: "\\uEF55", text_font: font_icons_sm, text_color: "${{ui_accent_ink}}", width: 30, text_align: RIGHT, opa: TRANSP }}
"""


def energy_col(d):
    return f"""\
- obj:
    flex_grow: 1
    height: 100%
    bg_opa: TRANSP
    border_width: 0
    pad_all: 0
    clickable: false
    scrollable: false
    layout:
      type: FLEX
      flex_flow: COLUMN
      flex_align_main: END
      flex_align_cross: CENTER
      flex_align_track: CENTER
      pad_row: 4
    widgets:
      - label: {{ id: energy_v_{d}, text: "", text_font: font_caption, text_color: "${{ui_muted}}" }}
      - obj: {{ id: energy_bar_{d}, width: 100%, height: 4, radius: 8, bg_color: "${{ui_sage_deep}}", bg_opa: COVER, border_width: 0, clickable: false, scrollable: false }}
      - label: {{ id: energy_d_{d}, text: "--", text_font: font_caption, text_color: "${{ui_muted}}" }}
"""


page = f"""\
# Home: status chips, room cards with device buttons, 7-day energy, combi boiler and room temperatures.
# Entities are set in the substitutions at the top of guition-hub.yaml and wired in home_entities.yaml.
id: tile_home
row: 0
column: 1
bg_opa: TRANSP
pad_top: 90
pad_left: 28
pad_right: 28
pad_bottom: 28
widgets:
  # ---------- Status chips ----------
  - obj:
      x: 0
      y: 0
      width: 1224
      height: 88
      bg_opa: TRANSP
      border_width: 0
      pad_all: 0
      scrollable: false
      layout:
        type: FLEX
        flex_flow: ROW
        flex_align_main: SPACE_BETWEEN
      widgets:
{ind(chip("door", "EFFD", "Front door", "--"), 8)}
{ind(chip("air", "EFD8", "Indoor air", "--"), 8)}
{ind(chip("vac", "F0FF", "Vacuum", "--", vacuum_btn), 8)}
{ind(chip("lights", "E0F0", "Lights", "--", lights_off_btn), 8)}
  # ---------- Rooms ----------
{"".join(ind(room_card(*r), 2) for r in ROOMS)}
  # ---------- Energy: daily kWh for the last 7 days (sensor.guition_energy_week, homeassistant/guition_energy.yaml) ----------
  - obj:
      styles: style_material_card
      x: {ENERGY_X}
      y: 499
      width: {ENERGY_W}
      height: 183
      pad_top: 14
      pad_bottom: 16
      pad_left: 24
      pad_right: 24
      scrollable: false
      widgets:
        - label: {{ text: "Energy", text_font: font_md, x: 0, y: 2 }}
        - label: {{ id: energy_total_lbl, text: "7 days", text_font: font_caption, text_color: "${{ui_muted}}", align: TOP_RIGHT, y: 8 }}
        - obj:
            align: BOTTOM_MID
            width: 100%
            height: 108
            bg_opa: TRANSP
            border_width: 0
            pad_all: 0
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_cross: END
              pad_column: 8
            widgets:
{"".join(ind(energy_col(d), 14) for d in range(7))}
  # ---------- Combi boiler (hallway thermostat) ----------
  - obj:
      styles: style_material_card
      x: {RIGHT_X}
      y: 106
      width: {RIGHT_W}
      height: 222
      pad_top: 22
      pad_bottom: 22
      pad_left: 28
      pad_right: 22
      scrollable: false
      widgets:
        - obj:
            align: TOP_LEFT
            width: 250
            height: SIZE_CONTENT
            bg_opa: TRANSP
            border_width: 0
            pad_all: 0
            clickable: false
            scrollable: false
            layout:
              type: FLEX
              flex_flow: COLUMN
              pad_row: 0
            widgets:
              - label: {{ text: "Heating  ·  Combi boiler", text_font: font_caption, text_color: "${{ui_muted}}" }}
              - label: {{ id: heat_current, text: "--.-°", text_font: font_xl }}
              - obj:
                  width: 100%
                  height: SIZE_CONTENT
                  bg_opa: TRANSP
                  border_width: 0
                  pad_all: 0
                  clickable: false
                  scrollable: false
                  layout:
                    type: FLEX
                    flex_flow: ROW
                    flex_align_cross: CENTER
                    pad_column: 3
                  widgets:
                    - label: {{ id: heat_flame, text: "\\uEF55", text_font: font_icons_sm, text_color: "${{ui_accent_ink}}", hidden: true }}
                    - label: {{ id: heat_meta, text: "Off", text_font: font_caption, text_color: "${{ui_muted}}" }}
        - obj:
            align: TOP_RIGHT
            width: SIZE_CONTENT
            height: SIZE_CONTENT
            bg_opa: TRANSP
            border_width: 0
            pad_all: 0
            scrollable: false
            widgets:
{ind(round_btn("heat_power_btn", 56, "E8AC", MI, "ui_inset", heat_power), 14)}
        - label: {{ text: "Target", text_font: font_caption, text_color: "${{ui_muted}}", align: BOTTOM_LEFT, y: -22 }}
        - obj:
            align: BOTTOM_RIGHT
            width: SIZE_CONTENT
            height: 64
            radius: 32
            bg_color: ${{ui_inset}}
            bg_opa: COVER
            border_width: 0
            pad_all: 6
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_main: CENTER
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 6
            widgets:
{ind(round_btn("heat_minus_btn", 52, "E15B", MI, "ui_card", heat_step(-0.5)), 14)}
              - label: {{ id: heat_target_lbl, text: "--", text_font: font_lg, width: 92, text_align: CENTER }}
{ind(round_btn("heat_plus_btn", 52, "E145", MI, "ui_card", heat_step(0.5)), 14)}
  # ---------- Rooms list ----------
  - obj:
      styles: style_material_card
      x: {RIGHT_X}
      y: 342
      width: {RIGHT_W}
      height: 340
      radius: 32
      pad_top: 20
      pad_bottom: 12
      pad_left: 24
      pad_right: 24
      clickable: true
      scrollable: false
      on_long_press:
        - script.execute: open_rad_ctrl
      layout:
        type: FLEX
        flex_flow: COLUMN
        pad_row: 0
      widgets:
        - obj:
            width: 100%
            height: SIZE_CONTENT
            bg_opa: TRANSP
            border_width: 0
            pad_all: 0
            pad_bottom: 6
            clickable: false
            scrollable: false
            widgets:
              - label: {{ text: "Rooms", text_font: font_caption, text_color: "${{ui_muted}}" }}
              - label: {{ text: "Hold to set radiators", text_font: font_caption, text_color: "${{ui_muted}}", align: TOP_RIGHT }}
{"".join(ind(temp_row(n, t, h, k == 0), 8) for k, (n, t, h) in enumerate(TEMP_ROWS))}"""

# ---------------- Entity wiring ----------------
def light_bs(i):
    return f"""\
  - platform: homeassistant
    id: ha_light_{i}_state
    entity_id: ${{light_{i}_entity}}
    trigger_on_initial_state: true
    on_state:
      - script.execute: {{ id: light_tile_sync, index: {i} }}
"""


def light_attrs_sensors(i):
    return f"""\
  - platform: homeassistant
    id: ha_light_{i}_bri
    entity_id: ${{light_{i}_entity}}
    attribute: brightness
    internal: true
    on_value:
      - script.execute: {{ id: light_tile_sync, index: {i} }}
  - platform: homeassistant
    id: ha_light_{i}_ct
    entity_id: ${{light_{i}_entity}}
    attribute: color_temp_kelvin
    internal: true
    on_value:
      - lambda: 'if (id(light_ctrl_open) && id(light_ctrl_idx) == {i}) id(light_ctrl_sync).execute();'
"""


def light_modes_sensor(i):
    return f"""\
  - platform: homeassistant
    id: ha_light_{i}_modes
    entity_id: ${{light_{i}_entity}}
    attribute: supported_color_modes
    internal: true
    on_value:
      - lambda: 'if (id(light_ctrl_open) && id(light_ctrl_idx) == {i}) id(light_ctrl_sync).execute();'
"""


topbar = """\
      - lvgl.label.update:
          id: topbar_temp
          text: !lambda 'return std::isnan(x) ? std::string("--") : str_sprintf("%.1f°", x);'
"""


def temp_sensor(n, extra=""):
    return f"""\
  - platform: homeassistant
    id: ha_temp_{n}
    entity_id: ${{temp_{n}_entity}}
    on_value:
      - lvgl.label.update:
          id: temp_row_{n}
          text: !lambda 'return std::isnan(x) ? std::string("--.-°") : str_sprintf("%.1f°", x);'
      - lambda: 'if (id(rad_ctrl_open)) id(rad_ctrl_sync).execute();'
{extra}"""


def hum_sensor(n):
    return f"""\
  - platform: homeassistant
    id: ha_hum_{n}
    entity_id: ${{hum_{n}_entity}}
    internal: true
    on_value:
      - lvgl.label.update:
          id: hum_row_{n}
          text: !lambda 'return std::isnan(x) ? std::string("--") : str_sprintf("%.0f%%", x);'
"""


def rad_sensor(n):
    return f"""\
  - platform: homeassistant
    id: ha_rad_{n}_action
    entity_id: ${{rad_{n}_entity}}
    attribute: hvac_action
    internal: true
    on_value:
      - lambda: |-
          lv_obj_set_style_opa(id(rad_flame_{n}), x == "heating" ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
          if (id(rad_ctrl_open)) id(rad_ctrl_sync).execute();

  - platform: homeassistant
    id: ha_rad_{n}_mode
    entity_id: ${{rad_{n}_entity}}
    internal: true
    on_value:
      - lambda: 'if (id(rad_ctrl_open)) id(rad_ctrl_sync).execute();'
"""


def rad_target_sensor(n):
    return f"""\
  - platform: homeassistant
    id: ha_rad_{n}_target
    entity_id: ${{rad_{n}_entity}}
    attribute: temperature
    internal: true
    on_value:
      - lambda: |-
          id(rad_targets)[{n - 1}] = x;
          if (id(rad_ctrl_open)) id(rad_ctrl_sync).execute();
"""


RAD_N = range(1, 6)
RAD_ENTITIES = ", ".join(f'"${{rad_{n}_entity}}"' for n in RAD_N)
RAD_NAMES = ", ".join(f'"{t}"' for (_, t, _) in TEMP_ROWS)
RAD_ARR = lambda pre, suf: ", ".join(f"id({pre}{n}{suf})" for n in RAD_N)
RAD_SCRIPTS = f"""\
  # Radiators popover: all five TRVs at once. Target changes are optimistic, HA confirms afterwards.
  - id: open_rad_ctrl
    then:
      - lambda: 'id(rad_ctrl_open) = true;'
      - script.execute: rad_ctrl_sync
      - lambda: 'lv_obj_set_hidden(id(rad_ctrl_scrim), false);'

  - id: close_rad_ctrl
    then:
      - lambda: |-
          id(rad_ctrl_open) = false;
          lv_obj_set_hidden(id(rad_ctrl_scrim), true);

  - id: rad_ctrl_sync
    then:
      - lambda: |-
          const text_sensor::TextSensor *modes[] = {{{RAD_ARR("ha_rad_", "_mode")}}};
          const text_sensor::TextSensor *acts[] = {{{RAD_ARR("ha_rad_", "_action")}}};
          const sensor::Sensor *rooms[] = {{{RAD_ARR("ha_temp_", "")}}};
          lv_obj_t *sts[] = {{{RAD_ARR("rad_st_", "")}}};
          lv_obj_t *flames[] = {{{RAD_ARR("rad_fl_", "")}}};
          lv_obj_t *pws[] = {{{RAD_ARR("rad_pw_", "")}}};
          lv_obj_t *vals[] = {{{RAD_ARR("rad_val_", "")}}};
          int heating_n = 0;
          for (int i = 0; i < 5; i++) {{
            const std::string &mode = modes[i]->state;
            const bool unknown = mode.empty() || mode == "unavailable" || mode == "unknown";
            const bool off = mode == "off";
            const bool on = !off && !unknown;
            const bool heating = on && acts[i]->state == "heating";
            heating_n += heating;
            std::string st = unknown ? "Unavailable" : off ? "Off" : heating ? "Heating" : "Idle";
            if (mode == "auto") st = heating ? "Schedule (auto)  ·  heating" : "Schedule (auto)  ·  idle";
            const float room = rooms[i]->state;
            st += std::isnan(room) ? std::string("  ·  room --.-°") : str_sprintf("  ·  room %.1f°", room);
            panel_label::set_text(sts[i], st);
            lv_obj_set_style_text_color(sts[i], lv_color_hex(heating ? ${{ui_accent_ink}} : ${{ui_muted}}), 0);
            lv_obj_set_hidden(flames[i], !heating);
            lv_obj_set_style_bg_color(pws[i], lv_color_hex(on ? ${{ui_peach}} : ${{ui_card}}), 0);
            lv_obj_set_style_text_color(lv_obj_get_child(pws[i], 0), lv_color_hex(on ? ${{ui_ink}} : ${{ui_muted}}), 0);
            const float t = id(rad_targets)[i];
            panel_label::set_text(vals[i], std::isnan(t) ? std::string("--") : str_sprintf("%.1f°", t));
            lv_obj_set_style_text_color(vals[i], lv_color_hex(on ? ${{ui_ink}} : ${{ui_muted}}), 0);
          }}
          std::string sub = heating_n ? str_sprintf("%d heating", heating_n) : std::string("None heating");
          if (!std::isnan(id(heat_target))) sub += str_sprintf("  ·  boiler target %.1f°", id(heat_target));
          panel_label::set_text(id(rad_hdr_sub), sub);

  - id: rad_nudge
    mode: queued
    parameters:
      n: int
      delta: float
    then:
      - if:
          condition:
            lambda: 'return n >= 0 && n < 5 && !std::isnan(id(rad_targets)[n]);'
          then:
            - lambda: 'id(rad_targets)[n] = std::clamp(id(rad_targets)[n] + delta, 5.0f, 30.0f);'
            - script.execute: rad_ctrl_sync
            - homeassistant.action:
                action: climate.set_temperature
                data:
                  entity_id: !lambda 'return std::string(id(rad_entities)[n]);'
                  temperature: !lambda 'return str_sprintf("%.1f", id(rad_targets)[n]);'

  # Power: off -> heat, anything else (heat, auto) -> off.
  - id: rad_power
    mode: queued
    parameters:
      n: int
    then:
      - homeassistant.action:
          action: climate.set_hvac_mode
          data:
            entity_id: !lambda 'return std::string(id(rad_entities)[n]);'
            hvac_mode: !lambda |-
              const text_sensor::TextSensor *modes[] = {{{RAD_ARR("ha_rad_", "_mode")}}};
              return modes[n]->state == "off" ? std::string("heat") : std::string("off");
"""


def rad_row(n, title):
    i = n - 1
    return f"""\
- obj:
    id: rad_row_{n}
    width: 100%
    height: 82
    radius: 26
    bg_color: ${{ui_inset}}
    bg_opa: COVER
    border_width: 0
    pad_all: 0
    pad_left: 22
    pad_right: 14
    clickable: false
    scrollable: false
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_cross: CENTER
      flex_align_track: CENTER
      pad_column: 14
    widgets:
      - obj:
          height: SIZE_CONTENT
          flex_grow: 1
          bg_opa: TRANSP
          border_width: 0
          pad_all: 0
          clickable: false
          scrollable: false
          layout:
            type: FLEX
            flex_flow: COLUMN
            pad_row: 3
          widgets:
            - label: {{ text: "{title}", text_font: font_md }}
            - obj:
                width: 100%
                height: SIZE_CONTENT
                bg_opa: TRANSP
                border_width: 0
                pad_all: 0
                clickable: false
                scrollable: false
                layout:
                  type: FLEX
                  flex_flow: ROW
                  flex_align_cross: CENTER
                  pad_column: 4
                widgets:
                  - label: {{ id: rad_fl_{n}, text: "\\uEF55", text_font: font_icons_sm, text_color: "${{ui_accent_ink}}", hidden: true }}
                  - label: {{ id: rad_st_{n}, text: "--", text_font: font_caption, text_color: "${{ui_muted}}", long_mode: DOT, flex_grow: 1 }}
{ind(round_btn(f"rad_pw_{n}", 52, "E8AC", MI, "ui_card", f"- script.execute: {{ id: rad_power, n: {i} }}"), 6)}
      - obj:
          width: SIZE_CONTENT
          height: 60
          radius: 30
          bg_color: ${{ui_card}}
          bg_opa: COVER
          border_width: 0
          pad_all: 4
          clickable: false
          scrollable: false
          layout:
            type: FLEX
            flex_flow: ROW
            flex_align_main: CENTER
            flex_align_cross: CENTER
            flex_align_track: CENTER
            pad_column: 4
          widgets:
{ind(round_btn(f"rad_minus_{n}", 52, "E15B", MI, "ui_inset", f"- script.execute: {{ id: rad_nudge, n: {i}, delta: -0.5 }}"), 12)}
            - label: {{ id: rad_val_{n}, text: "--", text_font: font_lg, width: 104, text_align: CENTER }}
{ind(round_btn(f"rad_plus_{n}", 52, "E145", MI, "ui_inset", f"- script.execute: {{ id: rad_nudge, n: {i}, delta: 0.5 }}"), 12)}
"""


overlay = f"""\
# Long-press the Home Rooms card: every radiator's power and target in one popover (logic in home_entities.yaml).
obj:
  id: rad_ctrl_scrim
  x: 0
  y: 0
  width: 1280
  height: 800
  radius: 0
  bg_color: ${{ui_scrim}}
  bg_opa: 40%
  hidden: true
  scrollable: false
  on_click:
    - script.execute: close_rad_ctrl
  widgets:
    - obj:
        styles: style_material_dialog
        align: CENTER
        width: 760
        height: SIZE_CONTENT
        radius: 40
        pad_all: 28
        pad_top: 26
        clickable: true
        scrollable: false
        layout:
          type: FLEX
          flex_flow: COLUMN
          pad_row: 12
        widgets:
          - obj:
              width: 100%
              height: 60
              bg_opa: TRANSP
              border_width: 0
              pad_all: 0
              clickable: false
              scrollable: false
              widgets:
                - obj:
                    align: LEFT_MID
                    width: 48
                    height: 48
                    radius: 24
                    bg_color: ${{ui_peach}}
                    bg_opa: COVER
                    border_width: 0
                    clickable: false
                    scrollable: false
                    widgets:
                      - label: {{ text: "\\uEF55", text_font: font_material_icons, text_color: "${{ui_ink}}", align: CENTER }}
                - obj:
                    x: 62
                    align: LEFT_MID
                    width: 520
                    height: SIZE_CONTENT
                    bg_opa: TRANSP
                    border_width: 0
                    pad_all: 0
                    clickable: false
                    scrollable: false
                    layout:
                      type: FLEX
                      flex_flow: COLUMN
                      pad_row: 0
                    widgets:
                      - label: {{ text: "Radiators", text_font: font_lg }}
                      - label: {{ id: rad_hdr_sub, text: "--", text_font: font_caption, text_color: "${{ui_muted}}" }}
                - button:
                    align: RIGHT_MID
                    width: 44
                    height: 44
                    radius: 22
                    bg_color: ${{ui_inset}}
                    bg_opa: COVER
                    pressed: {{ bg_color: "${{ui_pressed}}" }}
                    on_click:
                      - script.execute: close_rad_ctrl
                    widgets:
                      - label: {{ text: "\\uE5CD", text_font: font_material_icons, text_color: "${{ui_muted}}", align: CENTER }}
{"".join(ind(rad_row(n, t), 10) for (n, t, _) in TEMP_ROWS)}"""

DIM_ARR = lambda pre, suf: ", ".join(f"id({pre}{i}{suf})" for i in DIMMABLE)
LIGHT_ENTITIES = ", ".join(f'"${{light_{i}_entity}}"' for i in DIMMABLE)
LIGHT_TITLES = ", ".join(f'"{room} · ${{light_{i}_name}}"' for (_, room, _, _, _, devs, _) in ROOMS for i in devs if i in DIMMABLE)
assert LIGHT_TITLES.count("·") == N_DIM
# Titles must follow the index order 1..N_DIM, which ROOMS does not; build them by index instead.
_room_of = {i: room for (_, room, _, _, _, devs, _) in ROOMS for i in devs}
LIGHT_TITLES = ", ".join(f'"{_room_of[i]}  ·  ${{light_{i}_name}}"' for i in DIMMABLE)
IN_RANGE = f"id(light_ctrl_idx) >= 1 && id(light_ctrl_idx) <= {N_DIM}"

ent = f"""\
# Home Assistant wiring for the Home page (page_1_home.yaml).
# Entity IDs live in the substitutions at the top of guition-hub.yaml.

globals:
  - id: light_ctrl_entities
    type: std::array<const char *, {N_DIM}>
    initial_value: 'std::array<const char *, {N_DIM}>{{{LIGHT_ENTITIES}}}'
  - id: heat_target
    type: float
    initial_value: 'NAN'
  # Radiators popover (long-press the Rooms card); index = TEMP_ROWS order.
  - id: rad_ctrl_open
    type: bool
    initial_value: 'false'
  - id: rad_targets
    type: std::array<float, 5>
    initial_value: 'std::array<float, 5>{{NAN, NAN, NAN, NAN, NAN}}'
  - id: rad_entities
    type: std::array<const char *, 5>
    initial_value: 'std::array<const char *, 5>{{{RAD_ENTITIES}}}'
  # Outdoor weather for the Nightstand (the Home page no longer shows it; Today has its own weather card).
  - id: weather_text
    type: std::string
    initial_value: '"--"'
  - id: weather_cond_text
    type: std::string
    initial_value: '"Outside"'
  - id: weather_icon
    type: std::string
    initial_value: '"\\uF15C"'
  - id: light_ctrl_open
    type: bool
    initial_value: 'false'
  - id: light_ctrl_idx
    type: int
    initial_value: '0'

script:
  - id: light_tile_sync
    parameters:
      index: int
    then:
      - lambda: |-
          constexpr int N = {len(STATEFUL)}, N_DIM = {N_DIM};
          const binary_sensor::BinarySensor *states[] = {id_array("ha_light_", "_state", STATEFUL)};
          if (index >= 1 && index <= N) {{
            const size_t i = index - 1;
            const text_sensor::TextSensor *levels[] = {id_array("ha_light_", "_bri", DIMMABLE)};
            lv_obj_t *buttons[] = {id_array("btn_light_", "", STATEFUL)};
            lv_obj_t *labels[] = {id_array("lbl_light_", "_state", STATEFUL)};
            lv_obj_t *backgrounds[] = {id_array("icon_bg_light_", "", STATEFUL)};
            lv_obj_t *icons[] = {id_array("icon_light_", "", STATEFUL)};
            const bool on = states[i]->state;
            const float level = static_cast<int>(i) < N_DIM ? home_light::attribute_number(levels[i]->state) : NAN;
            const std::string text = !on ? "Off" : std::isfinite(level)
                ? str_sprintf("%d%%", home_light::brightness_percent(level)) : "On";
            lv_obj_set_state(buttons[i], LV_STATE_CHECKED, on);
            panel_label::set_text(labels[i], text);
            lv_obj_set_style_text_color(labels[i], lv_color_hex(on ? ${{ui_accent_ink}} : ${{ui_muted}}), 0);
            lv_obj_set_style_bg_color(backgrounds[i], lv_color_hex(on ? ${{ui_peach}} : ${{ui_card}}), 0);
            lv_obj_set_style_text_color(icons[i], lv_color_hex(on ? ${{ui_ink}} : ${{ui_muted}}), 0);
            if (id(light_ctrl_open) && id(light_ctrl_idx) == index) id(light_ctrl_sync).execute();
          }}
          // Lights chip: how many lights are on (tap its button for all off).
          int lit = 0;
          for (auto *s : states) lit += s->has_state() && s->state ? 1 : 0;
          panel_label::set_text(id(chip_lights_val), lit ? str_sprintf("%d on", lit) : std::string("All off"));
          lv_obj_set_style_bg_color(id(chip_lights_icon_bg), lv_color_hex(lit ? ${{ui_peach}} : ${{ui_inset}}), 0);
          lv_obj_set_style_text_color(id(chip_lights_icon), lv_color_hex(lit ? ${{ui_ink}} : ${{ui_muted}}), 0);

  # Long-press popover for the dimmable Home lights (1..{N_DIM}): brightness, color temp, and RGB swatches by capability.
  - id: open_light_ctrl
    parameters:
      idx: int
    then:
      - script.execute: close_settings
      - script.execute: close_conn_info
      - lambda: |-
          if (idx < 1 || idx > {N_DIM}) return;
          page_slide::cancel();
          // Swallow the long-press release so LVGL never sends CLICKED to the light button underneath.
          for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr; indev = lv_indev_get_next(indev)) {{
            if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) lv_indev_wait_release(indev);
          }}
          lv_obj_t *btns[{N_DIM}] = {{{DIM_ARR("btn_light_", "")}}};
          lv_obj_remove_state(btns[idx - 1], LV_STATE_PRESSED);
          id(light_ctrl_idx) = idx;
          id(light_ctrl_open) = true;
      - script.execute: light_ctrl_sync
      - lambda: 'lv_obj_set_hidden(id(light_ctrl_scrim), false);'

  - id: close_light_ctrl
    then:
      - lambda: |-
          id(light_ctrl_open) = false;
          lv_obj_set_hidden(id(light_ctrl_scrim), true);

  - id: light_ctrl_sync
    then:
      - lambda: |-
          const int idx = id(light_ctrl_idx);
          if (idx < 1 || idx > {N_DIM}) return;
          static const char *const NAMES[{N_DIM}] = {{{LIGHT_TITLES}}};
          const bool on_arr[{N_DIM}] = {{{", ".join(f"id(ha_light_{i}_state).state" for i in DIMMABLE)}}};
          const float bri_arr[{N_DIM}] = {{{", ".join(f"home_light::attribute_number(id(ha_light_{i}_bri).state)" for i in DIMMABLE)}}};
          const float ct_arr[{N_DIM}] = {{{", ".join(f"home_light::attribute_number(id(ha_light_{i}_ct).state)" for i in DIMMABLE)}}};
          const std::string *modes_arr[{N_DIM}] = {{{", ".join(f"&id(ha_light_{i}_modes).state" for i in DIMMABLE)}}};
          const int i = idx - 1;
          const bool is_on = on_arr[i];
          const float bri_raw = bri_arr[i];
          const float ct_raw = ct_arr[i];
          const std::string &modes = *modes_arr[i];
          const bool has_ct = modes.find("color_temp") != std::string::npos || !std::isnan(ct_raw);
          const bool has_color = modes.find("rgb") != std::string::npos || modes.find("hs") != std::string::npos ||
                                 modes.find("xy") != std::string::npos;
          const bool has_bri = has_ct || has_color || modes.find("brightness") != std::string::npos ||
                               !std::isnan(bri_raw) || modes.empty();

          lv_label_set_text(id(light_ctrl_title), NAMES[i]);
          lv_obj_set_style_bg_color(id(light_ctrl_badge), lv_color_hex(is_on ? ${{ui_peach}} : ${{ui_inset}}), 0);
          lv_obj_set_style_text_color(id(light_ctrl_icon), lv_color_hex(is_on ? ${{ui_ink}} : ${{ui_muted}}), 0);
          if (!lv_obj_has_state(id(light_ctrl_sw), LV_STATE_PRESSED)) {{
            if (is_on) lv_obj_add_state(id(light_ctrl_sw), LV_STATE_CHECKED);
            else lv_obj_remove_state(id(light_ctrl_sw), LV_STATE_CHECKED);
          }}

          const int bri_pct = std::isnan(bri_raw) ? (is_on ? 100 : 50)
                                                  : home_light::brightness_percent(bri_raw);
          const int ct_k = std::isnan(ct_raw) ? 3000 : std::max(2000, std::min(6500, static_cast<int>(ct_raw + 0.5f)));

          std::string sub = is_on ? "On" : "Off";
          if (is_on && has_bri && !std::isnan(bri_raw)) sub += str_sprintf("  ·  %d%%", bri_pct);
          if (is_on && has_ct && !std::isnan(ct_raw)) sub += str_sprintf("  ·  %d K", ct_k);
          lv_label_set_text(id(light_ctrl_sub), sub.c_str());

          lv_obj_set_hidden(id(light_ctrl_bright_card), !has_bri);
          if (has_bri && !lv_obj_has_state(id(light_ctrl_bright_sl), LV_STATE_PRESSED)) {{
            lv_slider_set_value(id(light_ctrl_bright_sl), bri_pct, LV_ANIM_OFF);
            lv_label_set_text(id(light_ctrl_bright_val), str_sprintf("%d%%", bri_pct).c_str());
          }}

          lv_obj_set_hidden(id(light_ctrl_ct_card), !has_ct);
          if (has_ct && !lv_obj_has_state(id(light_ctrl_ct_sl), LV_STATE_PRESSED)) {{
            lv_slider_set_value(id(light_ctrl_ct_sl), ct_k, LV_ANIM_OFF);
            lv_label_set_text(id(light_ctrl_ct_val), str_sprintf("%d K", ct_k).c_str());
          }}

          lv_obj_set_hidden(id(light_ctrl_color_card), !has_color);

  - id: light_ctrl_toggle
    parameters:
      turn_on: bool
    then:
      - if:
          condition:
            lambda: 'return {IN_RANGE};'
          then:
            - if:
                condition:
                  lambda: 'return turn_on;'
                then:
                  - homeassistant.action:
                      action: light.turn_on
                      data:
                        entity_id: !lambda 'return std::string(id(light_ctrl_entities)[id(light_ctrl_idx) - 1]);'
                else:
                  - homeassistant.action:
                      action: light.turn_off
                      data:
                        entity_id: !lambda 'return std::string(id(light_ctrl_entities)[id(light_ctrl_idx) - 1]);'

  - id: light_ctrl_set_brightness
    parameters:
      pct: int
    then:
      - if:
          condition:
            lambda: 'return {IN_RANGE};'
          then:
            - homeassistant.action:
                action: light.turn_on
                data:
                  entity_id: !lambda 'return std::string(id(light_ctrl_entities)[id(light_ctrl_idx) - 1]);'
                  brightness_pct: !lambda 'return str_sprintf("%d", std::max(1, std::min(100, pct)));'

  - id: light_ctrl_set_ct
    parameters:
      kelvin: int
    then:
      - if:
          condition:
            lambda: 'return {IN_RANGE};'
          then:
            - lambda: |-
                const int k = std::max(2000, std::min(6500, kelvin));
                lv_slider_set_value(id(light_ctrl_ct_sl), k, LV_ANIM_OFF);
                lv_label_set_text(id(light_ctrl_ct_val), str_sprintf("%d K", k).c_str());
            - homeassistant.action:
                action: light.turn_on
                data:
                  entity_id: !lambda 'return std::string(id(light_ctrl_entities)[id(light_ctrl_idx) - 1]);'
                  color_temp_kelvin: !lambda 'return str_sprintf("%d", std::max(2000, std::min(6500, kelvin)));'

  - id: light_ctrl_set_rgb
    parameters:
      r: int
      g: int
      b: int
    then:
      - if:
          condition:
            lambda: 'return {IN_RANGE};'
          then:
            - homeassistant.action:
                action: light.turn_on
                data:
                  entity_id: !lambda 'return std::string(id(light_ctrl_entities)[id(light_ctrl_idx) - 1]);'
                data_template:
                  rgb_color: "{{{{ [r | int, g | int, b | int] }}}}"
                variables:
                  r: !lambda 'return r;'
                  g: !lambda 'return g;'
                  b: !lambda 'return b;'
  # Optimistic target change: the label updates on the tap, HA confirms afterwards.
  - id: nudge_heat_target
    mode: queued
    parameters:
      delta: float
    then:
      - if:
          condition:
            lambda: 'return !std::isnan(id(heat_target)) && id(ha_thermo_mode).state != "off";'
          then:
            - lambda: 'id(heat_target) = std::clamp(id(heat_target) + delta, 5.0f, 30.0f);'
            - script.execute: refresh_heat_card
            - homeassistant.action:
                action: climate.set_temperature
                data:
                  entity_id: ${{thermostat_entity}}
                  temperature: !lambda 'return str_sprintf("%.1f", id(heat_target));'

{RAD_SCRIPTS}
  - id: refresh_heat_card
    then:
      - lambda: |-
          if (id(rad_ctrl_open)) id(rad_ctrl_sync).execute();
          const auto &mode = id(ha_thermo_mode).state;
          const bool off = mode == "off" || mode.empty();
          const bool heating = !off && id(ha_thermo_action).state == "heating";
          const float t = id(heat_target);
          std::string meta;
          if (off) meta = "Off";
          else if (std::isnan(t)) meta = heating ? "Heating" : "Idle";
          else meta = heating ? str_sprintf("Heating to %.1f°", t) : str_sprintf("Idle  ·  target %.1f°", t);
          panel_label::set_text(id(heat_meta), meta);
          lv_obj_set_style_text_color(id(heat_meta), lv_color_hex(heating ? ${{ui_accent_ink}} : ${{ui_muted}}), 0);
          lv_obj_set_hidden(id(heat_flame), !heating);
          panel_label::set_text(id(heat_target_lbl), off || std::isnan(t) ? std::string("--") : str_sprintf("%.1f°", t));
          lv_obj_set_style_text_color(id(heat_target_lbl), lv_color_hex(off ? ${{ui_muted}} : ${{ui_ink}}), 0);
          lv_obj_set_style_bg_color(id(heat_power_btn), lv_color_hex(off ? ${{ui_inset}} : ${{ui_peach}}), 0);

  # Keeps the outdoor weather globals current for the Nightstand.
  - id: refresh_weather_chip
    then:
      - lambda: |-
          const std::string &c = id(ha_weather_cond).state;
          const bool night = id(ha_sun_state).state == "below_horizon";
          const float t = id(ha_weather_temp).state;
          id(weather_text) = std::isnan(t) ? std::string("--") : str_sprintf("%.0f°", t);
          id(weather_icon) = weather_icons::glyph(c, night);
          id(weather_cond_text) = weather_icons::name(c);

  - id: refresh_air_chip
    then:
      - lambda: |-
          const float voc = id(ha_voc).state, pm = id(ha_pm25).state;
          panel_label::set_text(id(chip_air_val), std::isnan(voc) ? std::string("--") : str_sprintf("VOC %.0f", voc));
          panel_label::set_text(id(chip_air_cap), std::isnan(pm) ? std::string("Indoor air")
                                                              : str_sprintf("Indoor air  ·  PM2.5 %.0f", pm));
          // The Echo's VOC is an unscaled index, so only PM2.5 (WHO 24 h limit) marks the air as poor.
          const bool poor = !std::isnan(pm) && pm > 35;
          lv_obj_set_style_bg_color(id(chip_air_icon_bg), lv_color_hex(poor ? ${{ui_peach}} : ${{ui_inset}}), 0);

  - id: refresh_vacuum_chip
    then:
      - lambda: |-
          const std::string &x = id(ha_vacuum_state).state;
          std::string s;
          if (x == "docked") s = "Docked";
          else if (x == "cleaning") s = "Cleaning";
          else if (x == "returning") s = "Returning";
          else if (x == "paused") s = "Paused";
          else if (x == "idle") s = "Idle";
          else if (x == "error") s = "Needs help";
          else if (x.empty() || x == "unknown" || x == "unavailable") s = "--";
          else {{ s = x; s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0]))); }}
          panel_label::set_text(id(chip_vac_val), s);
          const float b = id(ha_vacuum_battery).state;
          panel_label::set_text(id(chip_vac_cap), std::isnan(b) ? std::string("Vacuum") : str_sprintf("Vacuum  ·  %.0f%%", b));
          // Cleaning: the button sends it home; otherwise it starts a clean.
          panel_label::set_text(id(vacuum_btn_icon), x == "cleaning" ? "\\uE88A" : "\\uE037");

  # 7-day energy bars. sensor.guition_energy_week = "YYYY-MM-DD=kWh,..." for the last 7 days (template sensor, homeassistant/guition_energy.yaml);
  # today's bar uses the live meter value when it is higher.
  - id: refresh_energy
    then:
      - lambda: |-
          struct Day {{ int y, m, d; float v; }};
          std::vector<Day> days;
          const std::string &csv = id(ha_energy_week).state;
          size_t pos = 0;
          while (pos < csv.size() && days.size() < 7) {{
            size_t end = csv.find(',', pos);
            if (end == std::string::npos) end = csv.size();
            Day day{{}};
            if (sscanf(csv.substr(pos, end - pos).c_str(), "%d-%d-%d=%f", &day.y, &day.m, &day.d, &day.v) == 4) days.push_back(day);
            pos = end + 1;
          }}
          auto now = id(ha_time).now();
          // Glow data lags a day or two, so the newest bar is only highlighted when it really is today.
          const bool have_today = !days.empty() && now.is_valid() && days.back().y == now.year &&
                                  days.back().m == now.month && days.back().d == now.day_of_month;
          lv_obj_t *vals[] = {id_array("energy_v_", "", range(7))};
          lv_obj_t *bars[] = {id_array("energy_bar_", "", range(7))};
          lv_obj_t *labels[] = {id_array("energy_d_", "", range(7))};
          static const char *const WD[] = {{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"}};
          float peak = 0.1f, total = 0;
          for (auto &d : days) {{ peak = std::max(peak, d.v); total += d.v; }}
          const size_t first = 7 - days.size();   // right-align so the newest day is always the last bar
          for (size_t c = 0; c < 7; c++) {{
            const bool used = c >= first;
            lv_obj_set_style_opa(vals[c], used ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
            lv_obj_set_style_opa(bars[c], used ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
            lv_obj_set_style_opa(labels[c], used ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
            if (!used) continue;
            const Day &d = days[c - first];
            const bool today = have_today && c == 6;
            std::tm tm{{}}; tm.tm_year = d.y - 1900; tm.tm_mon = d.m - 1; tm.tm_mday = d.d; tm.tm_hour = 12;
            mktime(&tm);
            panel_label::set_text(vals[c], d.v >= 10 ? str_sprintf("%.0f", d.v) : str_sprintf("%.1f", d.v));
            panel_label::set_text(labels[c], WD[tm.tm_wday % 7]);   // today: same label, accent colour
            lv_obj_set_height(bars[c], std::max(4, static_cast<int>(54.0f * d.v / peak + 0.5f)));
            lv_obj_set_style_bg_color(bars[c], lv_color_hex(today ? ${{ui_peach}} : ${{ui_sage_deep}}), 0);
            const uint32_t txt = today ? ${{ui_accent_ink}} : ${{ui_muted}};
            lv_obj_set_style_text_color(vals[c], lv_color_hex(txt), 0);
            lv_obj_set_style_text_color(labels[c], lv_color_hex(txt), 0);
          }}
          panel_label::set_text(id(energy_total_lbl), days.empty() ? std::string("7 days")
                                                                   : str_sprintf("7 days  ·  %.1f kWh", total));

sensor:
{temp_sensor(1, topbar)}{"".join(temp_sensor(n) for n in range(2, 6))}{"".join(hum_sensor(n) for n in range(1, 5))}{"".join(rad_target_sensor(n) for n in range(1, 6))}
  - platform: homeassistant
    id: ha_weather_temp
    entity_id: ${{weather_entity}}
    attribute: temperature
    internal: true
    on_value:
      - script.execute: refresh_weather_chip

  - platform: homeassistant
    id: ha_voc
    entity_id: ${{voc_entity}}
    internal: true
    on_value:
      - script.execute: refresh_air_chip

  - platform: homeassistant
    id: ha_pm25
    entity_id: ${{pm25_entity}}
    internal: true
    on_value:
      - script.execute: refresh_air_chip

  - platform: homeassistant
    id: ha_vacuum_battery
    entity_id: ${{vacuum_battery_entity}}
    internal: true
    on_value:
      - script.execute: refresh_vacuum_chip

  - platform: homeassistant
    id: ha_thermo_current
    entity_id: ${{thermostat_entity}}
    attribute: current_temperature
    on_value:
      - lvgl.label.update:
          id: heat_current
          text: !lambda 'return std::isnan(x) ? std::string("--.-°") : str_sprintf("%.1f°", x);'

  - platform: homeassistant
    id: ha_thermo_target
    entity_id: ${{thermostat_entity}}
    attribute: temperature
    on_value:
      - lambda: 'id(heat_target) = x;'
      - script.execute: refresh_heat_card
text_sensor:
{"".join(light_attrs_sensors(i) for i in DIMMABLE)}{"".join(light_modes_sensor(i) for i in DIMMABLE)}{"".join(rad_sensor(n) for n in range(1, 6))}  - platform: homeassistant
    id: ha_weather_cond
    entity_id: ${{weather_entity}}
    internal: true
    on_value:
      - script.execute: refresh_weather_chip

  - platform: homeassistant
    id: ha_energy_week
    entity_id: ${{energy_week_entity}}
    internal: true
    on_value:
      - script.execute: refresh_energy

  - platform: homeassistant
    id: ha_thermo_mode
    entity_id: ${{thermostat_entity}}
    on_value:
      - script.execute: refresh_heat_card

  - platform: homeassistant
    id: ha_thermo_action
    entity_id: ${{thermostat_entity}}
    attribute: hvac_action
    on_value:
      - script.execute: refresh_heat_card

  - platform: homeassistant
    id: ha_vacuum_state
    entity_id: ${{vacuum_entity}}
    on_value:
      - script.execute: refresh_vacuum_chip

binary_sensor:
  - platform: homeassistant
    id: ha_front_door
    entity_id: ${{front_door_entity}}
    trigger_on_initial_state: true
    on_state:
      - lvgl.label.update:
          id: chip_door_val
          text: !lambda 'return std::string(x ? "Open" : "Closed");'
          text_color: !lambda 'return x ? lv_color_hex(${{ui_accent_ink}}) : lv_color_hex(${{ui_ink}});'
      - lvgl.label.update:
          id: cam_door_val
          text: !lambda 'return std::string(x ? "Open" : "Closed");'
          text_color: !lambda 'return x ? lv_color_hex(${{ui_accent_ink}}) : lv_color_hex(${{ui_ink}});'
      - lvgl.obj.update:
          id: chip_door_icon_bg
          bg_color: !lambda 'return x ? lv_color_hex(${{ui_peach}}) : lv_color_hex(${{ui_inset}});'

  - platform: homeassistant
    id: ha_presence_living
    entity_id: ${{presence_living_entity}}
    internal: true
    trigger_on_initial_state: true
    on_state:
      - lvgl.label.update:
          id: pres_living_lbl
          text: !lambda 'return std::string(x ? "Occupied" : "Empty");'

  - platform: homeassistant
    id: ha_in_bed
    entity_id: ${{in_bed_entity}}
    internal: true
    trigger_on_initial_state: true
    on_state:
      - lvgl.label.update:
          id: pres_bed_lbl
          text: !lambda 'return std::string(x ? "In bed" : "Not in bed");'

{"".join(light_bs(i) for i in STATEFUL)}"""

if __name__ == "__main__":
    write_files({
        "page_1_home.yaml": generated(__file__, page),
        "home_entities.yaml": generated(__file__, ent),
        "overlay_radiators.yaml": generated(__file__, overlay),
    })

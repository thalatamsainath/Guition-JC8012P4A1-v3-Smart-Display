# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Generate the train page (page_4_transit_weather.yaml) and its logic (rail_board.yaml).

Left: next-train hero (countdown, platform, status, calling points).
Right: station pills (search + recents), disruption banner, upcoming departures.
Overlay: station search with on-screen keyboard; results from the companion's /api/stations.
Data: the companion's /api/rail/board?crs= (Darwin via Rail Data Marketplace).

Usage: python3 tools/ui/gen_rail_page.py esphome/packages
"""
from _common import generated, id_array, ind, write_files
ROWS = 8
LIST_BOTTOM = 570  # top of the footer, inside the card
CALLS = 5
RESULTS = 6
RECENTS = 3


def call_row(i: int) -> str:
    return f"""\
- obj:
    id: rail_call_{i}
    width: 100%
    height: 46
    bg_opa: TRANSP
    clickable: false
    scrollable: false
    widgets:
      - obj:
          align: LEFT_MID
          x: 2
          width: 14
          height: 14
          radius: 7
          bg_color: ${{ui_card}}
          bg_opa: COVER
          border_width: 3
          border_color: ${{ui_muted}}
          clickable: false
      - label:
          id: rail_call_{i}_n
          text: ""
          text_font: font_md
          long_mode: DOT
          width: 360
          height: 30
          align: LEFT_MID
          x: 34
      - label:
          id: rail_call_{i}_t
          text: ""
          text_font: font_sm
          text_color: ${{ui_muted}}
          align: RIGHT_MID
"""


def dep_row(i: int) -> str:
    return f"""\
- obj:
    id: rail_row_{i}
    width: 100%
    height: 88
    bg_opa: TRANSP
    border_width: 0
    border_side: BOTTOM
    radius: 16
    pressed:
      bg_color: ${{ui_pressed}}
      bg_opa: COVER
    scrollable: false
    hidden: true
    on_click:
      - script.execute: {{ id: rail_open_train, index: {i + 1} }}
    widgets:
      - label:
          id: rail_row_{i}_t
          text: ""
          text_font: font_lg
          align: LEFT_MID
      - label:
          id: rail_row_{i}_d
          text: ""
          text_font: font_md
          long_mode: DOT
          width: 244
          height: 30
          x: 112
          y: 14
      - label:
          id: rail_row_{i}_o
          text: ""
          text_font: font_caption
          text_color: ${{ui_muted}}
          long_mode: DOT
          width: 244
          height: 20
          x: 112
          y: 48
      - obj:
          align: RIGHT_MID
          x: -128
          width: 60
          height: 44
          radius: 12
          bg_color: ${{ui_inset}}
          bg_opa: COVER
          clickable: false
          scrollable: false
          widgets:
            - label:
                id: rail_row_{i}_p
                text: ""
                text_font: font_md
                align: CENTER
      - label:
          id: rail_row_{i}_s
          text: ""
          text_font: font_sm
          text_align: RIGHT
          width: 116
          align: RIGHT_MID
"""


def info_tile(key: str, caption: str, col: int, row: int) -> str:
    return f"""\
- obj:
    grid_cell_column_pos: {col}
    grid_cell_row_pos: {row}
    grid_cell_x_align: STRETCH
    grid_cell_y_align: STRETCH
    radius: 20
    bg_color: ${{ui_inset}}
    bg_opa: COVER
    border_width: 0
    pad_all: 16
    clickable: false
    scrollable: false
    widgets:
      - label:
          text: "{caption}"
          text_font: font_caption
          text_color: ${{ui_muted}}
      - label:
          id: rail_tr_{key}
          text: ""
          text_font: font_lg
          long_mode: DOT
          width: 100%
          height: 44
          align: BOTTOM_LEFT
"""


def recent_pill(i: int) -> str:
    return f"""\
- button:
    id: rail_recent_{i}
    height: 52
    radius: 26
    bg_color: ${{ui_inset}}
    pad_left: 20
    pad_right: 20
    hidden: true
    checked:
      styles: style_tab_active
    on_click:
      - script.execute: {{ id: rail_pick_recent, index: {i} }}
    widgets:
      - label:
          id: rail_recent_{i}_l
          text: ""
          text_font: font_sm
          long_mode: DOT
          max_width: 150
          align: CENTER
"""


def result_btn(i: int) -> str:
    return f"""\
- button:
    id: rail_res_{i}
    grid_cell_column_pos: {i % 3}
    grid_cell_row_pos: {i // 3}
    grid_cell_x_align: STRETCH
    grid_cell_y_align: STRETCH
    radius: 20
    bg_color: ${{ui_inset}}
    pressed:
      bg_color: ${{ui_pressed}}
    hidden: true
    on_click:
      - script.execute: {{ id: rail_pick_result, index: {i} }}
    widgets:
      - label:
          id: rail_res_{i}_l
          text: ""
          text_font: font_sm
          long_mode: DOT
          width: 340
          align: CENTER
          text_align: CENTER
"""


page = f"""\
# Trains: next-train hero, departures list, station search. The rain radar is on Today's weather card.
id: tile_transit
row: 0
column: 4
bg_opa: TRANSP
pad_top: 90
pad_left: 28
pad_right: 28
pad_bottom: 28
widgets:
  # ---------- Next train ----------
  - obj:
      id: rail_hero_card
      styles: style_material_card
      x: 0
      y: 0
      width: 600
      height: 682
      radius: 40
      pad_all: 32
      scrollable: false
      pressed:
        bg_color: ${{ui_pressed}}
      on_click:
        - script.execute: {{ id: rail_open_train, index: 0 }}
      widgets:
        - label:
            id: rail_hero_cap
            text: "Next train"
            text_font: font_caption
            text_color: ${{ui_muted}}
            long_mode: DOT
            width: 380
        - label:
            id: rail_due
            text: "--"
            text_font: font_hero
            y: 22
        - label:
            id: rail_due_unit
            text: "min"
            text_font: font_lg
            text_color: ${{ui_muted}}
            x: 170
            y: 92
        - label:
            text: "Platform"
            text_font: font_caption
            text_color: ${{ui_muted}}
            align: TOP_RIGHT
            x: -26
            y: 2
        - obj:
            align: TOP_RIGHT
            y: 26
            width: 112
            height: 112
            radius: 28
            bg_color: ${{ui_peach_soft}}
            bg_opa: COVER
            clickable: false
            scrollable: false
            widgets:
              - label:
                  id: rail_plat
                  text: "-"
                  text_font: font_xl
                  align: CENTER
        - label:
            id: rail_dest
            text: "Loading trains"
            text_font: font_lg
            long_mode: DOT
            width: 536
            height: 44
            y: 158
        - label:
            id: rail_status
            text: ""
            text_font: font_md
            long_mode: DOT
            width: 536
            height: 30
            y: 206
        - label:
            id: rail_meta
            text: ""
            text_font: font_sm
            text_color: ${{ui_muted}}
            long_mode: DOT
            width: 536
            height: 26
            y: 242
        - label:
            id: rail_reason
            text: ""
            text_font: font_caption
            text_color: ${{ui_muted}}
            long_mode: DOT
            width: 536
            height: 22
            y: 272
        # Calling points timeline
        - obj:
            x: 8
            y: 306
            width: 3
            height: {CALLS * 46 - 24}
            bg_color: ${{ui_hairline}}
            bg_opa: COVER
            clickable: false
            id: rail_calls_line
        - obj:
            x: 0
            y: 290
            width: 536
            height: {CALLS * 46}
            bg_opa: TRANSP
            clickable: false
            scrollable: false
            layout:
              type: FLEX
              flex_flow: COLUMN
              pad_row: 0
            widgets:
{"".join(ind(call_row(i), 14) for i in range(CALLS))}
        - label:
            id: rail_more
            text: ""
            text_font: font_sm
            text_color: ${{ui_muted}}
            x: 34
            y: {290 + CALLS * 46 + 4}

  # ---------- Station + departures ----------
  - obj:
      styles: style_material_card
      x: 624
      y: 0
      width: 600
      height: 682
      radius: 40
      pad_all: 28
      scrollable: false
      widgets:
        - obj:
            width: 100%
            height: 56
            bg_opa: TRANSP
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 10
            widgets:
              - button:
                  id: rail_search_btn
                  height: 52
                  radius: 26
                  styles: style_prominent_btn
                  pad_left: 18
                  pad_right: 20
                  pressed:
                    bg_color: ${{ui_peach_pressed}}
                  on_click:
                    - script.execute: rail_open_search
                  layout:
                    type: FLEX
                    flex_flow: ROW
                    flex_align_cross: CENTER
                    flex_align_track: CENTER
                    pad_column: 8
                  widgets:
                    - label: {{ text: "\\uE8B6", text_font: font_material_icons }}
                    - label: {{ text: "Search", text_font: font_sm }}
{"".join(ind(recent_pill(i), 14) for i in range(RECENTS))}
        - obj:
            id: rail_alert
            y: 66
            width: 100%
            height: 46
            radius: 16
            bg_color: ${{ui_peach_soft}}
            bg_opa: COVER
            pad_left: 14
            pad_right: 14
            hidden: true
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 10
            widgets:
              - label: {{ text: "\\uE002", text_font: font_material_icons, text_color: "${{ui_accent_ink}}" }}
              - label:
                  id: rail_alert_l
                  text: ""
                  text_font: font_caption
                  long_mode: DOT
                  width: 470
                  height: 20
        - obj:
            id: rail_list
            y: 66
            width: 100%
            height: {LIST_BOTTOM - 66}
            bg_opa: TRANSP
            pad_right: 16
            scrollable: true
            scroll_dir: VER
            layout:
              type: FLEX
              flex_flow: COLUMN
              pad_row: 0
            widgets:
{"".join(ind(dep_row(i), 14) for i in range(ROWS))}
        - label:
            id: rail_list_empty
            text: "No more trains in the next 2 hours"
            text_font: font_sm
            text_color: ${{ui_muted}}
            align: CENTER
            hidden: true
        # Footer
        - obj:
            align: BOTTOM_MID
            width: 100%
            height: 50
            bg_opa: TRANSP
            scrollable: false
            widgets:
              - label:
                  id: rail_updated
                  text: ""
                  text_font: font_caption
                  text_color: ${{ui_muted}}
                  align: RIGHT_MID

  # ---------- Station search overlay ----------
  - obj:
      id: rail_search_panel
      styles: style_material_card
      x: 0
      y: 0
      width: 1224
      height: 682
      radius: 40
      pad_all: 24
      hidden: true
      scrollable: false
      widgets:
        - textarea:
            id: rail_search_ta
            one_line: true
            max_length: 30
            placeholder_text: "Station name or code"
            text_font: font_md
            width: 1020
            height: 64
            radius: 20
            on_value:
              - script.execute:
                  id: rail_search
                  query: !lambda 'return std::string(lv_textarea_get_text(id(rail_search_ta)));'
        - button:
            align: TOP_RIGHT
            width: 136
            height: 64
            radius: 32
            bg_color: ${{ui_inset}}
            on_click:
              - script.execute: rail_close_search
            widgets:
              - label: {{ text: "Close", text_font: font_sm, align: CENTER }}
        - obj:
            y: 80
            width: 100%
            height: 132
            bg_opa: TRANSP
            scrollable: false
            layout:
              type: GRID
              grid_columns: [FR(1), FR(1), FR(1)]
              grid_rows: [FR(1), FR(1)]
              pad_column: 12
              pad_row: 12
            widgets:
{"".join(ind(result_btn(i), 14) for i in range(RESULTS))}
        - label:
            id: rail_search_hint
            text: "Type a station name, or a 3-letter code like PAD"
            text_font: font_sm
            text_color: ${{ui_muted}}
            y: 130
            align: TOP_MID
        - keyboard:
            id: rail_kb
            textarea: rail_search_ta
            mode: TEXT_UPPER
            align: BOTTOM_MID
            width: 100%
            height: 400
            text_font: montserrat_24
            bg_opa: TRANSP
            pad_all: 0
            items:
              bg_color: ${{ui_inset}}
              bg_opa: COVER
              radius: 16
              border_width: 0
              shadow_width: 0
              text_color: ${{ui_ink}}
              pressed:
                bg_color: ${{ui_peach_soft}}
              checked:
                bg_color: ${{ui_lavender}}
            on_ready:
              - script.execute: {{ id: rail_pick_result, index: 0 }}
            on_cancel:
              - script.execute: rail_close_search

  # ---------- Train details popup ----------
  - obj:
      id: rail_train_panel
      styles: style_material_card
      x: 0
      y: 0
      width: 1224
      height: 682
      radius: 40
      pad_all: 32
      hidden: true
      scrollable: false
      widgets:
        - label:
            id: rail_tr_cap
            text: ""
            text_font: font_caption
            text_color: ${{ui_muted}}
            long_mode: DOT
            width: 470
        - label:
            id: rail_tr_time
            text: ""
            text_font: font_xl
            y: 22
        - label:
            id: rail_tr_dest
            text: ""
            text_font: font_lg
            long_mode: DOT
            width: 470
            height: 44
            y: 100
        - label:
            id: rail_tr_via
            text: ""
            text_font: font_sm
            text_color: ${{ui_muted}}
            long_mode: DOT
            width: 470
            height: 26
            y: 148
        - label:
            id: rail_tr_status
            text: ""
            text_font: font_md
            long_mode: DOT
            width: 470
            height: 30
            y: 182
        - obj:
            y: 228
            width: 470
            height: 236
            bg_opa: TRANSP
            clickable: false
            scrollable: false
            layout:
              type: GRID
              grid_columns: [FR(1), FR(1)]
              grid_rows: [FR(1), FR(1)]
              pad_column: 12
              pad_row: 12
            widgets:
{ind(info_tile("plat", "Platform", 0, 0), 14)}{ind(info_tile("due", "Departs in", 1, 0), 14)}{ind(info_tile("op", "Operator", 0, 1), 14)}{ind(info_tile("coach", "Coaches", 1, 1), 14)}
        - label:
            id: rail_tr_from
            text: ""
            text_font: font_sm
            text_color: ${{ui_muted}}
            long_mode: DOT
            width: 470
            height: 26
            y: 480
        - label:
            id: rail_tr_reason
            text: ""
            text_font: font_sm
            text_color: ${{ui_accent_ink}}
            long_mode: WRAP
            width: 470
            height: 100
            y: 516
        # Calling points
        - label:
            id: rail_tr_calls_cap
            text: "Calling at"
            text_font: font_caption
            text_color: ${{ui_muted}}
            x: 510
            y: 20
        - button:
            align: TOP_RIGHT
            width: 136
            height: 56
            radius: 28
            bg_color: ${{ui_inset}}
            on_click:
              - script.execute: rail_close_train
            widgets:
              - label: {{ text: "Close", text_font: font_sm, align: CENTER }}
        - obj:
            id: rail_tr_list
            x: 510
            y: 72
            width: 650
            height: 546
            bg_opa: TRANSP
            pad_right: 16
            scrollable: true
            scroll_dir: VER
"""


def ids(prefix: str, suffix: str, n: int) -> str:
    return id_array(prefix, suffix, range(n))


logic = f"""\
# Train page logic (widgets in page_4_transit_weather.yaml).

globals:
  - id: rail_res_crs
    type: std::array<std::string, {RESULTS}>
  - id: rail_res_name
    type: std::array<std::string, {RESULTS}>
  - id: rail_res_count
    type: int
    initial_value: '0'
  # Darwin service IDs on the board: [0] hero, [1..] rows. Tapping one opens the details popup.
  - id: rail_ids
    type: std::array<std::string, {ROWS + 1}>
  - id: rail_board_crs
    type: std::string

# Recent stations ("CRS|Name;CRS|Name"), newest first; the first is the station shown. Survives reboots.
text:
  - platform: template
    id: rail_recents
    internal: true
    mode: text
    optimistic: true
    restore_value: true
    max_length: 200
    initial_value: "PAD|London Paddington"

interval:
  - interval: 60s
    then:
      - if:
          condition:
            lambda: 'return !id(panel_screen_off) && !id(nightstand_open) && lv_tileview_get_tile_active(id(main_tileview)) == id(tile_transit);'
          then:
            - script.execute: rail_load

script:
  - id: rail_load
    then:
      - lambda: |-
          const std::string &r = id(rail_recents).state;
          std::string crs = r.substr(0, r.find('|'));
          if (crs.size() != 3) crs = "PAD";
          async_http::fetch(async_http::Slot::RAIL_BOARD,
                            std::string("${{companion_url}}/api/rail/board?crs=") + crs, 12288);

  - id: rail_apply_board
    parameters:
      status: int
      body: std::string
    then:
      - lambda: |-
          auto set = [](lv_obj_t *o, const std::string &t) {{ panel_label::set_text(o, t); }};
          auto show = [](lv_obj_t *o, bool on) {{
            if (on) lv_obj_set_hidden(o, false); else lv_obj_set_hidden(o, true);
          }};
          auto time_tail = [](const std::string &s) -> std::string {{
            const size_t sp = s.find(' ');
            return sp == std::string::npos ? s : s.substr(sp + 1);
          }};
          static uint32_t last_hash = 0;
          static size_t last_size = 0;
          if (status <= 0) {{
            last_size = 0;
            set(id(rail_dest), "Can't reach the companion");
            return;
          }}
          if (status != 200) {{
            last_size = 0;
            set(id(rail_dest), status == 503 ? "Trains not set up on the companion"
                                             : str_sprintf("Trains unavailable (%d)", status));
            return;
          }}
          const uint32_t body_hash = fnv1a_hash(body);
          if (last_size == body.size() && last_hash == body_hash) {{
            auto now = id(ha_time).now();
            set(id(rail_updated), now.is_valid() ? now.strftime("Updated %H:%M") : std::string(""));
            return;
          }}
          const bool applied = json::parse_json(body, [&](JsonObject b) -> bool {{
            id(rail_board_crs) = b["crs"] | "";
            for (auto &s : id(rail_ids)) s.clear();
            std::string name = b["name"] | "";
            set(id(rail_hero_cap), "Next train \\u00b7 " + name);
            std::string alert = b["alert"] | "";
            set(id(rail_alert_l), alert);
            show(id(rail_alert), !alert.empty());
            const int list_y = alert.empty() ? 66 : 120;  // list moves up when there's no alert
            lv_obj_set_y(id(rail_list), list_y);
            lv_obj_set_height(id(rail_list), {LIST_BOTTOM} - list_y);

            lv_obj_t *cn[] = {ids("rail_call_", "_n", CALLS)};
            lv_obj_t *ct[] = {ids("rail_call_", "_t", CALLS)};
            lv_obj_t *cr[] = {ids("rail_call_", "", CALLS)};
            JsonObject h = b["hero"];
            if (h.isNull()) {{
              set(id(rail_due), "--");
              set(id(rail_plat), "-");
              set(id(rail_dest), "No trains in the next 2 hours");
              set(id(rail_status), ""); set(id(rail_meta), ""); set(id(rail_reason), ""); set(id(rail_more), "");
              for (int i = 0; i < {CALLS}; i++) show(cr[i], false);
              show(id(rail_calls_line), false);
            }} else {{
              id(rail_ids)[0] = h["id"] | "";
              int due = h["due"] | 0;
              const std::string due_str = str_sprintf("%d", due);
              const char *cur_due = lv_label_get_text(id(rail_due));
              if (cur_due == nullptr || due_str != cur_due) {{
                lv_label_set_text(id(rail_due), due_str.c_str());
                lv_obj_update_layout(id(rail_due));  // place "min" right after the number
                lv_obj_set_x(id(rail_due_unit), lv_obj_get_x(id(rail_due)) + lv_obj_get_width(id(rail_due)) + 14);
              }}
              std::string plat = h["p"] | "";
              set(id(rail_plat), plat.empty() ? "-" : plat);
              set(id(rail_dest), h["d"] | "");
              int k = h["k"] | 0, late = h["late"] | 0;
              std::string t = h["t"] | "", s = h["s"] | "";
              std::string status_txt = k == 0 ? t + " \\u00b7 on time"
                                     : (late > 0 ? t + " \\u00b7 expected " + time_tail(s) +
                                                   str_sprintf(" \\u00b7 %d min late", late)
                                                 : t + " \\u00b7 " + s);
              set(id(rail_status), status_txt);
              panel_label::set_text_color(id(rail_status), rail_stops::status_color(k));
              std::string meta = h["o"] | "";
              int coaches = h["coaches"] | 0;
              if (coaches > 0) meta += str_sprintf(" \\u00b7 %d coaches", coaches);
              std::string via = h["v"] | "";
              if (!via.empty()) meta += " \\u00b7 " + via;
              set(id(rail_meta), meta);
              set(id(rail_reason), h["reason"] | "");
              JsonArray calls = h["calls"];
              int n = 0;
              for (JsonObject c : calls) {{
                if (n >= {CALLS}) break;
                set(cn[n], c["n"] | ""); set(ct[n], c["t"] | ""); show(cr[n], true); n++;
              }}
              for (int i = n; i < {CALLS}; i++) show(cr[i], false);
              show(id(rail_calls_line), n > 1);
              lv_obj_set_height(id(rail_calls_line), n > 1 ? (n - 1) * 46 : 0);
              int more = h["more"] | 0;
              set(id(rail_more), more > 0 ? str_sprintf("+%d more stop%s \\u00b7 tap for all", more, more == 1 ? "" : "s")
                                          : std::string("Tap for train details"));
            }}

            lv_obj_t *rows[] = {ids("rail_row_", "", ROWS)};
            lv_obj_t *rt[] = {ids("rail_row_", "_t", ROWS)};
            lv_obj_t *rd[] = {ids("rail_row_", "_d", ROWS)};
            lv_obj_t *ro[] = {ids("rail_row_", "_o", ROWS)};
            lv_obj_t *rp[] = {ids("rail_row_", "_p", ROWS)};
            lv_obj_t *rs[] = {ids("rail_row_", "_s", ROWS)};
            JsonArray list = b["rows"];
            const int total_rows = std::min<int>(list.size(), {ROWS});
            int r = 0;
            for (JsonObject row : list) {{
              if (r >= {ROWS}) break;
              id(rail_ids)[r + 1] = row["id"] | "";
              set(rt[r], row["t"] | ""); set(rd[r], row["d"] | "");
              std::string o = row["o"] | "", v = row["v"] | "";
              set(ro[r], v.empty() ? o : o + " \\u00b7 " + v);
              std::string p = row["p"] | "";
              set(rp[r], p.empty() ? "-" : p);
              set(rs[r], row["s"] | "");
              panel_label::set_text_color(rs[r], rail_stops::status_color(row["k"] | 0));
              show(rows[r], true);
              panel_label::set_border_width(rows[r], r + 1 < total_rows ? 1 : 0);
              panel_label::set_border_color(rows[r], lv_color_hex(${{ui_hairline}}));
              r++;
            }}
            for (int i = r; i < {ROWS}; i++) show(rows[i], false);
            show(id(rail_list_empty), r == 0);
            return true;
          }});
          if (applied) {{
            last_size = body.size();
            last_hash = body_hash;
          }}
          auto now = id(ha_time).now();
          set(id(rail_updated), now.is_valid() ? now.strftime("Updated %H:%M") : std::string(""));
      - script.execute: rail_render_recents

  - id: rail_render_recents
    then:
      - lambda: |-
          lv_obj_t *pills[] = {ids("rail_recent_", "", RECENTS)};
          lv_obj_t *labels[] = {ids("rail_recent_", "_l", RECENTS)};
          const std::string &r = id(rail_recents).state;
          size_t pos = 0;
          for (int i = 0; i < {RECENTS}; i++) {{
            size_t end = r.find(';', pos);
            std::string item = pos < r.size() ? r.substr(pos, end == std::string::npos ? std::string::npos : end - pos) : "";
            pos = end == std::string::npos ? r.size() : end + 1;
            size_t bar = item.find('|');
            if (item.empty() || bar == std::string::npos) {{ lv_obj_set_hidden(pills[i], true); continue; }}
            std::string name = item.substr(bar + 1);
            if (name.rfind("London ", 0) == 0) name = name.substr(7);  // pills are narrow
            panel_label::set_text(labels[i], name);
            lv_obj_set_hidden(pills[i], false);
            if (i == 0) lv_obj_add_state(pills[i], LV_STATE_CHECKED); else lv_obj_remove_state(pills[i], LV_STATE_CHECKED);
          }}

  # Make station CRS the current one (front of recents, max {RECENTS} kept) and load it.
  - id: rail_select
    parameters:
      crs: std::string
      name: std::string
    then:
      - text.set:
          id: rail_recents
          value: !lambda |-
            std::string out = crs + "|" + name;
            const std::string &r = id(rail_recents).state;
            size_t pos = 0;
            int kept = 1;
            while (pos < r.size() && kept < {RECENTS}) {{
              size_t end = r.find(';', pos);
              std::string item = r.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
              pos = end == std::string::npos ? r.size() : end + 1;
              if (item.empty() || item.rfind(crs + "|", 0) == 0) continue;
              out += ";" + item;
              kept++;
            }}
            return out;
      - script.execute: rail_close_search
      - script.execute: rail_close_train
      - script.execute: rail_render_recents
      - script.execute: rail_load

  - id: rail_pick_recent
    parameters:
      index: int
    then:
      - lambda: |-
          const std::string &r = id(rail_recents).state;
          size_t pos = 0;
          for (int i = 0; i < index && pos != std::string::npos; i++) {{
            pos = r.find(';', pos);
            if (pos != std::string::npos) pos++;
          }}
          if (pos == std::string::npos || pos >= r.size()) return;
          size_t end = r.find(';', pos);
          std::string item = r.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
          size_t bar = item.find('|');
          if (bar == std::string::npos) return;
          id(rail_select)->execute(item.substr(0, bar), item.substr(bar + 1));

  - id: rail_pick_result
    parameters:
      index: int
    then:
      - if:
          condition:
            lambda: 'return index < id(rail_res_count);'
          then:
            - script.execute:
                id: rail_select
                crs: !lambda 'return id(rail_res_crs)[index];'
                name: !lambda 'return id(rail_res_name)[index];'

  - id: rail_open_search
    then:
      - lambda: |-
          lv_textarea_set_text(id(rail_search_ta), "");
          id(rail_res_count) = 0;
          lv_obj_t *btns[] = {ids("rail_res_", "", RESULTS)};
          for (auto *b : btns) lv_obj_set_hidden(b, true);
          lv_obj_set_hidden(id(rail_search_hint), false);
          lv_obj_set_hidden(id(rail_search_panel), false);
          lv_obj_add_state(id(rail_search_ta), LV_STATE_FOCUSED);

  - id: rail_close_search
    then:
      - lambda: 'lv_obj_set_hidden(id(rail_search_panel), true);'

  # Station suggestions, 0.3 s after typing stops.
  - id: rail_search
    mode: restart
    parameters:
      query: std::string
    then:
      - delay: 300ms
      - if:
          condition:
            lambda: 'return query.size() >= 2;'
          then:
            - lambda: |-
                async_http::fetch(async_http::Slot::RAIL_SEARCH,
                                  std::string("${{companion_url}}/api/stations?limit={RESULTS}&q=") +
                                      music_helpers::url_encode(query),
                                  4096);
          else:
            - lambda: |-
                id(rail_res_count) = 0;
                lv_obj_t *btns[] = {ids("rail_res_", "", RESULTS)};
                for (auto *b : btns) lv_obj_set_hidden(b, true);
                lv_label_set_text(id(rail_search_hint), "Type a station name, or a 3-letter code like PAD");
                lv_obj_set_hidden(id(rail_search_hint), false);

  - id: rail_apply_search
    parameters:
      status: int
      body: std::string
    then:
      - lambda: |-
          lv_obj_t *btns[] = {ids("rail_res_", "", RESULTS)};
          lv_obj_t *lbls[] = {ids("rail_res_", "_l", RESULTS)};
          int n = 0;
          if (status == 200) {{
            JsonDocument doc = json::parse_json(reinterpret_cast<const uint8_t *>(body.data()), body.size());
            for (JsonObject s : doc.as<JsonArray>()) {{
              if (n >= {RESULTS}) break;
              id(rail_res_crs)[n] = s["crs"] | "";
              id(rail_res_name)[n] = s["name"] | "";
              n++;
            }}
          }}
          id(rail_res_count) = n;
          for (int i = 0; i < {RESULTS}; i++) {{
            if (i < n) {{
              std::string t = id(rail_res_name)[i] + "  (" + id(rail_res_crs)[i] + ")";
              lv_label_set_text(lbls[i], t.c_str());
              lv_obj_set_hidden(btns[i], false);
            }} else lv_obj_set_hidden(btns[i], true);
          }}
          if (n > 0) lv_obj_set_hidden(id(rail_search_hint), true);
          else {{
            lv_label_set_text(id(rail_search_hint), "No matching stations");
            lv_obj_set_hidden(id(rail_search_hint), false);
          }}

  # Details popup for a train on the board (index 0 = hero, 1.. = rows).
  - id: rail_open_train
    parameters:
      index: int
    then:
      - if:
          condition:
            lambda: 'return index >= 0 && index <= {ROWS} && !id(rail_ids)[index].empty() && !id(rail_board_crs).empty();'
          then:
            - lambda: |-
                lv_label_set_text(id(rail_tr_cap), "");
                lv_label_set_text(id(rail_tr_time), "");
                lv_label_set_text(id(rail_tr_dest), "Loading train\\u2026");
                for (auto *o : {{id(rail_tr_via), id(rail_tr_status), id(rail_tr_from), id(rail_tr_reason),
                                 id(rail_tr_plat), id(rail_tr_due), id(rail_tr_op), id(rail_tr_coach)}})
                  lv_label_set_text(o, "");
                lv_label_set_text(id(rail_tr_calls_cap), "Calling at");
                lv_obj_clean(id(rail_tr_list));
                lv_obj_scroll_to_y(id(rail_tr_list), 0, LV_ANIM_OFF);
                lv_obj_set_hidden(id(rail_train_panel), false);
                async_http::fetch(async_http::Slot::RAIL_TRAIN,
                                  std::string("${{companion_url}}/api/rail/train?crs=") + id(rail_board_crs) +
                                      "&id=" + music_helpers::url_encode(id(rail_ids)[index]),
                                  10240);

  - id: rail_apply_train
    parameters:
      status: int
      body: std::string
    then:
      - lambda: |-
          auto set = [](lv_obj_t *o, const std::string &t) {{ panel_label::set_text(o, t); }};
          if (lv_obj_is_hidden(id(rail_train_panel))) return;
          if (status <= 0) {{
            set(id(rail_tr_dest), "Can't reach the companion");
            return;
          }}
          if (status != 200) {{
            set(id(rail_tr_dest), status == 404 ? "This train has left the board"
                                                : str_sprintf("Train details unavailable (%d)", status));
            return;
          }}
          json::parse_json(body, [&](JsonObject d) -> bool {{
            std::string station = d["station"] | "";
            set(id(rail_tr_cap), "Departing " + station);
            std::string t = d["t"] | "";
            set(id(rail_tr_time), t);
            set(id(rail_tr_dest), d["d"] | "");
            std::string via = d["v"] | "";
            set(id(rail_tr_via), via);
            int k = d["k"] | 0, late = d["late"] | 0;
            std::string s = d["s"] | "";
            const size_t sp = s.find(' ');
            const std::string tail = sp == std::string::npos ? s : s.substr(sp + 1);
            std::string status_txt = k == 0 ? std::string("On time")
                               : (late > 0 ? "Expected " + tail + str_sprintf(" \\u00b7 %d min late", late) : s);
            set(id(rail_tr_status), status_txt);
            panel_label::set_text_color(id(rail_tr_status), rail_stops::status_color(k));
            std::string plat = d["p"] | "";
            set(id(rail_tr_plat), plat.empty() ? "TBC" : plat);
            JsonVariant due = d["due"];
            set(id(rail_tr_due), due.isNull() ? std::string("\\u2013")
                                              : (due.as<int>() == 0 ? std::string("Now") : str_sprintf("%d min", due.as<int>())));
            std::string op = d["o"] | "";
            set(id(rail_tr_op), op.empty() ? "\\u2013" : op);
            int coaches = d["coaches"] | 0;
            set(id(rail_tr_coach), coaches > 0 ? str_sprintf("%d", coaches) : std::string("\\u2013"));
            std::string from = d["from"] | "";
            set(id(rail_tr_from), from.empty() || from == station ? std::string("Starts here") : "Started at " + from);
            set(id(rail_tr_reason), d["reason"] | "");

            JsonArrayConst calls = d["calls"].as<JsonArrayConst>();
            rail_stops::render(id(rail_tr_list), calls, id(font_md)->get_lv_font(), id(font_caption)->get_lv_font());
            const int total = calls.size();
            set(id(rail_tr_calls_cap), total == 0 ? std::string("No later stops listed")
                                     : str_sprintf("Calling at \\u00b7 %d stop%s", total, total == 1 ? "" : "s"));
            return true;
          }});

  - id: rail_close_train
    then:
      - lambda: |-
          lv_obj_set_hidden(id(rail_train_panel), true);
          lv_obj_clean(id(rail_tr_list));
"""
if __name__ == "__main__":
    write_files({
        "page_4_transit_weather.yaml": generated(__file__, page),
        "rail_board.yaml": generated(__file__, logic),
    })

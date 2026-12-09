# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Generate the Music page (page_3_music.yaml) and its library browser logic (music_browser.yaml).

Left card: now playing (art, title/artist, progress, transport, volume, speaker selector).
Right card: Playlists / Songs browser backed by the companion's /api/music/browse.

Usage: python3 tools/ui/gen_music_page.py esphome/packages
"""
from _common import generated, id_array, ind, round_btn, write_files
ROWS = 7
SPEAKERS = 3


def speaker_btn(i: int) -> str:
    return f"""\
- button:
    id: spk_btn_{i}
    height: 42
    flex_grow: 1
    radius: 21
    bg_opa: TRANSP
    checked:
      styles: style_tab_active
    on_click:
      - script.execute:
          id: select_speaker
          index: {i - 1}
    widgets:
      - label: {{ text: "${{music_speaker_{i}_name}}", text_font: font_sm, align: CENTER }}
"""


def row(i: int) -> str:
    return f"""\
- button:
    id: br_row_{i}
    width: 100%
    height: 58
    radius: 18
    bg_opa: TRANSP
    pressed:
      bg_color: ${{ui_pressed}}
      bg_opa: COVER
    hidden: true
    on_click:
      - script.execute:
          id: br_row_tap
          index: {i}
    widgets:
      - obj:
          align: LEFT_MID
          x: 4
          width: 42
          height: 42
          radius: 21
          bg_color: ${{ui_inset}}
          bg_opa: COVER
          clickable: false
          scrollable: false
          widgets:
            - label:
                id: br_row_{i}_icon
                text: "\\uE405"
                text_font: font_material_icons
                text_color: ${{ui_muted}}
                align: CENTER
      - label:
          id: br_row_{i}_t
          text: ""
          text_font: font_sm
          long_mode: DOT
          width: 500
          height: 24
          align: LEFT_MID
          x: 60
          y: -11
      - label:
          id: br_row_{i}_s
          text: ""
          text_font: font_caption
          text_color: ${{ui_muted}}
          long_mode: DOT
          width: 500
          height: 20
          align: LEFT_MID
          x: 60
          y: 12
      - label:
          id: br_row_{i}_chev
          text: "\\uE5CC"
          text_font: font_material_icons
          text_color: ${{ui_muted}}
          align: RIGHT_MID
          x: -10
"""


ACTIVE_ENTITY = (
    f"!lambda 'return std::string(id(music_speaker_entities)[std::clamp(id(active_speaker), 0, {SPEAKERS - 1})]);'"
)


def ha(action: str) -> str:
    return f"""\
- homeassistant.action:
    action: {action}
    data:
      entity_id: {ACTIVE_ENTITY}"""


page = f"""\
# Music: now playing (left) and the Music Assistant library browser (right).
id: tile_music
row: 0
column: 3
bg_opa: TRANSP
pad_top: 90
pad_left: 28
pad_right: 28
pad_bottom: 28
widgets:
  # ---------- Now playing ----------
  - obj:
      styles: style_material_card
      x: 0
      y: 0
      width: 520
      height: 682
      radius: 48
      pad_all: 24
      scrollable: false
      widgets:
        - obj:
            styles: style_material_inset
            align: TOP_MID
            y: 0
            width: 288
            height: 288
            radius: 28
            clickable: false
            scrollable: false
            widgets:
              - label:
                  text: "\\uE019"
                  text_font: font_icons_lg
                  text_color: ${{ui_muted}}
                  align: CENTER
              - image:
                  id: music_album_art
                  src: image_blank
                  align: CENTER
                  width: 288
                  height: 288
        - label:
            id: music_title_lbl
            text: "Not playing"
            text_font: font_lg
            text_align: CENTER
            long_mode: DOT
            width: 472
            height: 44
            y: 300
        - label:
            id: music_artist_lbl
            text: "Ready"
            text_font: font_md
            text_color: ${{ui_muted}}
            text_align: CENTER
            long_mode: DOT
            width: 472
            height: 30
            y: 344
        - slider:
            id: music_progress
            x: 6
            y: 382
            width: 460
            height: 10
            radius: 5
            min_value: 0
            max_value: 1000
            value: 0
            indicator:
              bg_color: ${{ui_peach}}
              radius: 5
            knob:
              pad_all: 5
              disabled:
                bg_opa: TRANSP
                border_opa: TRANSP
            on_value:
              - script.execute:
                  id: music_seek_preview
                  permille: !lambda 'return (int) x;'
            on_release:
              - script.execute:
                  id: music_seek
                  permille: !lambda 'return (int) x;'
        - label:
            id: music_elapsed_lbl
            text: "--:--"
            text_font: font_caption
            text_color: ${{ui_muted}}
            width: 72
            y: 402
        - label:
            id: music_duration_lbl
            text: "--:--"
            text_font: font_caption
            text_color: ${{ui_muted}}
            width: 72
            text_align: RIGHT
            align: TOP_RIGHT
            y: 402
        # Transport
        - obj:
            y: 428
            width: 100%
            height: 100
            bg_opa: TRANSP
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_main: CENTER
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 32
            widgets:
{ind(round_btn("music_prev_btn", 76, "E045", "font_icons_lg", "ui_inset", ha("media_player.media_previous_track")), 14)}
{ind(round_btn("music_play_btn", 100, "E037", "font_icons_lg", "ui_peach", ha("media_player.media_play_pause"), "ui_peach_pressed", label_id="music_play_btn_lbl"), 14)}
{ind(round_btn("music_next_btn", 76, "E044", "font_icons_lg", "ui_inset", ha("media_player.media_next_track")), 14)}
        # Volume
        - obj:
            y: 536
            width: 100%
            height: 40
            bg_opa: TRANSP
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 14
            widgets:
              - label: {{ text: "\\uE04D", text_font: font_material_icons, text_color: "${{ui_muted}}" }}
              - slider:
                  id: music_vol_slider
                  flex_grow: 1
                  height: 18
                  min_value: 0
                  max_value: 100
                  value: 35
                  on_release:
                    - homeassistant.action:
                        action: media_player.volume_set
                        data:
                          entity_id: {ACTIVE_ENTITY}
                          volume_level: !lambda 'return x / 100.0f;'
              - label: {{ text: "\\uE050", text_font: font_material_icons, text_color: "${{ui_muted}}" }}
        # Speaker selector ("Playing on")
        - obj:
            y: 586
            width: 100%
            height: 48
            bg_color: ${{ui_card}}
            bg_opa: COVER
            radius: 24
            border_width: 1
            border_color: ${{ui_card_border}}
            pad_all: 2
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 2
            widgets:
{"".join(ind(speaker_btn(i), 14) for i in range(1, SPEAKERS + 1))}
  # ---------- Library browser ----------
  - obj:
      styles: style_material_card
      x: 544
      y: 0
      width: 680
      height: 682
      radius: 48
      pad_all: 24
      scrollable: false
      widgets:
        # Tabs
        - obj:
            y: 0
            width: 100%
            height: 52
            bg_color: ${{ui_card}}
            bg_opa: COVER
            radius: 26
            border_width: 1
            border_color: ${{ui_card_border}}
            pad_all: 3
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 3
            widgets:
              - button:
                  id: br_tab_playlists
                  height: 44
                  flex_grow: 1
                  radius: 22
                  bg_opa: TRANSP
                  state:
                    checked: true
                  checked:
                    styles: style_tab_active
                  on_click:
                    - script.execute: {{ id: br_select_tab, tab: "playlists" }}
                  layout: &br_tab_layout
                    type: FLEX
                    flex_flow: ROW
                    flex_align_main: CENTER
                    flex_align_cross: CENTER
                    flex_align_track: CENTER
                    pad_column: 8
                  widgets:
                    - label: {{ text: "\\uE03D", text_font: font_material_icons }}
                    - label: {{ text: "Playlists", text_font: font_sm }}
              - button:
                  id: br_tab_songs
                  height: 44
                  flex_grow: 1
                  radius: 22
                  bg_opa: TRANSP
                  checked:
                    styles: style_tab_active
                  on_click:
                    - script.execute: {{ id: br_select_tab, tab: "songs" }}
                  layout: *br_tab_layout
                  widgets:
                    - label: {{ text: "\\uE405", text_font: font_material_icons }}
                    - label: {{ text: "Songs", text_font: font_sm }}
        # Folder header: back, title, play all
        - obj:
            y: 64
            width: 100%
            height: 48
            bg_opa: TRANSP
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 12
            widgets:
{ind(round_btn("br_back_btn", 44, "E5C4", "font_material_icons", "ui_inset", "- script.execute: br_back", hidden=True), 14)}
              - label:
                  id: br_title_lbl
                  text: "Playlists"
                  text_font: font_md
                  long_mode: DOT
                  flex_grow: 1
              - button:
                  id: br_playall_btn
                  styles: style_prominent_btn
                  height: 44
                  width: 150
                  hidden: true
                  pressed:
                    bg_color: ${{ui_peach_pressed}}
                  on_click:
                    - homeassistant.action:
                        action: music_assistant.play_media
                        data:
                          entity_id: {ACTIVE_ENTITY}
                          media_id: !lambda 'return id(br_id);'
                        on_error:
                          - logger.log: {{format: "music_assistant.play_media failed: %s", args: ["error.c_str()"], level: WARN}}
                  layout:
                    type: FLEX
                    flex_flow: ROW
                    flex_align_main: CENTER
                    flex_align_cross: CENTER
                    flex_align_track: CENTER
                    pad_column: 6
                  widgets:
                    - label: {{ text: "\\uE037", text_font: font_material_icons }}
                    - label: {{ text: "Play all", text_font: font_sm }}
        # Rows
        - obj:
            y: 124
            width: 100%
            height: 436
            bg_opa: TRANSP
            scrollable: false
            layout:
              type: FLEX
              flex_flow: COLUMN
              pad_row: 5
            widgets:
{"".join(ind(row(i), 14) for i in range(ROWS))}
        - label:
            id: br_status_lbl
            text: "Loading"
            text_font: font_sm
            text_color: ${{ui_muted}}
            text_align: CENTER
            width: 100%
            align: CENTER
        # Pager
        - obj:
            align: BOTTOM_MID
            width: 100%
            height: 52
            bg_opa: TRANSP
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_main: SPACE_BETWEEN
              flex_align_cross: CENTER
              flex_align_track: CENTER
            widgets:
{ind(round_btn("br_prev_btn", 48, "E5CB", "font_material_icons", "ui_inset", "- script.execute: { id: br_page, delta: -1 }"), 14)}
              - label:
                  id: br_page_lbl
                  text: ""
                  text_font: font_caption
                  text_color: ${{ui_muted}}
{ind(round_btn("br_next_btn", 48, "E5CC", "font_material_icons", "ui_inset", "- script.execute: { id: br_page, delta: 1 }"), 14)}
"""

def objs(name):
    return id_array("br_row_", name, range(ROWS))

browser = f"""\
# Music Assistant library browser for the Music page (rows in page_3_music.yaml).
# Pages come from the companion: GET /api/music/browse?tab=playlists|songs or ?id=&type=, 7 rows at a time.

globals:
  - id: br_tab
    type: std::string
    initial_value: '"playlists"'
  - id: br_id
    type: std::string
    initial_value: '""'
  - id: br_type
    type: std::string
    initial_value: '""'
  - id: br_title
    type: std::string
    initial_value: '""'
  - id: br_offset
    type: int
    initial_value: '0'
  - id: br_total
    type: int
    initial_value: '0'
  - id: br_count
    type: int
    initial_value: '0'
  - id: br_playable
    type: bool
    initial_value: 'false'
  - id: br_loaded
    type: bool
    initial_value: 'false'
  - id: br_error
    type: std::string
    initial_value: '""'
  - id: br_stack_id
    type: std::vector<std::string>
  - id: br_stack_type
    type: std::vector<std::string>
  - id: br_stack_title
    type: std::vector<std::string>
  - id: br_row_t
    type: std::array<std::string, {ROWS}>
  - id: br_row_s
    type: std::array<std::string, {ROWS}>
  - id: br_row_id
    type: std::array<std::string, {ROWS}>
  - id: br_row_ty
    type: std::array<std::string, {ROWS}>
  - id: br_row_c
    type: std::array<std::string, {ROWS}>
  - id: br_row_x
    type: std::array<bool, {ROWS}>
  - id: br_row_p
    type: std::array<bool, {ROWS}>

script:
  # Fetch the current page from the companion off-loop on Core 0.
  - id: br_load
    then:
      - lambda: |-
          std::string q = id(br_id).empty()
              ? "tab=" + id(br_tab)
              : "id=" + music_helpers::url_encode(id(br_id)) + "&type=" + music_helpers::url_encode(id(br_type));
          const std::string url = std::string("${{companion_url}}/api/music/browse?") + q +
                                  str_sprintf("&offset=%d&limit={ROWS}", id(br_offset));
          async_http::fetch(async_http::Slot::MUSIC_BROWSE, url, 8192);

  - id: br_apply
    parameters:
      status: int
      body: std::string
    then:
      - lambda: |-
          id(br_count) = 0;
          if (status <= 0) {{
            id(br_error) = "Can't reach the companion";
            return;
          }}
          if (status != 200) {{
            id(br_error) = status == 503 ? "Library not set up on the companion"
                                         : str_sprintf("Library unavailable (%d)", status);
            return;
          }}
          id(br_loaded) = true;
          id(br_error) = "";
          json::parse_json(body, [](JsonObject root) -> bool {{
            id(br_total) = root["total"] | 0;
            id(br_offset) = root["offset"] | 0;
            id(br_playable) = root["p"] | false;
            if (!id(br_id).empty()) id(br_title) = root["title"] | id(br_title).c_str();
            JsonArray items = root["items"];
            int n = 0;
            for (JsonObject it : items) {{
              if (n >= {ROWS}) break;
              id(br_row_t)[n] = it["t"] | "";
              id(br_row_s)[n] = it["s"] | "";
              id(br_row_id)[n] = it["id"] | "";
              id(br_row_ty)[n] = it["ty"] | "";
              id(br_row_c)[n] = it["c"] | "";
              id(br_row_x)[n] = it["x"] | false;
              id(br_row_p)[n] = it["p"] | false;
              n++;
            }}
            id(br_count) = n;
            return true;
          }});
      - script.execute: br_render

  - id: br_render
    then:
      - lambda: |-
          lv_obj_t *rows[] = {objs("")};
          lv_obj_t *titles[] = {objs("_t")};
          lv_obj_t *subs[] = {objs("_s")};
          lv_obj_t *icons[] = {objs("_icon")};
          lv_obj_t *chevs[] = {objs("_chev")};
          const bool err = !id(br_error).empty();
          for (int i = 0; i < {ROWS}; i++) {{
            if (!err && i < id(br_count)) {{
              lv_obj_set_hidden(rows[i], false);
              lv_label_set_text(titles[i], id(br_row_t)[i].c_str());
              lv_label_set_text(subs[i], id(br_row_s)[i].c_str());
              lv_obj_set_y(titles[i], id(br_row_s)[i].empty() ? 0 : -11);  // centred on the icon; up when there's an artist line
              const bool folder = id(br_row_x)[i];
              lv_label_set_text(icons[i], folder ? (id(br_row_c)[i] == "playlist" ? "\\uE03D" : "\\uE2C7") : "\\uE405");
              lv_label_set_text(chevs[i], folder ? "\\uE5CC" : "\\uE037");
            }} else {{
              lv_obj_set_hidden(rows[i], true);
            }}
          }}
          const char *status = err ? id(br_error).c_str() : (id(br_count) == 0 ? "Nothing here" : "");
          lv_label_set_text(id(br_status_lbl), status);
          if (status[0]) lv_obj_set_hidden(id(br_status_lbl), false);
          else lv_obj_set_hidden(id(br_status_lbl), true);

          const bool at_root = id(br_stack_id).empty();
          lv_label_set_text(id(br_title_lbl), at_root ? (id(br_tab) == "songs" ? "Songs" : "Playlists") : id(br_title).c_str());
          if (at_root) lv_obj_set_hidden(id(br_back_btn), true);
          else lv_obj_set_hidden(id(br_back_btn), false);
          if (!at_root && id(br_playable)) lv_obj_set_hidden(id(br_playall_btn), false);
          else lv_obj_set_hidden(id(br_playall_btn), true);

          const int off = id(br_offset), total = id(br_total);
          std::string pg = (err || total == 0) ? "" :
              str_sprintf("%d\\u2013%d of %d", off + 1, std::min(off + {ROWS}, total), total);
          lv_label_set_text(id(br_page_lbl), pg.c_str());
          lv_obj_set_style_opa(id(br_prev_btn), off > 0 ? LV_OPA_COVER : LV_OPA_30, 0);
          lv_obj_set_style_opa(id(br_next_btn), off + {ROWS} < total ? LV_OPA_COVER : LV_OPA_30, 0);
          if (id(br_tab) == "songs") {{
            lv_obj_add_state(id(br_tab_songs), LV_STATE_CHECKED);
            lv_obj_remove_state(id(br_tab_playlists), LV_STATE_CHECKED);
          }} else {{
            lv_obj_add_state(id(br_tab_playlists), LV_STATE_CHECKED);
            lv_obj_remove_state(id(br_tab_songs), LV_STATE_CHECKED);
          }}

  - id: br_select_tab
    parameters:
      tab: std::string
    then:
      - lambda: |-
          id(br_tab) = tab;
          id(br_stack_id).clear(); id(br_stack_type).clear(); id(br_stack_title).clear();
          id(br_id) = ""; id(br_type) = ""; id(br_title) = ""; id(br_offset) = 0;
      - script.execute: br_load

  # Folder (playlist) -> open it; song -> play it on the active speaker.
  - id: br_row_tap
    parameters:
      index: int
    then:
      - if:
          condition:
            lambda: 'return index < id(br_count) && id(br_row_x)[index];'
          then:
            - lambda: |-
                id(br_stack_id).push_back(id(br_id));
                id(br_stack_type).push_back(id(br_type));
                id(br_stack_title).push_back(id(br_title));
                id(br_id) = id(br_row_id)[index];
                id(br_type) = id(br_row_ty)[index];
                id(br_title) = id(br_row_t)[index];
                id(br_offset) = 0;
            - script.execute: br_load
          else:
            - if:
                condition:
                  lambda: 'return index < id(br_count) && id(br_row_p)[index];'
                then:
                  - homeassistant.action:
                      action: music_assistant.play_media
                      data:
                        entity_id: {ACTIVE_ENTITY}
                        media_id: !lambda 'return id(br_row_id)[index];'
                      on_error:
                        - logger.log: {{format: "music_assistant.play_media failed: %s", args: ["error.c_str()"], level: WARN}}

  - id: br_back
    then:
      - if:
          condition:
            lambda: 'return !id(br_stack_id).empty();'
          then:
            - lambda: |-
                id(br_id) = id(br_stack_id).back(); id(br_stack_id).pop_back();
                id(br_type) = id(br_stack_type).back(); id(br_stack_type).pop_back();
                id(br_title) = id(br_stack_title).back(); id(br_stack_title).pop_back();
                id(br_offset) = 0;
            - script.execute: br_load

  - id: br_page
    parameters:
      delta: int
    then:
      - if:
          condition:
            lambda: |-
              const int next = id(br_offset) + delta * {ROWS};
              return next >= 0 && next < id(br_total);
          then:
            - lambda: 'id(br_offset) += delta * {ROWS};'
            - script.execute: br_load
"""
def output_files():
    return {
        "page_3_music.yaml": generated(__file__, page),
        "music_browser.yaml": generated(__file__, browser),
    }


if __name__ == "__main__":
    write_files(output_files())

# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Generate the Music page (page_3_music.yaml) and its speaker picker (overlay_music_speakers.yaml).

Left card: speaker picker button, album art with title/artist/album and shuffle/repeat, seek bar,
transport and volume. Right card: Playlists / Songs tabs and one scrolling list per folder.
The rows of the library and of the picker are created at runtime by esphome/music_ui.h.

Usage: python3 tools/ui/gen_music_page.py esphome/packages
"""
from _common import generated, ind, round_btn, write_files

MI = "font_material_icons"
ENTITY = "!lambda 'return music_ui::entity();'"
LIST_W = 564   # library list content width (right card 612 - 2 x 24 padding)
SPK_W = 394    # picker list content width (menu 420 - 2 x 12 padding - border)


def ha(action: str, after: str = "") -> str:
    return f"""\
- homeassistant.action:
    action: {action}
    data:
      entity_id: {ENTITY}
    on_error:
      - logger.log: {{format: "{action} failed: %s", args: ["error.c_str()"], level: WARN}}
{after}""".rstrip("\n")


def toggle_btn(button_id: str, icon: str, action: str, label_id: str = "") -> str:
    label_prefix = f"id: {label_id}, " if label_id else ""
    return f"""\
- button:
    id: {button_id}
    width: 52
    height: 52
    radius: 26
    bg_color: ${{ui_inset}}
    pressed:
      bg_color: ${{ui_pressed}}
    checked:
      styles: style_tab_active
    on_click:
{ind(action, 6)}
    widgets:
      - label: {{ {label_prefix}text: "\\u{icon}", text_font: {MI}, align: CENTER }}
"""


def tab_btn(button_id: str, icon: str, text: str, tab: str, checked: bool) -> str:
    state = "    state:\n      checked: true\n" if checked else ""
    return f"""\
- button:
    id: {button_id}
    height: 44
    flex_grow: 1
    radius: 22
    bg_opa: TRANSP
{state}    checked:
      styles: style_tab_active
    on_click:
      - lambda: 'music_ui::select_tab("{tab}");'
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_main: CENTER
      flex_align_cross: CENTER
      flex_align_track: CENTER
      pad_column: 8
    widgets:
      - label: {{ text: "\\u{icon}", text_font: {MI} }}
      - label: {{ text: "{text}", text_font: font_sm }}
"""


def pill_btn(button_id: str, icon: str, text: str, style: str, pressed: str, action: str) -> str:
    return f"""\
- button:
    id: {button_id}
    styles: {style}
    height: 44
    width: 124
    hidden: true
    pressed:
      bg_color: ${{{pressed}}}
    on_click:
{ind(action, 6)}
    layout:
      type: FLEX
      flex_flow: ROW
      flex_align_main: CENTER
      flex_align_cross: CENTER
      flex_align_track: CENTER
      pad_column: 6
    widgets:
      - label: {{ text: "\\u{icon}", text_font: {MI} }}
      - label: {{ text: "{text}", text_font: font_sm }}
"""


page = f"""\
# Music: now playing (left) and the Music Assistant library (right). Logic in esphome/music_ui.h.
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
      width: 600
      height: 682
      radius: 48
      pad_all: 24
      scrollable: false
      widgets:
        # Speaker picker ("Playing on")
        - button:
            id: music_picker_btn
            x: 0
            y: 0
            width: 340
            height: 56
            radius: 28
            bg_color: ${{ui_inset}}
            pressed:
              bg_color: ${{ui_pressed}}
            on_click:
              - lambda: 'music_ui::open_picker();'
            widgets:
              - obj:
                  align: LEFT_MID
                  x: -8
                  width: 40
                  height: 40
                  radius: 20
                  bg_color: ${{ui_peach}}
                  bg_opa: COVER
                  border_width: 0
                  clickable: false
                  scrollable: false
                  widgets:
                    - label: {{ id: music_picker_icon, text: "\\uE32D", text_font: {MI}, align: CENTER }}
              - label:
                  text: "Playing on"
                  text_font: font_caption
                  text_color: ${{ui_muted}}
                  align: LEFT_MID
                  x: 42
                  y: -11
              - label:
                  id: music_picker_name
                  text: ""
                  text_font: font_sm
                  long_mode: DOT
                  width: 220
                  height: 24
                  align: LEFT_MID
                  x: 42
                  y: 10
              - label:
                  text: "\\uE5CF"
                  text_font: {MI}
                  text_color: ${{ui_muted}}
                  align: RIGHT_MID
                  x: 6
        # Album art
        - obj:
            styles: style_material_inset
            x: 0
            y: 72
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
        # Track info, shuffle and repeat
        - obj:
            x: 308
            y: 72
            width: 244
            height: 288
            bg_opa: TRANSP
            border_width: 0
            pad_all: 0
            scrollable: false
            layout:
              type: FLEX
              flex_flow: COLUMN
              flex_align_main: CENTER
              flex_align_cross: START
              flex_align_track: START
              pad_row: 4
            widgets:
              - label:
                  id: music_title_lbl
                  text: "Not playing"
                  text_font: font_lg
                  long_mode: DOT
                  width: 244
                  height: 42
              - label:
                  id: music_artist_lbl
                  text: ""
                  text_font: font_md
                  text_color: ${{ui_muted}}
                  long_mode: DOT
                  width: 244
                  height: 30
              - label:
                  id: music_album_lbl
                  text: ""
                  text_font: font_caption
                  text_color: ${{ui_muted}}
                  long_mode: DOT
                  width: 244
                  height: 22
              - obj:
                  width: 244
                  height: 72
                  bg_opa: TRANSP
                  border_width: 0
                  pad_all: 0
                  pad_top: 16
                  scrollable: false
                  layout:
                    type: FLEX
                    flex_flow: ROW
                    flex_align_cross: CENTER
                    pad_column: 12
                  widgets:
{ind(toggle_btn("music_shuffle_btn", "E043", '''- homeassistant.action:
    action: media_player.shuffle_set
    data:
      entity_id: ''' + ENTITY + '''
      shuffle: !lambda 'return std::string(music_ui::toggle_shuffle() ? "true" : "false");'
    on_error:
      - logger.log: {format: "media_player.shuffle_set failed: %s", args: ["error.c_str()"], level: WARN}'''), 20)}
{ind(toggle_btn("music_repeat_btn", "E040", '''- homeassistant.action:
    action: media_player.repeat_set
    data:
      entity_id: ''' + ENTITY + '''
      repeat: !lambda 'return music_ui::cycle_repeat();'
    on_error:
      - logger.log: {format: "media_player.repeat_set failed: %s", args: ["error.c_str()"], level: WARN}''', label_id="music_repeat_lbl"), 20)}
        # Seek
        - slider:
            id: music_progress
            x: 6
            y: 390
            width: 540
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
              - lambda: 'music_ui::seek_preview((int) x);'
            on_release:
              - if:
                  condition:
                    lambda: 'return music_ui::seek_begin((int) x);'
                  then:
                    - homeassistant.action:
                        action: media_player.media_seek
                        data:
                          entity_id: {ENTITY}
                          seek_position: !lambda 'return str_sprintf("%.1f", music_ui::seek_target());'
                        on_error:
                          - logger.log: {{format: "media_player.media_seek failed: %s", args: ["error.c_str()"], level: WARN}}
        - label:
            id: music_elapsed_lbl
            text: "--:--"
            text_font: font_caption
            text_color: ${{ui_muted}}
            width: 72
            y: 410
        - label:
            id: music_duration_lbl
            text: "--:--"
            text_font: font_caption
            text_color: ${{ui_muted}}
            width: 72
            text_align: RIGHT
            align: TOP_RIGHT
            y: 410
        # Transport
        - obj:
            y: 446
            width: 100%
            height: 100
            bg_opa: TRANSP
            border_width: 0
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_main: CENTER
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 32
            widgets:
{ind(round_btn("music_prev_btn", 76, "E045", "font_icons_lg", "ui_inset", ha("media_player.media_previous_track", "- lambda: 'music_ui::poll_soon(800);'")), 14)}
{ind(round_btn("music_play_btn", 100, "E037", "font_icons_lg", "ui_peach", ha("media_player.media_play_pause", "- lambda: 'music_ui::optimistic_play_pause();'"), "ui_peach_pressed", label_id="music_play_btn_lbl"), 14)}
{ind(round_btn("music_next_btn", 76, "E044", "font_icons_lg", "ui_inset", ha("media_player.media_next_track", "- lambda: 'music_ui::poll_soon(800);'")), 14)}
        # Volume
        - obj:
            y: 588
            width: 100%
            height: 46
            bg_opa: TRANSP
            border_width: 0
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 14
            widgets:
              - label: {{ text: "\\uE04D", text_font: {MI}, text_color: "${{ui_muted}}" }}
              - slider:
                  id: music_vol_slider
                  flex_grow: 1
                  height: 18
                  min_value: 0
                  max_value: 100
                  value: 35
                  on_value:
                    - lambda: 'music_ui::volume_preview((int) x);'
                  on_release:
                    - lambda: 'music_ui::volume_released((int) x);'
                    - homeassistant.action:
                        action: media_player.volume_set
                        data:
                          entity_id: {ENTITY}
                          volume_level: !lambda 'return x / 100.0f;'
                        on_error:
                          - logger.log: {{format: "media_player.volume_set failed: %s", args: ["error.c_str()"], level: WARN}}
              - label: {{ text: "\\uE050", text_font: {MI}, text_color: "${{ui_muted}}" }}
              - label:
                  id: music_vol_lbl
                  text: ""
                  text_font: font_sm
                  text_color: ${{ui_muted}}
                  text_align: RIGHT
                  width: 40
  # ---------- Library ----------
  - obj:
      styles: style_material_card
      x: 612
      y: 0
      width: 612
      height: 682
      radius: 48
      pad_all: 24
      scrollable: false
      widgets:
        # Tabs
        - obj:
            y: 0
            width: 320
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
{ind(tab_btn("music_tab_playlists", "E03D", "Playlists", "playlists", True), 14)}
{ind(tab_btn("music_tab_songs", "E405", "Songs", "songs", False), 14)}
        # Folder header: back, title, count, play / shuffle
        - obj:
            y: 66
            width: 100%
            height: 48
            bg_opa: TRANSP
            border_width: 0
            pad_all: 0
            scrollable: false
            layout:
              type: FLEX
              flex_flow: ROW
              flex_align_cross: CENTER
              flex_align_track: CENTER
              pad_column: 10
            widgets:
{ind(round_btn("music_lib_back", 44, "E5C4", MI, "ui_inset", "- lambda: 'music_ui::back();'", hidden=True), 14)}
              - label:
                  id: music_lib_title
                  text: "Playlists"
                  text_font: font_md
                  long_mode: DOT
                  max_width: 230
              - label:
                  id: music_lib_count
                  text: ""
                  text_font: font_caption
                  text_color: ${{ui_muted}}
              - obj:
                  flex_grow: 1
                  height: 1
                  bg_opa: TRANSP
                  border_width: 0
                  clickable: false
{ind(pill_btn("music_lib_playall", "E037", "Play", "style_prominent_btn", "ui_peach_pressed", "- lambda: 'music_ui::play_all(false);'"), 14)}
{ind(pill_btn("music_lib_shuffle", "E043", "Shuffle", "style_material_inset", "ui_pressed", "- lambda: 'music_ui::play_all(true);'"), 14)}
        # One scrolling list; rows (and its flex column layout) are added by music_ui.h.
        - obj:
            id: music_lib_list
            y: 126
            width: {LIST_W}
            height: 508
            bg_opa: TRANSP
            border_width: 0
            radius: 0
            pad_all: 0
            scrollable: true
            scroll_dir: VER
            scrollbar_mode: ACTIVE
        - label:
            id: music_lib_status
            text: "Loading"
            text_font: font_sm
            text_color: ${{ui_muted}}
            text_align: CENTER
            width: 100%
            align: CENTER
            y: 60
"""

overlay = f"""\
# Speaker picker for the Music page: online Music Assistant players, filled in by music_ui.h.
obj:
  id: music_spk_scrim
  x: 0
  y: 0
  width: 1280
  height: 800
  radius: 0
  bg_color: ${{ui_scrim}}
  bg_opa: 40%
  border_width: 0
  hidden: true
  scrollable: false
  on_click:
    - lambda: 'music_ui::close_picker();'
  widgets:
    - obj:
        styles: style_material_dialog
        x: 52
        y: 178
        width: 420
        height: SIZE_CONTENT
        radius: 28
        pad_all: 12
        pad_top: 16
        clickable: true
        scrollable: false
        layout:
          type: FLEX
          flex_flow: COLUMN
          pad_row: 4
        widgets:
          - label:
              text: "Music Assistant players"
              text_font: font_caption
              text_color: ${{ui_muted}}
              pad_left: 12
              pad_bottom: 4
          - obj:
              id: music_spk_list
              width: {SPK_W}
              height: SIZE_CONTENT
              bg_opa: TRANSP
              border_width: 0
              radius: 0
              pad_all: 0
              scrollable: false
          - label:
              id: music_spk_footer
              text: ""
              text_font: font_caption
              text_color: ${{ui_muted}}
              pad_left: 12
              pad_top: 6
              pad_bottom: 4
"""


def output_files():
    return {
        "page_3_music.yaml": generated(__file__, page),
        "overlay_music_speakers.yaml": generated(__file__, overlay),
    }


if __name__ == "__main__":
    write_files(output_files())

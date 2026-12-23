# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Build a host (SDL, headless) preview of the panel UI that snapshots every page to BMP.

Usage:
    python3 tools/ui/mock_companion.py &      # sample companion data on 127.0.0.1:8088 (needs companion/requirements.txt)
    python3 tools/ui/make_preview.py /tmp/guition-preview [light|dark] [peach|sage|lavender|sky|amber] [--companion-url URL]
    CPATH=/opt/homebrew/opt/openssl@3/include LIBRARY_PATH=/opt/homebrew/opt/openssl@3/lib \
        .venv-esphome/bin/esphome compile /tmp/guition-preview/preview.yaml
    # run .esphome/build/guition-preview/.pioenvs/guition-preview/program for ~25 s;
    # snapshots land in /tmp/guition-preview/.esphome/snapshots/guition-preview/
Needs Homebrew sdl2 and openssl@3.
"""
import argparse, datetime, os, pathlib, re, shutil

ACCENTS = ["peach", "sage", "lavender", "sky", "amber"]
COPIED_HEADERS = (
    "music_helpers.h",
    "theme_palette.h",
    "rail_stops.h",
    "panel_label.h",
    "home_light.h",
    "net_panel.h",
    "thread_panel.h",
    "htc_flip_clock.h",
    "p4_rtsp_cam.h",
    "sys_info.h",
    "weather_icons.h",
    "today_page.h",
    "clock_tools.h",
    "music_ui.h",
)
STUB_HEADERS = ("async_image.h", "async_http.h", "page_slide.h")

parser = argparse.ArgumentParser(description="Generate a headless SDL preview ESPHome config.")
parser.add_argument("out_dir", type=pathlib.Path, help="Output directory for preview YAML and headers")
parser.add_argument("theme", nargs="?", choices=("light", "dark"), default="light", help="Preview theme")
parser.add_argument("accent", nargs="?", choices=ACCENTS, default="peach", help="Preview accent colour")
parser.add_argument(
    "--companion-url",
    default=os.environ.get("COMPANION_URL", "http://127.0.0.1:8088"),  # tools/ui/mock_companion.py
    help="Companion base URL used for live preview JSON fetches (default: %(default)s)",
)
args = parser.parse_args()

src = pathlib.Path(__file__).resolve().parents[2] / "esphome"
out = args.out_dir
(out / "packages").mkdir(parents=True, exist_ok=True)
theme_dark = args.theme == "dark"
accent_idx = ACCENTS.index(args.accent)
for pattern in ("page_*.yaml", "overlay_*.yaml"):
    for f in (src / "packages").glob(pattern):
        shutil.copy(f, out / "packages" / f.name)
for f in ("homelab.yaml", "home_entities.yaml", "music_entities.yaml", "rail_board.yaml", "camera_live.yaml", "today.yaml"):
    shutil.copy(src / "packages" / f, out / "packages" / f)

# Settings > Thread scripts: no settings_open/coprocessor_update in the preview.
thr = (src/"packages/thread_settings.yaml").read_text()
thr = thr.replace("          if (!id(settings_open) || id(settings_section) != 6) return;\n", "")
thr = thr.replace("id(coprocessor_update).update_info.current_version", 'std::string("3.1.0")')
thr = thr.replace("            id(coprocessor_update).perform(true);\n", "")
(out/"packages/thread_settings.yaml").write_text(thr)

theme = (src/"packages/ui_theme_shell.yaml").read_text()
theme = theme.replace("  touchscreens:\n    - main_touch\n", "").replace("  rotation: 90\n", "")
theme = theme.replace("- voice_assistant.start:", "- logger.log: assist")
theme = theme.replace("- micro_wake_word.stop:", "- logger.log: wake word off")
(out/"packages/ui_theme_shell.yaml").write_text(theme)

main = (src/"guition-hub.yaml").read_text()
subs = main[main.index("substitutions:"):main.index("esphome:")]
subs = re.sub(r"companion_url: !secret \S+", f'companion_url: "{args.companion_url}"', subs)
subs = re.sub(r"rtsp_camera_password: !secret \S+", 'rtsp_camera_password: "preview"', subs)
middle = main[main.index("json:"):main.index("packages:")]
ontime = main[main.index("    on_time:"):main.index("json:")]
# Merge preview-only script stubs into the existing top-level `script:` block (no duplicate YAML key).
stub_scripts = """  - id: open_nightstand_manual
    then: []
  - id: close_nightstand
    then: []
  - id: open_settings
    then: []
  - id: close_settings
    then: []
  - id: open_conn_info
    then: []
  - id: close_conn_info
    then: []
  - id: assist_btn_tap
    then: []
  - id: assist_dismiss
    then: []
  - id: open_timer
    then: []
  - id: close_timer
    then: []
  - id: timer_dismiss
    then: []
  - id: timer_snooze_1m
    then: []
  - id: timer_start_local
    parameters: {seconds: int, name: std::string}
    then: []
  - id: timer_custom_step
    parameters: {delta: int}
    then: []
  - id: timer_custom_start
    then: []
  - id: timer_tab_select
    parameters: {tab: int}
    then: []
  - id: timer_sw_toggle
    then: []
  - id: timer_sw_lap
    then: []
  - id: timer_sw_reset
    then: []
  - id: conn_info_check_now
    then: []
  - id: refresh_all_data
    then: []
  - id: set_panel_brightness
    parameters: {pct: int}
    then: []
  - id: commit_panel_brightness
    then: []
  - id: night_time_step
    parameters: {end: bool, delta: int}
    then: []
  - id: settings_show_section
    parameters: {idx: int}
    then:
      - lambda: |-
          lv_obj_t *secs[] = {id(set_sec_0), id(set_sec_1), id(set_sec_2), id(set_sec_3), id(set_sec_4), id(set_sec_5), id(set_sec_6)};
          lv_obj_t *navs[] = {id(set_nav_0), id(set_nav_1), id(set_nav_2), id(set_nav_3), id(set_nav_4), id(set_nav_5), id(set_nav_6)};
          lv_obj_t *icons[] = {id(set_nav_i0), id(set_nav_i1), id(set_nav_i2), id(set_nav_i3), id(set_nav_i4), id(set_nav_i5), id(set_nav_i6)};
          lv_obj_t *labels[] = {id(set_nav_l0), id(set_nav_l1), id(set_nav_l2), id(set_nav_l3), id(set_nav_l4), id(set_nav_l5), id(set_nav_l6)};
          for (int i = 0; i < 7; i++) {
            lv_obj_set_hidden(secs[i], i != idx);
            if (i == idx) lv_obj_add_state(navs[i], LV_STATE_CHECKED); else lv_obj_remove_state(navs[i], LV_STATE_CHECKED);
            lv_obj_set_style_text_color(icons[i], lv_color_hex(i == idx ? ${ui_accent_ink} : ${ui_muted}), 0);
            lv_obj_set_style_text_color(labels[i], lv_color_hex(i == idx ? ${ui_accent_ink} : ${ui_ink}), 0);
          }
  # Network section: the real scripts drive radios; the preview shows net_panel.h's sample data.
  - id: net_show_view
    parameters: {view: int}
    then:
      - lambda: |-
          lv_obj_t *views[] = {id(net_v_0), id(net_v_1), id(net_v_2), id(net_v_3)};
          for (int i = 0; i < 4; i++) lv_obj_set_hidden(views[i], i != view);
          net_panel::refresh_info(id(net_hero_ssid), id(net_hero_sub), id(net_hero_chip_l), id(net_ov_wifi_sub));
          lv_label_set_text(id(net_ov_bt_sub), "On \u00b7 6 devices seen");
          net_panel::refresh_wifi(id(net_scan_i), id(net_scan_l), id(net_wifi_count), id(net_cur_i), id(net_cur_name),
                                  id(net_cur_sub), id(net_cur_chip), id(net_cur_chip_l));
          lv_obj_add_state(id(net_bt_sw), LV_STATE_CHECKED);
          lv_label_set_text(id(net_bts_i), "\uE047");
          lv_label_set_text(id(net_bts_l), "Stop");
          net_panel::refresh_bt(id(net_bt_count), true, true, true);
  - id: net_refresh
    then: []
  - id: net_bt_scan_pressed
    then: []
  - id: net_pw_close
    then: []
  - id: net_pw_submit
    then: []
  - id: set_panel_volume
    parameters: {pct: int}
    then: []
  - id: start_clean_mode
    then: []
  - id: settings_restart_pressed
    then: []
  - id: hide_assist_pill
    parameters: {delay_ms: int}
    then: []
  - id: reinit_touch
    then: []
  - id: nav_go_to_page
    parameters: {idx: int}
    then: []
"""
# The touch re-init and 60 fps slide compositor talk to real hardware; the host build uses stubs.
middle = re.sub(r"  - id: reinit_touch\n.*?(?=\n  - id: )", "", middle, flags=re.S)
middle = re.sub(r"  - id: nav_go_to_page\n.*?(?=\n  - id: )", "", middle, flags=re.S)
middle = middle.replace("script:\n", "script:\n" + stub_scripts, 1)

SHOT = str(out/"shot")
sample = """
      - delay: 4s
      - lvgl.tileview.select: {id: main_tileview, tile_id: tile_home}
      - lvgl.label.update: {id: topbar_clock, text: "14:24"}
      - lvgl.label.update: {id: topbar_temp, text: "23.2°"}
      # Home: feed sample HA states through the real sensors so the page's own wiring renders them.
      - lambda: |-
          id(ha_front_door).publish_state(false);
          id(ha_voc).publish_state(2); id(ha_pm25).publish_state(4);
          id(ha_vacuum_state).publish_state("docked"); id(ha_vacuum_battery).publish_state(100);
          id(ha_presence_living).publish_state(true); id(ha_in_bed).publish_state(false);
          const float temps[] = {23.2f, 20.1f, 21.4f, 19.0f, 22.0f};
          sensor::Sensor *ts[] = {id(ha_temp_1), id(ha_temp_2), id(ha_temp_3), id(ha_temp_4), id(ha_temp_5)};
          for (int i = 0; i < 5; i++) ts[i]->publish_state(temps[i]);
          const float hums[] = {48, 55, 45, 50};
          sensor::Sensor *hs[] = {id(ha_hum_1), id(ha_hum_2), id(ha_hum_3), id(ha_hum_4)};
          for (int i = 0; i < 4; i++) hs[i]->publish_state(hums[i]);
          id(ha_rad_1_action).publish_state("heating"); id(ha_rad_5_action).publish_state("heating");
          const char *modes[] = {"heat", "off", "heat", "off", "auto"};
          const float rt[] = {22.0f, 19.5f, 21.0f, 19.0f, 16.0f};
          text_sensor::TextSensor *ms[] = {id(ha_rad_1_mode), id(ha_rad_2_mode), id(ha_rad_3_mode), id(ha_rad_4_mode), id(ha_rad_5_mode)};
          sensor::Sensor *rs[] = {id(ha_rad_1_target), id(ha_rad_2_target), id(ha_rad_3_target), id(ha_rad_4_target), id(ha_rad_5_target)};
          for (int i = 0; i < 5; i++) { ms[i]->publish_state(modes[i]); rs[i]->publish_state(rt[i]); }
          id(ha_thermo_mode).publish_state("heat"); id(ha_thermo_action).publish_state("heating");
          id(ha_thermo_current).publish_state(20.6f); id(ha_thermo_target).publish_state(21.0f);
          binary_sensor::BinarySensor *ls[] = {id(ha_light_1_state), id(ha_light_2_state), id(ha_light_3_state),
              id(ha_light_4_state), id(ha_light_5_state), id(ha_light_6_state), id(ha_light_7_state),
              id(ha_light_8_state), id(ha_light_9_state)};
          const bool on[] = {true, false, false, false, false, false, true, false, true};
          id(ha_light_1_bri).publish_state("178"); id(ha_light_7_bri).publish_state("255");
          for (int i = 0; i < 9; i++) ls[i]->publish_state(on[i]);
          id(ha_energy_week).publish_state("2026-11-25=3.34,2026-11-26=0.43,2026-11-27=6.01,2026-11-28=4.75,2026-11-29=3.74,2026-11-30=2.31,2026-12-01=1.80");
          id(ha_light_6_state).publish_state(true); id(ha_light_6_bri).publish_state("90");
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_home.bmp"}
      - script.execute: open_rad_ctrl
      - delay: 500ms
      - snapshot.take: {id: main_display, filename: "%s_radiators.bmp"}
      - script.execute: close_rad_ctrl
      - lvgl.tileview.select: {id: main_tileview, tile_id: tile_today}
      - lambda: |-
          lv_label_set_text(id(today_clock), "14:24");
          lv_label_set_text(id(today_date), "Wednesday, 02 December");
          lv_label_set_text(id(today_greeting), "Good afternoon");
          today_page::apply(today_page::demo_json());
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_today.bmp"}
      - lambda: 'lv_obj_set_hidden(id(today_cal_popup), false);'
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_today_cal.bmp"}
      - lambda: |-
          lv_obj_set_hidden(id(today_cal_popup), true);
          lv_obj_set_hidden(id(today_todo_popup), false);
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_today_todo.bmp"}
      - lambda: |-
          lv_obj_set_hidden(id(today_todo_popup), true);
          today_page::apply(R"JSON({"wx":null,"gl":[{"i":"sunset","t":"Sunset 15:53","s":"Sunrise 07:48"}],"cal":{"n":0,"ev":[],"more":"","next":"Next: Standup, tomorrow 09:00"},"todo":{"open":0,"done":0,"it":[]},"nt":[]})JSON");
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_today_quiet.bmp"}
      - lambda: 'lv_obj_remove_state(id(tab_btn_today), LV_STATE_CHECKED);'
      - lvgl.tileview.select: {id: main_tileview, tile_id: tile_home}
      - lvgl.obj.update: {id: assist_pill, hidden: false, border_color: "${ui_lavender_deep}"}
      - lvgl.label.update: {id: assist_pill_status, text: "Thinking...", text_color: "${ui_lavender_deep}"}
      - lvgl.label.update: {id: assist_pill_text, text: "Turn on the kitchen lights"}
      - lvgl.widget.update: {id: assist_btn, bg_color: "${ui_peach_soft}"}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_assist.bmp"}
      - lvgl.obj.update: {id: assist_pill, hidden: true}
      - lvgl.widget.update: {id: assist_btn, bg_color: "${ui_card}"}
      - lvgl.tileview.select: {id: main_tileview, tile_id: tile_homelab}
      - delay: 5s
      - lambda: |-
          // Sample /api/homelab reply (NAS asleep, last storage snapshot 7 h ago) and plug readings.
          const long snap = id(ha_time).now().is_valid() ? (long) id(ha_time).now().timestamp - 7 * 3600 : 0;
          id(pve_apply).execute(200, str_sprintf(R"({"updated_at":0,"proxmox_cluster":{"configured":true,"nodes_online":3,"nodes_total":3,"cores":20,"cpu_pct":7.9,"ram_pct":69.3,"mem_used_gb":48.2,"mem_total_gb":69.5,"vms":{"running":5,"stopped":1},"lxc":{"running":8,"stopped":3}},"kubernetes":{"configured":true,"nodes":[],"ready_nodes":3,"total_nodes":3,"longhorn_healthy":17,"longhorn_degraded":0,"longhorn_faulted":0,"pods_running":80,"pods_failed":2,"last_backup_ts":%ld,"alerts_critical":0,"alerts_warning":4,"top_alert":"KubeJobFailed","talos_version":"1.14.5","k8s_version":"1.37.2"},"wan":{"configured":true,"down_mbps":0.3,"up_mbps":0.2,"uptime_s":1051200,"gateway_online":true,"gateway_delay_ms":9.1,"gateway_loss_pct":0.0},"adguard":{"queries_today":5034630,"blocked_today":434195,"blocked_pct":8.6,"protection_enabled":true,"primary_online":true,"backup_online":true,"avg_processing_ms":4.2},"synology":{"awake":false,"status":"SLEEPING","stats_ts":%ld,"volume1_used_tb":"0.2","volume1_total_tb":"1.0","volume2_used_tb":"10.3","volume2_total_tb":"53.7","avg_drive_temp_c":31.8,"warnings":""}})", snap - 3 * 3600, snap));
          id(ha_rack_power).publish_state(102.0f); id(ha_rack_energy).publish_state(1106.0f);
          id(ha_nas_power).publish_state(1.4f);
          id(ha_rack_power_day).publish_state("15|93,93,93,93,93,93,93,95,99,92,93,93,92,93,100,98,93,92,93,92,92,92,92,102");
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_homelab.bmp"}
      - lvgl.label.update: {id: music_title_lbl, text: "Weightless"}
      - lvgl.label.update: {id: music_artist_lbl, text: "Marconi Union"}
      - lvgl.label.update: {id: music_play_btn_lbl, text: "\\uE034"}
      - lambda: |-
          lv_slider_set_value(id(music_progress), 370, LV_ANIM_OFF);
          lv_label_set_text(id(music_elapsed_lbl), "1:23");
          lv_label_set_text(id(music_duration_lbl), "3:45");
      - lvgl.tileview.select: {id: main_tileview, tile_id: tile_music}
      - lambda: 'music_ui::reload();'
      - delay: 4s
      - snapshot.take: {id: main_display, filename: "%s_music.bmp"}
      - lambda: 'music_ui::select_tab("songs");'
      - delay: 2s
      - snapshot.take: {id: main_display, filename: "%s_music_songs.bmp"}
      - lambda: 'music_ui::select_tab("playlists");'
      - lvgl.tileview.select: {id: main_tileview, tile_id: tile_transit}
      - script.execute: rail_load
      - delay: 3s
      - snapshot.take: {id: main_display, filename: "%s_transit.bmp"}
      - script.execute: {id: rail_select, crs: "GTW", name: "Gatwick Airport"}
      - delay: 3s
      - snapshot.take: {id: main_display, filename: "%s_transit2.bmp"}
      - script.execute: rail_open_search
      - lambda: 'lv_textarea_set_text(id(rail_search_ta), "padd");'
      - delay: 2s
      - snapshot.take: {id: main_display, filename: "%s_search.bmp"}
      - script.execute: rail_close_search
      - script.execute: {id: rail_open_train, index: 0}
      - delay: 2s
      - snapshot.take: {id: main_display, filename: "%s_train.bmp"}
      - script.execute: rail_close_train
      - lvgl.label.update: {id: cam_door_val, text: "Closed"}
      - lvgl.label.update: {id: cam_stream_val, text: "Live · 8 fps"}
      - lvgl.label.update: {id: cam_badge_l, text: "LIVE"}
      - lvgl.obj.update: {id: cam_badge_dot, bg_color: "${ui_error}"}
      - lvgl.label.update: {id: cam_time_lbl, text: "14:24:31"}
      - lvgl.label.update: {id: cam_updated_lbl, text: "14:24:31"}
      - lambda: |-
          lv_obj_set_hidden(id(status_cam_dot), false);
          lv_obj_set_style_pad_left(id(status_pill), 12, 0);
          lv_obj_set_style_pad_right(id(status_pill), 12, 0);
      - lvgl.obj.update: {id: cam_time_pill, hidden: false}
      - lvgl.tileview.select: {id: main_tileview, tile_id: tile_cameras}
      - delay: 4s
      - snapshot.take: {id: main_display, filename: "%s_cameras.bmp"}
      - lambda: |-
          lv_label_set_text(id(set_nav_fw), "Firmware Dec  1 2026");
          lv_obj_add_state(id(set_dim_1), LV_STATE_CHECKED);
          lv_obj_add_state(id(set_dimact_0), LV_STATE_CHECKED);
          lv_obj_add_state(id(set_night_sw), LV_STATE_CHECKED);
          lv_obj_add_state(id(set_nact_0), LV_STATE_CHECKED);
          lv_obj_add_state(id(set_home_2), LV_STATE_CHECKED);
          lv_obj_add_state(id(set_theme_%d), LV_STATE_CHECKED);
          lv_label_set_text(id(set_theme_r%d), "\\uE837");
          lv_obj_add_state(id(set_nsc_0), LV_STATE_CHECKED);
          lv_obj_add_state(id(set_acc_%d), LV_STATE_CHECKED);
          lv_obj_set_hidden(id(set_acc_c%d), false);
          lv_obj_add_state(id(set_mic_sw), LV_STATE_CHECKED);
          lv_obj_add_state(id(set_ndark_sw), LV_STATE_CHECKED);
          lv_obj_add_state(id(set_ppa_sw), LV_STATE_CHECKED);
          lv_obj_add_state(id(set_pie_sw), LV_STATE_CHECKED);
          lv_label_set_text(id(set_p4_temp_val), "48.2 °C");
          lv_label_set_text(id(set_wifi_val), "-58 dBm");
          lv_label_set_text(id(set_wifi_ip), "192.168.1.x");
          lv_label_set_text(id(set_uptime_val), "3d 4h");
          lv_label_set_text(id(set_reset_val), "Reset: OTA update");
          lv_label_set_text(id(set_comp_val), "Online");
          lv_label_set_text(id(set_comp_sub), "42 ms");
          lv_label_set_text(id(set_fw_val), "ESPHome 2026.11.1 · LVGL 9.6");
          lv_label_set_text(id(set_fw_sub), "Built Dec  1 2026 12:00:00");
          lv_obj_set_hidden(id(settings_scrim), false);
      - script.execute: {id: settings_show_section, idx: 0}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_display.bmp"}
      - script.execute: {id: settings_show_section, idx: 1}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_appearance.bmp"}
      - script.execute: {id: settings_show_section, idx: 2}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_sound.bmp"}
      - script.execute: {id: settings_show_section, idx: 3}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_system.bmp"}
      - script.execute: {id: settings_show_section, idx: 4}
      - lambda: |-
          const auto in = sys_info::internal();
          const auto ps = sys_info::psram();
          const auto st = sys_info::storage();
          lv_label_set_text(id(set_mem_val), str_sprintf("%u of %u KB", (unsigned) (in.free / 1024U), (unsigned) (in.total / 1024U)).c_str());
          lv_bar_set_value(id(set_mem_bar), 37, LV_ANIM_OFF);
          lv_label_set_text(id(set_mem_sub), "Largest block 144 KB  \u00b7  min 98 KB");
          lv_label_set_text(id(set_psram_val), (sys_info::mb(ps.free) + " of " + sys_info::mb(ps.total)).c_str());
          lv_bar_set_value(id(set_psram_bar), 59, LV_ANIM_OFF);
          lv_label_set_text(id(set_psram_sub), "Lowest since boot 17.0 MB");
          lv_label_set_text(id(set_flash_val), ("Flash chip " + sys_info::mb(st.flash_size)).c_str());
          lv_label_set_text(id(set_fw_size_val), (sys_info::mb(st.app_used) + " of " + sys_info::mb(st.app_slot)).c_str());
          lv_bar_set_value(id(set_fw_size_bar), 74, LV_ANIM_OFF);
          lv_label_set_text(id(set_fw_size_sub), "Running from ota_0  \u00b7  74% of the update slot used");
          lv_label_set_text(id(set_nvs_val), "214 of 756 entries");
          lv_bar_set_value(id(set_nvs_bar), 28, LV_ANIM_OFF);
          lv_label_set_text(id(set_rot_val), "PPA \u00b7 172034 PPA / 0 CPU bands \u00b7 0 timeouts");
          lv_label_set_text(id(set_slide_val), "60 fps \u00b7 12 frames \u00b7 drag 4.1 ms");
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_advanced.bmp"}
      - lambda: 'lv_obj_scroll_to_y(id(set_sec_4), LV_COORD_MAX, LV_ANIM_OFF);'
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_advanced2.bmp"}
      - script.execute: {id: settings_show_section, idx: 5}
      - script.execute: {id: net_show_view, view: 0}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_network.bmp"}
      - script.execute: {id: net_show_view, view: 1}
      - delay: 1500ms
      - snapshot.take: {id: main_display, filename: "%s_settings_wifi.bmp"}
      - script.execute: {id: net_show_view, view: 2}
      - delay: 1500ms
      - snapshot.take: {id: main_display, filename: "%s_settings_bluetooth.bmp"}
      - script.execute: {id: net_show_view, view: 3}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_netinfo.bmp"}
      - script.execute: {id: settings_show_section, idx: 6}
      - script.execute: {id: thr_show_view, view: 0}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_thread.bmp"}
      - lambda: 'thread_panel::request_mode(thread_panel::MODE_BORDER);'
      - script.execute: thr_refresh
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_thread_br.bmp"}
      - lambda: 'thread_panel::request_mode(thread_panel::MODE_ROUTER);'
      - script.execute: {id: thr_show_view, view: 1}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_thread_nb.bmp"}
      - script.execute: {id: thr_show_view, view: 2}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_thread_det.bmp"}
      - script.execute: {id: thr_confirm_open, action: 1}
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_thread_leave.bmp"}
      - script.execute: thr_confirm_close
      - lambda: |-
          lv_label_set_text(id(net_pw_title), "Connect to \u201CGarden-AP\u201D");
          lv_label_set_text(id(net_pw_sub), net_panel::net_summary(1).c_str());
          lv_textarea_set_text(id(net_pw_ta), "sunflower");
          lv_obj_set_hidden(id(net_pw_sheet), false);
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_settings_wifi_password.bmp"}
      - lambda: |-
          lv_obj_set_hidden(id(net_pw_sheet), true);
          lv_obj_set_hidden(id(settings_scrim), true);
          lv_obj_set_hidden(id(nightstand_scrim), false);
          lv_obj_move_foreground(id(nightstand_scrim));
          lv_label_set_text(id(ns_out_temp_lbl), "8\u00B0");
          lv_label_set_text(id(ns_out_cond_lbl), weather_icons::name("partlycloudy"));
          lv_label_set_text(id(ns_weather_icon), weather_icons::glyph("partlycloudy", true));
          lv_obj_set_style_text_color(id(ns_weather_icon), lv_color_hex(0xF5CE8D), 0);
          lv_label_set_text(id(ns_date_lbl), "Wednesday, 02 Dec");
          lv_label_set_text(id(ns_indoor_lbl), "Living room  \u00B7  24.5\u00B0");
          lv_label_set_text(id(ns_door_lbl), "Front door  \u00B7  Closed");
          htc_flip_clock::set_time(18, 7, false);
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_nightstand.bmp"}
      - lambda: 'htc_flip_clock::set_light(true);'
      - delay: 1s
      - snapshot.take: {id: main_display, filename: "%s_nightstand_light.bmp"}
""".replace("%s", SHOT)
# The host clock keeps rewriting the top bar every minute; pin it to the sample time in every shot.
sample = re.sub(r"^(\s*)- snapshot\.take:", r'\1- lvgl.label.update: {id: topbar_clock, text: "14:24"}\n\1- snapshot.take:',
                sample, flags=re.M)
theme_choice = 1 if theme_dark else 0
sample = sample.replace("set_theme_%d", f"set_theme_{theme_choice}").replace("set_theme_r%d", f"set_theme_r{theme_choice}")
sample = sample.replace("set_acc_%d", f"set_acc_{accent_idx}").replace("set_acc_c%d", f"set_acc_c{accent_idx}")
theme_boot = """
      - lambda: |-
          theme_palette::install({${ui_bg}, ${ui_card}, ${ui_card_border}, ${ui_inset}, ${ui_pressed}, ${ui_track},
                                  ${ui_hairline}, ${ui_sage}, ${ui_sage_deep}, ${ui_lavender}, ${ui_lavender_pressed},
                                  ${ui_lavender_deep}, ${ui_peach}, ${ui_peach_pressed}, ${ui_peach_soft}, ${ui_ink},
                                  ${ui_muted}, ${ui_accent_ink}, ${ui_success}, ${ui_error}});
          theme_palette::apply(%s, %d);
          htc_flip_clock::install(id(ns_h_tile), id(ns_m_tile), id(font_flip_clock)->get_lv_font(), false);
          net_panel::init(id(net_wifi_list), id(net_bt_list), id(net_info_l), id(net_info_r),
                          {id(font_md)->get_lv_font(), id(font_sm)->get_lv_font(), id(font_material_icons)->get_lv_font()},
                          [](int) {});
          net_panel::demo();
          thread_panel::init(id(thr_nb_list), id(thr_kv_l), id(thr_kv_r),
                             {id(font_md)->get_lv_font(), id(font_sm)->get_lv_font(),
                              id(font_material_icons)->get_lv_font(), id(font_caption)->get_lv_font()});
          thread_panel::demo();
          today_page::init(
              {id(today_hourly), id(today_hourly_line)->obj, id(today_week),
               id(today_wx_icon), id(today_wx_temp), id(today_wx_cond), id(today_wx_sub), id(today_wx_note),
               {id(today_glance1), id(today_glance2), id(today_glance3)},
               {id(today_glance1_icon), id(today_glance2_icon), id(today_glance3_icon)},
               {id(today_glance1_title), id(today_glance2_title), id(today_glance3_title)},
               {id(today_glance1_sub), id(today_glance2_sub), id(today_glance3_sub)},
               id(today_cal_list), id(today_cal_empty), id(today_cal_next), id(today_cal_more),
               id(today_todo_list), id(today_todo_empty), id(today_todo_more),
               id(today_cal_pop_body), id(today_todo_pop_body), id(today_todo_pop_count), id(today_notif_row)},
              {id(font_caption)->get_lv_font(), id(font_sm)->get_lv_font(), id(font_md)->get_lv_font(),
               id(font_material_icons)->get_lv_font(), id(font_wx)->get_lv_font(), id(font_wx_drop)->get_lv_font()},
              [](const std::string &e, const std::string &u, bool d) { id(today_todo_set).execute(e, u, d); },
              [](const std::string &n) { id(today_notif_dismiss).execute(n); });
          clock_tools::init(
              {id(timer_btn), id(topbar_timer_icon), id(timer_live_pill), id(timer_live_icon), id(timer_live_lbl),
               id(timer_tab_btn_0), id(timer_tab_btn_1), id(timer_tab_view), id(sw_tab_view),
               id(timer_ring_card), id(timer_ring_title), id(timer_ring_time), id(timer_custom_lbl),
               id(timer_list), id(timer_empty), id(timer_notice),
               id(sw_time_lbl), id(sw_lap_cur_lbl), id(sw_toggle_btn), id(sw_toggle_icon), id(sw_toggle_lbl),
               id(sw_lap_btn), id(sw_reset_btn), id(sw_lap_list), id(sw_lap_empty)},
              {id(font_caption)->get_lv_font(), id(font_sm)->get_lv_font(), id(font_md)->get_lv_font(),
               id(font_lg)->get_lv_font(), id(font_material_icons)->get_lv_font()},
              {[]() {}, []() {}, []() {}, []() {}});
          music_ui::install(
              {id(music_album_art), id(music_title_lbl), id(music_artist_lbl), id(music_album_lbl),
               id(music_play_btn_lbl), id(music_progress), id(music_elapsed_lbl), id(music_duration_lbl),
               id(music_vol_slider), id(music_vol_lbl), id(music_shuffle_btn), id(music_repeat_btn),
               id(music_repeat_lbl), id(music_picker_name), id(music_picker_icon),
               id(music_lib_list), id(music_lib_title), id(music_lib_count), id(music_lib_back),
               id(music_lib_playall), id(music_lib_shuffle), id(music_lib_status),
               id(music_tab_playlists), id(music_tab_songs),
               id(music_spk_scrim), id(music_spk_list), id(music_spk_footer), 564, 394},
              {id(font_caption)->get_lv_font(), id(font_sm)->get_lv_font(), id(font_material_icons)->get_lv_font()},
              {[]() { return id(music_player).state; },
               [](const std::string &e, const std::string &n) { id(music_pick).execute(e, n); },
               []() { return lv_tileview_get_tile_active(id(main_tileview)) == id(tile_music); }},
              "${companion_url}", id(image_blank)->get_lv_image_dsc());""" % ("true" if theme_dark else "false", accent_idx)
sample = theme_boot + sample

y = subs + f"""
esphome:
  name: guition-preview
  build_flags:
    - -DLV_USE_COLOR_FILTER=1
    - -DLV_THEME_DEFAULT_TRANSITION_TIME=0
  includes:
""" + "".join(f"    - {h}\n" for h in (*COPIED_HEADERS, *STUB_HEADERS)) + f"""  on_boot:
    priority: -100
    then:{sample}
host:
logger:
  level: INFO
api:
# panel_settings.yaml (hardware-only) is not included; its screen-state globals are read by page guards.
globals:
  - id: panel_screen_off
    type: bool
    initial_value: 'false'
  - id: nightstand_open
    type: bool
    initial_value: 'false'
time:
  - platform: host
    id: ha_time
    timezone: "Europe/London"
{ontime}
display:
  - platform: sdl
    id: main_display
    headless: true
    update_interval: never
    auto_clear_enabled: false
    dimensions:
      width: 1280
      height: 800
switch:
  - platform: template
    id: mic_mute_switch
    optimistic: true
  - platform: template
    id: ppa_rotation_switch
    optimistic: true
  - platform: template
    id: pie_blend_switch
    optimistic: true
  - platform: template
    id: night_mode_switch
    optimistic: true
  - platform: template
    id: night_dark_switch
    optimistic: true
  - platform: template
    id: bt_enable_switch
    optimistic: true
  - platform: template
    id: bt_proxy_switch
    optimistic: true
  - platform: template
    id: rtsp_camera_switch
    optimistic: true
select:
  - {{platform: template, id: ui_theme_select, options: ["Light", "Dark", "Auto"], optimistic: true}}
  - {{platform: template, id: ui_accent_select, options: ["Peach", "Sage", "Lavender", "Sky", "Amber"], optimistic: true}}
  - {{platform: template, id: ns_clock_style_select, options: ["Dark", "Light"], optimistic: true}}
  - {{platform: template, id: autodim_select, options: ["Off", "2 min", "5 min", "15 min"], optimistic: true}}
  - {{platform: template, id: autodim_action_select, options: ["Dim", "Nightstand"], optimistic: true}}
  - {{platform: template, id: night_action_select, options: ["Dim", "Screen off", "Nightstand"], optimistic: true}}
  - {{platform: template, id: return_home_select, options: ["Never", "2 min", "5 min", "10 min"], optimistic: true}}
text_sensor:
  - {{platform: template, id: ha_sun_state}}
number:
  - {{platform: template, id: dim_level_number, min_value: 10, max_value: 50, step: 5, optimistic: true}}
{middle}
packages:
  homelab: !include packages/homelab.yaml
  home_entities: !include packages/home_entities.yaml
  music_entities: !include packages/music_entities.yaml
  rail_board: !include packages/rail_board.yaml
  today: !include packages/today.yaml
  camera_live: !include packages/camera_live.yaml
  ui_shell: !include packages/ui_theme_shell.yaml
  thread_settings: !include packages/thread_settings.yaml
"""
(out/"images").mkdir(exist_ok=True)
shutil.copy(src/"images/blank.png", out/"images/blank.png")
# The real async_image.h downloads with esp_http_client on Core 0; the host build gets a no-op stand-in,
# so radar, camera and album art stay on their blank placeholder in previews.
(out/"async_image.h").write_text("""#pragma once
#include <string>
#include "esphome/components/lvgl/lvgl_esphome.h"
namespace async_image {
enum class Slot : uint8_t { RADAR = 0, CAMERA = 1, ART = 2, COUNT = 3 };
inline void init() {}
inline bool has_ready() { return false; }
inline uint32_t fetch(Slot, const std::string &) { return 0; }
inline void start_stream(Slot, const std::string &) {}
inline void stop_stream() {}
struct StreamStats { bool active; bool connected; uint32_t frames; uint32_t last_frame_ms; uint32_t last_dec_us; bool hw_decode; };
inline StreamStats stream_stats() { return {false, false, 0, 0, 0, false}; }
inline const lv_image_dsc_t *take_ready(Slot, bool *out_failed = nullptr, bool *out_changed = nullptr,
                                        const uint32_t * = nullptr) {
  if (out_failed != nullptr) *out_failed = false;
  if (out_changed != nullptr) *out_changed = false;
  return nullptr;
}
inline const lv_image_dsc_t *take_ready_for(Slot slot, uint32_t, bool *out_failed = nullptr) {
  return take_ready(slot, out_failed);
}
}  // namespace async_image
""")
# Host stand-in for async_http.h: fetches real companion JSON synchronously via curl so previews populate live data.
(out/"async_http.h").write_text(r"""#pragma once
#include <cstdio>
#include <cstdlib>
#include <string>
namespace async_http {
enum class Slot : uint8_t { CAM_LIST = 0, PROXMOX = 1, RAIL_BOARD = 2, RAIL_SEARCH = 3, RAIL_TRAIN = 4, MUSIC_BROWSE = 5, HEALTH = 6, TODAY = 7,
                            MUSIC_NOW = 8, MUSIC_PLAYERS = 9, MUSIC_CMD = 10, COUNT = 11 };
struct HostSlot { bool ready{false}; int status{0}; std::string body; };
inline HostSlot *host_slots() { static HostSlot s[static_cast<size_t>(Slot::COUNT)]{}; return s; }
inline void init() {}
inline int8_t companion_state() { return 1; }
inline uint32_t last_ok_age_ms() { return 0; }
inline int32_t last_latency_ms() { return 12; }
inline std::string companion_version() { return ""; }
inline void fetch(Slot slot_id, const std::string &url, size_t = 16384, bool post = false) {
  std::string cmd = std::string("curl -sS --max-time 3 ") + (post ? "-X POST " : "") + "-w '\n%{http_code}' '" + url + "'";
  FILE *fp = popen(cmd.c_str(), "r");
  auto &slot = host_slots()[static_cast<size_t>(slot_id)];
  slot.body.clear(); slot.status = -1;
  if (fp != nullptr) {
    char buf[1024];
    while (size_t n = fread(buf, 1, sizeof(buf), fp)) slot.body.append(buf, n);
    pclose(fp);
    auto nl = slot.body.rfind('\n');
    if (nl != std::string::npos) {
      slot.status = std::atoi(slot.body.substr(nl + 1).c_str());
      slot.body.resize(nl);
    }
  }
  slot.ready = true;
}
inline bool has_ready() {
  for (size_t i = 0; i < static_cast<size_t>(Slot::COUNT); i++) if (host_slots()[i].ready) return true;
  return false;
}
inline bool take_ready(Slot slot_id, int &out_status, std::string &out_body) {
  auto &slot = host_slots()[static_cast<size_t>(slot_id)];
  if (!slot.ready) return false;
  out_status = slot.status; out_body = std::move(slot.body); slot.body.clear(); slot.ready = false;
  return true;
}
}  // namespace async_http
""")
(out/"page_slide.h").write_text("#pragma once\nnamespace page_slide { inline bool is_value_suppressed() { return false; } inline void cancel() {} }\n")
for header in COPIED_HEADERS:
    shutil.copy(src / header, out / header)
# Put the host clock at about 14:24 while the preview runs (compile + run take a few minutes), so live times
# (rail "Updated", homelab chart axes) match the sample data. A POSIX zone with an offset does that.
_lead = datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(minutes=int(os.environ.get("PREVIEW_LEAD_MIN", "3")))
_off = (14 * 60 + 24 - (_lead.hour * 60 + _lead.minute)) % (24 * 60)
y = y.replace('timezone: "Europe/London"', 'timezone: "<+%02d%02d>-%d:%02d"' % (_off // 60, _off % 60, _off // 60, _off % 60), 1)
(out/"preview.yaml").write_text(y)
print("ok")

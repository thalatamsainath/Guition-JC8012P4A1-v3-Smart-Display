# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Generate the Music Assistant page, speaker entities, and library browser.

Usage: python3 tools/ui/gen_music.py esphome/packages
"""
from _common import generated, id_array, write_files
from gen_music_page import SPEAKERS, output_files

N = SPEAKERS
ents = ", ".join(f'"${{music_speaker_{i}_entity}}"' for i in range(1, N + 1))
names = ", ".join(f'"${{music_speaker_{i}_name}}"' for i in range(1, N + 1))


def arr(field: str) -> str:
    return id_array("sp", f"_{field}", range(1, N + 1))


volume_sensors = "".join(
    f"""  - platform: homeassistant
    id: sp{i}_volume
    entity_id: ${{music_speaker_{i}_entity}}
    attribute: volume_level
    on_value:
      - script.execute: refresh_music_ui
"""
    for i in range(1, N + 1)
)

progress_sensors = "".join(
    f"""  - platform: homeassistant
    id: sp{i}_{field}
    entity_id: ${{music_speaker_{i}_entity}}
    attribute: {attr}
    on_value:
      - script.execute: refresh_progress
"""
    for i in range(1, N + 1)
    for field, attr in (("position", "media_position"), ("duration", "media_duration"))
)

meta_text_sensors = "".join(
    f"""  - platform: homeassistant
    id: sp{i}_{field}
    entity_id: ${{music_speaker_{i}_entity}}
"""
    + (f"    attribute: {attr}\n" if attr else "")
    + """    on_value:
      - script.execute: refresh_music_ui
"""
    for i in range(1, N + 1)
    for field, attr in (
        ("title", "media_title"),
        ("artist", "media_artist"),
        ("state", None),
        ("picture", "entity_picture"),
    )
)

pos_at_text_sensors = "".join(
    f"""  - platform: homeassistant
    id: sp{i}_pos_at
    entity_id: ${{music_speaker_{i}_entity}}
    attribute: media_position_updated_at
    on_value:
      - script.execute: refresh_progress
"""
    for i in range(1, N + 1)
)

y = f"""# Music Assistant wiring: {N} selectable speakers, one active at a time.
# Speakers are set in the substitutions at the top of guition-hub.yaml.

globals:
  - id: art_loaded_url
    type: std::string
    initial_value: '""'
  # fetch() sequence of the art request that may still land; 0 = none. Older answers are dropped.
  - id: art_want_seq
    type: uint32_t
    initial_value: '0'
  # Speaker whose artwork is on screen (-1 = the blank placeholder).
  - id: art_speaker
    type: int
    initial_value: '-1'
  - id: active_speaker
    type: int
    restore_value: true
    initial_value: '0'
  - id: music_picture
    type: std::string
    initial_value: '""'
  - id: art_fail_pic
    type: std::string
    initial_value: '""'
  - id: art_fail_ms
    type: uint32_t
    initial_value: '0'
  - id: music_speaker_entities
    type: std::array<const char *, {N}>
    initial_value: 'std::array<const char *, {N}>{{{ents}}}'

script:
  # Album art: debounced and fetched off-loop on Core 0 via async_image::fetch(). The artwork always belongs
  # to the speaker on screen: it goes blank when that speaker has nothing loaded or another speaker is picked,
  # and the 16 ms poll in guition-hub.yaml only applies the answer to the latest request (art_want_seq).
  - id: refresh_album_art
    mode: restart
    then:
      - delay: 150ms
      - lambda: |-
          const int a = std::clamp(id(active_speaker), 0, {N - 1});
          const std::string &pic = id(music_picture);
          if (pic.empty() || a != id(art_speaker)) {{
            id(art_want_seq) = 0;
            id(art_loaded_url).clear();
            id(art_speaker) = -1;
            const lv_image_dsc_t *blank = id(image_blank)->get_lv_image_dsc();
            if (lv_image_get_src(id(music_album_art)) != blank) lv_image_set_src(id(music_album_art), blank);
          }}
          if (pic.empty() || lv_tileview_get_tile_active(id(main_tileview)) != id(tile_music)) return;
          if (pic == id(art_fail_pic) && id(art_fail_ms) != 0 && (millis() - id(art_fail_ms) < 60000U)) return;
          const std::string url =
              std::string("${{companion_url}}/api/art.jpg?size=288&src=") + music_helpers::url_encode(pic);
          if (url == id(art_loaded_url)) return;
          id(art_loaded_url) = url;
          id(art_speaker) = a;
          id(art_want_seq) = async_image::fetch(async_image::Slot::ART, url);
          ESP_LOGD("music", "art fetch sp=%d seq=%u len=%u", a, static_cast<unsigned>(id(art_want_seq)),
                   static_cast<unsigned>(pic.size()));

  # Make speaker `index` the one the panel controls; move playback there if something is playing.
  - id: select_speaker
    parameters:
      index: int
    then:
      - if:
          condition:
            lambda: |-
              const int cur = std::clamp(id(active_speaker), 0, {N - 1});
              const int target = std::clamp(index, 0, {N - 1});
              std::array<text_sensor::TextSensor *, {N}> st = {arr('state')};
              const std::string &s = st[cur]->state;
              const bool transfer = target != cur && (s == "playing" || s == "buffering");
              ESP_LOGD("music", "select_speaker %d -> %d (state=%s, transfer=%d)", cur, target, s.c_str(), transfer ? 1 : 0);
              return transfer;
          then:
            - homeassistant.action:
                action: music_assistant.transfer_queue
                data:
                  entity_id: !lambda 'return std::string(id(music_speaker_entities)[std::clamp(index, 0, {N - 1})]);'
                  source_player: !lambda 'return std::string(id(music_speaker_entities)[std::clamp(id(active_speaker), 0, {N - 1})]);'
                  auto_play: "true"
                on_error:
                  - logger.log: {{format: "music_assistant.transfer_queue failed: %s", args: ["error.c_str()"], level: WARN}}
      - lambda: |-
          const int cur = std::clamp(id(active_speaker), 0, {N - 1});
          const int target = std::clamp(index, 0, {N - 1});
          if (target == cur) return;
          id(active_speaker) = target;
          id(art_want_seq) = 0;
          id(art_speaker) = -1;
          id(art_loaded_url).clear();
          id(art_fail_pic).clear();
          id(art_fail_ms) = 0;
          id(music_picture).clear();
          const lv_image_dsc_t *blank = id(image_blank)->get_lv_image_dsc();
          if (lv_image_get_src(id(music_album_art)) != blank) lv_image_set_src(id(music_album_art), blank);
      - script.execute: refresh_music_ui

  # Coalesce bursts: HA sends one update per attribute per speaker, often a dozen at once.
  - id: refresh_music_ui
    mode: restart
    then:
      - delay: 150ms
      - lambda: |-
          using panel_label::set_text;
          const int a = std::clamp(id(active_speaker), 0, {N - 1});
          static const char *const names[] = {{{names}}};
          lv_obj_t *buttons[] = {id_array("spk_btn_", "", range(1, N + 1))};
          for (int i = 0; i < {N}; ++i) lv_obj_set_state(buttons[i], LV_STATE_CHECKED, i == a);
          text_sensor::TextSensor *titles[] = {arr('title')};
          text_sensor::TextSensor *artists[] = {arr('artist')};
          text_sensor::TextSensor *states[] = {arr('state')};
          text_sensor::TextSensor *pictures[] = {arr('picture')};
          sensor::Sensor *volumes[] = {arr('volume')};
          const auto &title = titles[a]->state;
          const auto &artist = artists[a]->state;
          const auto &st = states[a]->state;
          const bool offline = st.empty() || st == "off" || st == "unavailable" || st == "unknown";
          const bool has_media = !offline && (st == "playing" || st == "paused" || st == "buffering" || !title.empty());
          set_text(id(music_title_lbl), (!has_media || title.empty()) ? "Not playing" : title);
          set_text(id(music_artist_lbl), (!has_media || artist.empty()) ? std::string("Ready on ") + names[a] : artist);
          set_text(id(music_play_btn_lbl), st == "playing" ? "\\uE034" : "\\uE037");
          const float volume = volumes[a]->state;
          if (std::isfinite(volume) && !lv_obj_has_state(id(music_vol_slider), LV_STATE_PRESSED)) {{
            lv_slider_set_value(id(music_vol_slider), static_cast<int>(std::clamp(volume, 0.0f, 1.0f) * 100), LV_ANIM_OFF);
          }}
          const std::string pic = has_media ? pictures[a]->state : std::string();
          static int log_sp = -1;
          static std::string log_st, log_pic;
          if (a != log_sp || st != log_st || pic != log_pic) {{
            log_sp = a;
            log_st = st;
            log_pic = pic;
            ESP_LOGD("music", "ui sp=%d state='%s' title='%s' pic='%s'", a, st.c_str(), title.c_str(), pic.c_str());
          }}
          const bool fail_cool = !pic.empty() && pic == id(art_fail_pic) && id(art_fail_ms) != 0 &&
                                 (millis() - id(art_fail_ms) < 60000U);
          if (pic != id(music_picture) ||
              (!pic.empty() && !fail_cool && (a != id(art_speaker) || id(art_loaded_url).empty())) ||
              (pic.empty() && (id(art_speaker) != -1 || !id(art_loaded_url).empty()))) {{
            if (pic != id(music_picture)) {{
              id(art_fail_pic).clear();
              id(art_fail_ms) = 0;
            }}
            id(music_picture) = pic;
            id(refresh_album_art).execute();
          }}
      - script.execute: refresh_progress

  # HA only reports media_position when the player state changes (play/pause/seek/track), together with
  # media_position_updated_at. Elapsed = position + (now - updated_at) while playing; refreshed every second.
  - id: refresh_progress
    then:
      - lambda: |-
          std::array<sensor::Sensor *, {N}> pos = {arr('position')};
          std::array<sensor::Sensor *, {N}> dur = {arr('duration')};
          std::array<text_sensor::TextSensor *, {N}> at = {arr('pos_at')};
          std::array<text_sensor::TextSensor *, {N}> st = {arr('state')};
          std::array<text_sensor::TextSensor *, {N}> titles = {arr('title')};
          const int a = std::clamp(id(active_speaker), 0, {N - 1});
          const auto &s = st[a]->state;
          const bool offline = s.empty() || s == "off" || s == "unavailable" || s == "unknown";
          const bool has_media = !offline && (s == "playing" || s == "paused" || s == "buffering" || !titles[a]->state.empty());
          const float d = dur[a]->state;
          if (!has_media || std::isnan(d) || d <= 0) {{
            lv_bar_set_value(id(music_progress), 0, LV_ANIM_OFF);
            panel_label::set_text(id(music_elapsed_lbl), "--:--");
            panel_label::set_text(id(music_duration_lbl), "--:--");
            return;
          }}
          float e = std::isnan(pos[a]->state) ? 0 : pos[a]->state;
          auto now = id(ha_time).now();
          if (st[a]->state == "playing" && now.is_valid()) {{
            const int64_t t = music_helpers::parse_iso_utc(at[a]->state);
            if (t > 0) e += (float) (now.timestamp - t);
          }}
          e = std::max(0.0f, std::min(e, d));
          lv_bar_set_value(id(music_progress), (int32_t) (e * 1000 / d), LV_ANIM_OFF);
          panel_label::set_text(id(music_elapsed_lbl), music_helpers::mmss(e));
          panel_label::set_text(id(music_duration_lbl), music_helpers::mmss(d));

sensor:
{volume_sensors}
{progress_sensors}
text_sensor:
{meta_text_sensors}{pos_at_text_sensors}
interval:
  - interval: 1s
    then:
      - if:
          condition:
            lambda: |-
              if (id(panel_screen_off) || id(nightstand_open) ||
                  lv_tileview_get_tile_active(id(main_tileview)) != id(tile_music)) return false;
              std::array<text_sensor::TextSensor *, {N}> st = {arr('state')};
              return st[std::clamp(id(active_speaker), 0, {N - 1})]->state == "playing";
          then:
            - script.execute: refresh_progress
"""
if __name__ == "__main__":
    write_files({**output_files(), "music_entities.yaml": generated(__file__, y)})

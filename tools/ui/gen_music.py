# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0

"""Generate the Music page, its speaker picker and the Music Assistant wiring (music_entities.yaml).

The speaker list comes from Music Assistant through the companion at runtime; the panel only remembers
which player was picked last. Logic lives in esphome/music_ui.h.

Usage: python3 tools/ui/gen_music.py esphome/packages
"""
from _common import generated, write_files
from gen_music_page import output_files

y = """# Music Assistant wiring for the Music page. The panel controls one player at a time, picked in the
# speaker picker from Music Assistant's online players (see esphome/music_ui.h).

text:
  # "media_player.entity|Display name" of the picked player, kept across reboots.
  - platform: template
    id: music_player
    internal: true
    mode: text
    optimistic: true
    restore_value: true
    max_length: 120
    initial_value: "${music_default_player}"

script:
  # Switch the panel to another player; if music is playing, move the queue there.
  - id: music_pick
    parameters:
      entity: std::string
      name: std::string
    then:
      - if:
          condition:
            lambda: 'return music_ui::is_playing() && !music_ui::entity().empty() && music_ui::entity() != entity;'
          then:
            - homeassistant.action:
                action: music_assistant.transfer_queue
                data:
                  entity_id: !lambda 'return entity;'
                  source_player: !lambda 'return music_ui::entity();'
                  auto_play: "true"
                on_error:
                  - logger.log: {format: "music_assistant.transfer_queue failed: %s", args: ["error.c_str()"], level: WARN}
      - text.set:
          id: music_player
          value: !lambda 'return entity + "|" + name;'
      - lambda: 'music_ui::selection_changed();'

interval:
  # Progress every half second and the now-playing poll (every 2 s) while the Music page is on screen.
  - interval: 500ms
    then:
      - if:
          condition:
            lambda: |-
              return !id(panel_screen_off) && !id(nightstand_open) &&
                     lv_tileview_get_tile_active(id(main_tileview)) == id(tile_music);
          then:
            - lambda: 'music_ui::tick();'
"""
if __name__ == "__main__":
    write_files({**output_files(), "music_entities.yaml": generated(__file__, y)})

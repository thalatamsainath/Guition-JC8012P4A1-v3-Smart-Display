# Customising

## Entities

Most changes only need the `substitutions:` block at the top of `esphome/guition-hub.yaml` (see
[install-panel.md](install-panel.md#3-your-entities)).

## Generated pages

Four pages are written by small Python generators, because their layouts repeat a lot of nearly identical
widgets. **Edit the generator, not the generated YAML.** Generated files say so in their first line.

| Generator | Writes |
|---|---|
| `tools/ui/gen_home.py` | `page_1_home.yaml`, `home_entities.yaml`: rooms, tiles, chips, heating, energy |
| `tools/ui/gen_homelab.py` | `page_2_homelab.yaml` |
| `tools/ui/gen_music.py` (+ `gen_music_page.py`) | `page_3_music.yaml`, `music_entities.yaml`, `music_browser.yaml` |
| `tools/ui/gen_rail_page.py` | `page_4_transit_weather.yaml`, `rail_board.yaml` |

```sh
python3 tools/ui/gen_home.py esphome/packages           # regenerate
python3 tools/ui/gen_home.py esphome/packages --check   # fail if the checked-in YAML is out of date
```

They need Python 3.9 or newer and nothing else. For the Home page, the `DEVICES` table (icon and kind per tile)
and the `ROOMS` list (which tiles go in which room card, and where) at the top of `gen_home.py` are where you
change the number of rooms and tiles.

## Theme

The light / dark / auto theme and the five accent colours (peach, sage, lavender, sky, amber) are applied at
draw time by `esphome/theme_palette.h`, so there is one set of widget styles. When you add UI:

- Style widgets with the light palette substitutions from `packages/ui_theme_shell.yaml` (`${ui_bg}`,
  `${ui_card}`, `${ui_ink}`, `${ui_peach}`, ...). The filter maps them to the dark palette and the chosen accent.
- A colour that is not one of those palette values is drawn as-is in both themes.

## Pages and overlays

`guition-hub.yaml` lists the packages. Each page is `packages/page_N_*.yaml` and each pop-up or full-screen
overlay is `packages/overlay_*.yaml`. Pages are tiles of one LVGL `tileview`. If you add or remove a page, also
update the tile list passed to `page_slide::install(...)` in `on_boot` and the navigation bar in
`ui_theme_shell.yaml`.

## Pixel-exact preview on your computer

`tools/ui/make_preview.py` builds the same UI for ESPHome's SDL host platform. It runs headless and saves a BMP of
every page, so you can check layout changes without flashing:

```sh
python3 tools/ui/mock_companion.py &                              # sample data on 127.0.0.1:8088
python3 tools/ui/make_preview.py /tmp/guition-preview             # or: ... dark sage
esphome compile /tmp/guition-preview/preview.yaml
# run the built program (path printed by the compile) for about a minute;
# snapshots land in /tmp/guition-preview/.esphome/snapshots/guition-preview/
```

`mock_companion.py` runs the real companion with canned upstream data (train boards, a music library, a camera
list), so the Music, Transit and Cameras pages have something to show. It needs the companion's requirements
installed. Home Assistant states are fed by the preview script itself, and its clock is set to 14:24 to match
the sample data. Run the program within a few minutes of generating the preview, or set `PREVIEW_LEAD_MIN`.

The preview needs SDL2 (and on macOS Homebrew's `openssl@3`, see the script header). Images that come from the
network (radar, camera frames, album art) are blank in the preview.

## Performance notes

`docs/performance-experiments.md` records every rendering experiment on this board: what helped (SRAM draw
buffer, PSRAM execution, PPA, borderless cards, the snapshot-based page slide) and what didn't. Read it before
changing LVGL buffer sizes, the rotation path or the cache settings in `packages/hardware_jc8012p4a1_v3.yaml`.

Benchmark buttons are available by uncommenting `benchmark:` under `packages:` in `guition-hub.yaml`.

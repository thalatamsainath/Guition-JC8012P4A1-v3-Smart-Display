# Guition Homelab Hub

A wall-mounted smart-home and homelab dashboard for the **Guition JC8012P4A1 v3**, a 10.1" ESP32-P4 touch panel.
The firmware is plain **ESPHome + native LVGL** (no web view, no SquareLine export). A small **companion** service
(FastAPI, run as a Home Assistant add-on or a Docker container) does the heavy lifting: images, train boards,
homelab stats and live camera video.

<p align="center">
  <img src="docs/preview/today.png" width="90%" alt="Today page">
</p>

## Screenshots

Every page and the main overlays, rendered from this firmware with the host preview build
([details](docs/customising.md#pixel-exact-preview-on-your-computer)) using sample data.

| | |
|:---:|:---:|
| <img src="docs/preview/today.png" alt="Today page"><br>**Today**: weather, calendar, to-do, notifications | <img src="docs/preview/home.png" alt="Home page"><br>**Home**: rooms, lights, heating, energy |
| <img src="docs/preview/homelab.png" alt="Homelab page"><br>**Homelab**: Proxmox, Kubernetes, NAS, DNS, network | <img src="docs/preview/music.png" alt="Music page"><br>**Music**: Music Assistant player and library |
| <img src="docs/preview/transit.png" alt="Transit page"><br>**Transit**: live departures for any UK station | <img src="docs/preview/cameras.png" alt="Cameras page"><br>**Cameras**: live view and snapshots (the preview can't show video, so the frame is empty) |
| <img src="docs/preview/radiators.png" alt="Radiators pop-up"><br>Radiators pop-up (hold the room list) | <img src="docs/preview/train.png" alt="Train details"><br>Train details with every calling point |
| <img src="docs/preview/settings.png" alt="Settings"><br>Settings | <img src="docs/preview/nightstand.png" alt="Nightstand clock"><br>Nightstand flip clock |

## Features

Six swipeable pages at 1280×800, with page slides and finger-tracking drags at 60 fps:

| Page | What it shows |
|---|---|
| **Today** | Weather now, hourly and weekly (with a rain radar behind the radar button), calendar, to-do lists, Home Assistant notifications, the next train at commute times, sunrise/sunset |
| **Home** | Clock and greeting, room temperatures and radiators, status chips (door, presence, weather, air quality), 3×3 light/switch tiles (long-press a light for brightness, colour temperature and colour), heating, robot vacuum, weekly energy chart, now playing |
| **Homelab** | Health tiles for Proxmox (CPU/RAM, nodes, VM/LXC counts), Kubernetes via Prometheus, Synology (wake / shut down, storage), OPNsense WAN, AdGuard Home (with pause), rack power |
| **Music** | Music Assistant: album art, transport, seek and volume, a picker for any Music Assistant speaker, scrolling playlist/library browser |
| **Transit** | UK National Rail departures (Rail Data Marketplace / Darwin, or Realtime Trains) for any station, with on-screen station search, disruption banner and per-train stop lists |
| **Cameras** | Live MJPEG from Scrypted (ffmpeg on the companion, optional Intel VAAPI; hardware JPEG decode on the P4), snapshots, camera switcher |

And around them:

- **Settings**: display (brightness, auto-dim), light / dark / auto theme with five accent colours, sound and voice,
  Wi-Fi scan and join, Bluetooth proxy, system info and maintenance.
- **Voice Assist** with on-device wake word (`micro_wake_word`) through the onboard ES8311 mic and speaker.
- **Timer and stopwatch** from the top bar or by voice (Assist timers, plus an optional stopwatch intent, see
  [docs/home-assistant.md](docs/home-assistant.md#5-voice-stopwatch-optional)).
- **Doorbell pop-up**: a ring wakes the screen and opens the live front-door camera, then goes back to where it
  was if nobody touches it. Home Assistant can open it for other events too (see
  [docs/home-assistant.md](docs/home-assistant.md#4-doorbell-pop-up-and-chime-optional)).
- **Nightstand mode**: a split-flap flip clock with weather, shown at night or by tapping the top-bar clock.
- **Onboard camera** as an RTSP stream (MIPI-CSI + hardware H.264), off until you switch it on.
- **Thread router / border router** on the onboard ESP32-C6 (*experimental, opt-in*, see [docs/thread.md](docs/thread.md)).

Everything the panel shows comes from Home Assistant or the companion, so a page you don't use just stays empty.
Nothing talks to a cloud service except the ones you configure (train data, radar tiles).

## How it fits together

```text
Proxmox, Prometheus, OPNsense, ──┐
AdGuard, Synology, UpSnap        │
National Rail (Darwin / RTT) ────┼──▶ Companion (FastAPI, :8088) ──────────────┐  JSON, JPEG, MJPEG
RainViewer + CARTO tiles ────────┤    HA add-on or Docker container            │
Scrypted cameras ────────────────┘          ▲ REST sensors, websocket          ▼
                                     Home Assistant ◀── ESPHome native API ── Guition panel
                                     (lights, climate, Music Assistant,        (ESP32-P4 + C6)
                                      Assist pipeline, calendars, to-do)
```

- The **panel** talks to Home Assistant over the ESPHome native API, and fetches images and JSON straight from
  the companion over HTTP on a separate core so the UI never blocks.
- The **companion** reads your homelab services and Home Assistant, renders the radar, transcodes cameras and
  caches everything for the panel.
- **Home Assistant** gets a few REST sensors from the companion (homelab stats) and an energy template sensor.

## Hardware

| | |
|---|---|
| Board | Guition **JC8012P4A1 v3** (ESP32-P4 rev 3.x, 32 MB PSRAM, 16 MB flash) with ESP32-C6 for Wi-Fi/BLE/802.15.4 |
| Display | 10.1" 800×1280 MIPI-DSI, run in landscape (rotated 90° in firmware) |
| Touch | GSL3670 |
| Audio | ES8311 codec, onboard mic and speaker |
| Clock | Epson RX8025T with a CR1220 coin cell, so the time is right at boot before Wi-Fi is up |
| Power | USB-C, **5 V / 2 A or better** (weak supplies cause brown-outs) |

This config targets the v3 board (ESP32-P4 rev 3.x). Earlier revisions are untested.

## Installation

You need Home Assistant, ESPHome **2026.9.1 or newer** (developed against 2026.11.1), and somewhere to run the
companion (the Home Assistant OS add-on is easiest).

1. **[Companion](docs/install-companion.md)**: install the add-on (or Docker container) and fill in the services
   you have.
2. **[Home Assistant](docs/home-assistant.md)**: add the REST sensors, the energy sensor and (optionally) the
   doorbell automation.
3. **[Panel firmware](docs/install-panel.md)**: set your secrets and entity IDs, flash over USB once, then OTA.

Then see [docs/customising.md](docs/customising.md) to change pages, tiles and the theme, and
[docs/troubleshooting.md](docs/troubleshooting.md) if something misbehaves.

## Repository layout

```text
esphome/                 Panel firmware
  guition-hub.yaml       Entry point: substitutions (your entities) and the package list
  packages/              One YAML package per page, overlay and feature
  *.h                    C++ helpers: rotation, page slides, async image/HTTP workers, theme, Today page, ...
  components/openthread  ESPHome openthread component with hosted-radio support (Thread, optional)
  idf_components/        ESP-IDF openthread port override (Thread, optional)
companion/               FastAPI companion: app/, tests/, Dockerfile, add-on manifest (config.yaml)
homeassistant/           HA packages: REST sensors, energy template, example automation
tools/ui/                Generators for the Home, Music, Rail and Homelab pages, and the host preview build
tools/c6_thread_rcp/     Reproducible build of the C6 Thread co-processor image (optional)
tools/version.sh         Keeps the panel and add-on versions in step with VERSION
docs/                    Install guides, performance log, upstream bug write-ups
```

## Development

```sh
# Companion unit tests
cd companion && pip install -r requirements.txt && PYTHONPATH=. python -m unittest discover -s tests

# Regenerate (or --check) the generated page YAML
python3 tools/ui/gen_home.py esphome/packages --check

# Check the panel config
esphome config esphome/guition-hub.yaml
```

The design notes behind the firmware, including every performance experiment that did and didn't work (full-screen
redraw went from 264 ms to about 47 ms), are in [docs/performance-experiments.md](docs/performance-experiments.md).
[docs/customising.md](docs/customising.md) covers the generators and the pixel-exact host preview.

Versioning: one number for the panel and the add-on, in [VERSION](VERSION). Change it with `tools/version.sh set X.Y.Z`.

## License

[Apache License 2.0](LICENSE) for the code in this repository, except for the third-party parts listed in
[NOTICE](NOTICE), which keep their own licenses (the ESP-IDF openthread port is Apache-2.0 by Espressif; the
ESPHome openthread component follows ESPHome's licensing; the bundled UK station list is ODbL-1.0).

This is a personal project, not affiliated with Guition, Espressif, ESPHome or Home Assistant.

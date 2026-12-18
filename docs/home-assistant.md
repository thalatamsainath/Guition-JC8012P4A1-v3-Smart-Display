# Home Assistant setup

The panel reads most of its state straight from Home Assistant over the ESPHome native API (lights, climate,
media players, sensors). Home Assistant needs a few extra pieces from this repo.

## 1. Enable packages

If you don't use packages yet, add this to `configuration.yaml`:

```yaml
homeassistant:
  packages: !include_dir_named packages
```

and create a `packages/` folder next to it.

## 2. Homelab buttons (REST commands)

Copy [`homeassistant/rest_commands.yaml`](../homeassistant/rest_commands.yaml) to `packages/guition_commands.yaml`.
The Homelab page's Synology wake / shut down and AdGuard pause / resume buttons call these.

- They point at the add-on (`http://local-guition-companion:8088`). With the Docker deploy, replace that with
  `http://<docker-host-ip>:8088`.
- If you set `companion_api_key`, uncomment the `X-API-Key` headers and add `companion_api_key` to `secrets.yaml`.

Restart Home Assistant (or reload REST commands) and check that the `rest_command.guition_*` actions exist.

The panel fetches the Homelab, Today and Rail data from the companion directly, so it needs no REST sensors.
[`homeassistant/rest_sensors.yaml`](../homeassistant/rest_sensors.yaml) is optional: add it only if you want the
homelab numbers as Home Assistant entities (for history or your own dashboards). Its Proxmox sensors are named
after the hosts in the companion's `proxmox_hosts` (`pve1`, `pve2`, `pve3` in the examples).

## 3. Energy chart and rack power (optional)

[`homeassistant/guition_energy.yaml`](../homeassistant/guition_energy.yaml) builds two template sensors:

- `sensor.guition_energy_week`: daily kWh for the Home page's 7-day chart, from a long-term statistic (the
  example uses `glow_statistics:electricity_consumption`; use whatever your Energy dashboard uses, e.g.
  `sensor.electricity_meter_energy`).
- `sensor.guition_rack_power_day`: 24 h of rack power for the Homelab page, from a smart plug
  (`sensor.rack_plug_power` in the example).

Copy it to `packages/guition_energy.yaml`, change the two source IDs, then reload template entities (Developer
tools → YAML).

## 4. Doorbell pop-up and chime (optional)

**Pop-up.** Set `doorbell_entity` in `esphome/guition-hub.yaml` to your doorbell's binary sensor (with Scrypted
that's the doorbell's "Binary state" sensor, on for about 15 s per ring) and `doorbell_camera` to the companion
camera to show. A ring wakes the screen, closes any pop-up or the Nightstand, and opens the Cameras page live on
that camera. Left untouched, the panel goes back to the page and dim / off / Nightstand state it was in; a touch
keeps the camera open. Only an off → on change counts, so restarts and reconnects don't pop it up.

Two settings show up on the panel's device in Home Assistant: **Doorbell Pop-up** (on/off) and **Doorbell Pop-up
Time** (15–300 s, default 60). To open the camera for other events, such as person detection, call the
`esphome.guition_homelab_hub_show_camera` action with `camera`, `seconds` and `title` (empty values use the
doorbell camera, and "Front door").

**Chime.** [`homeassistant/automations.yaml`](../homeassistant/automations.yaml) plays a chime on the panel's
speaker when the doorbell rings. Set your own trigger entity and put a `chime.mp3` in `config/www/`.

## 5. Voice stopwatch (optional)

Voice timers ("set a timer for 5 minutes", "pause the timer", "cancel the timer") work out of the box: the
panel tells Assist it supports timers, and they show on the panel's timer dialog.

For the stopwatch and for stopping a ringing timer by voice, add two files:

- [`homeassistant/voice_stopwatch.yaml`](../homeassistant/voice_stopwatch.yaml) → `packages/guition_voice_stopwatch.yaml`
- [`homeassistant/custom_sentences/en/guition_stopwatch.yaml`](../homeassistant/custom_sentences/en/guition_stopwatch.yaml)
  → `custom_sentences/en/guition_stopwatch.yaml`

Then restart Home Assistant. The intents call the panel's `esphome.guition_homelab_hub_stopwatch_*` actions, so
if you renamed the device (`device_name`), change that prefix to match.

## 6. Add the panel

After the first flash ([install-panel.md](install-panel.md)), Home Assistant discovers the panel. Add it with
the `api_encryption_key` from your `esphome/secrets.yaml`, then:

- **Allow it to perform actions**: Settings → Devices & services → ESPHome → the panel → Configure → *Allow the
  device to perform Home Assistant actions*. The light tiles, heating, music and vacuum controls need this.
- **Voice**: pick an Assist pipeline for the panel on its device page. If you use an LLM conversation agent,
  turn on *Prefer handling commands locally* so "turn off the kitchen lights" is handled by Home Assistant itself.

## Network and firewall

If the panel sits on its own VLAN, allow:

| From | To | Port | Why |
|---|---|---|---|
| Home Assistant | panel | 6053/tcp | ESPHome native API (HA connects to the panel) |
| panel | companion | 8088/tcp | JSON, radar, camera and album-art images |
| panel | Home Assistant | 8123/tcp (or your HA port) | Media and TTS audio for the speaker |
| panel | Music Assistant | 8095/tcp | Album art served by Music Assistant |
| companion | your homelab services | their ports | Proxmox 8006, OPNsense, AdGuard, Synology 5001, Prometheus, Scrypted |

mDNS (or a DHCP reservation) makes discovery and OTA updates easier.

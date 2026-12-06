# Guition Companion (Home Assistant add-on)

The companion serves the Guition panel's data: homelab status, trains, the Today page, the Music library,
the radar image and live camera MJPEG. As an add-on, Home Assistant installs, updates and restarts it.

## Install (local add-on)

1. In Home Assistant, install the **Terminal & SSH** (or Advanced SSH & Web Terminal) add-on and add your
   public key (Configuration > `authorized_keys`, and port 22 under Network).
2. From the repo root: `tools/deploy_ha_addon.sh homeassistant.local` (copies this folder to `/local_apps/guition_companion`, or `/addons` on older releases).
3. Settings > Apps (Add-ons on older releases) > store > ⋮ > **Check for updates**. **Guition Companion** appears under
   *Local add-ons*. Install it.
4. Fill in the **Configuration** tab (same settings as the Docker `.env`, in lower case), then start it.
5. Point the panel and Home Assistant at it:
   - panel `esphome/secrets.yaml`: `companion_base_url: "http://<home-assistant-ip>:8088"`, then reflash.
   - Firewall: if the panel is on its own VLAN, allow it to reach Home Assistant on port 8088.
   - Home Assistant: `homeassistant/rest_commands.yaml` (and optional `rest_sensors.yaml`) already uses
     the add-on's hostname (`local-guition-companion:8088`).

To update later, run `tools/version.sh set X.Y.Z[-betaN]` if you want Home Assistant to offer a version bump
as an update, run the deploy script again, then **Rebuild** (or **Update**) the add-on.

## Configuration notes

- **ha_token**: leave blank. The add-on then talks to Home Assistant through the Supervisor with its own
  token. Set a long-lived token only if you want the companion to act as your user.
- **ha_base_url**: still needed for album art (Music Assistant covers come from the HA host's ports).
- **List options** (`proxmox_hosts`, `scrypted_cameras`, `scrypted_streams`, `today_calendars`,
  `today_todo_lists`): one `name=value` (or entity id) per entry.
- Blank text options fall back to the built-in defaults.
- **Live camera**: the add-on requests `/dev/dri/renderD128`, so with an Intel GPU passed through to the
  Home Assistant VM ffmpeg decodes and scales on the GPU (`ffmpeg_hwaccel: auto` falls back to the CPU
  otherwise; the log line "ffmpeg started (hwaccel=...)" says which). For the lightest load, point
  `scrypted_streams` at the camera's substream (Scrypted > camera > Rebroadcast) set to about 896x512, 15 fps.

## Docker deploy

The same folder still deploys with `docker compose` (see `compose.yaml` and `.env.example`). Run only one
of the two at a time, or give them different ports.

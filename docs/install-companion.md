# Installing the companion

The companion is a small FastAPI service that the panel and Home Assistant read from. It serves:

| Endpoint | Used by | What |
|---|---|---|
| `/api/today` | panel | Weather, calendar, to-do, notifications and at-a-glance lines for the Today page |
| `/api/proxmox`, `/api/homelab` | panel, HA | Proxmox, Kubernetes (Prometheus), Synology, OPNsense, AdGuard |
| `/api/rail/board`, `/api/rail/train`, `/api/stations` | panel | Departure boards, train details, station search |
| `/api/radar.jpg` | panel | Rain radar image sized for the Today card |
| `/api/cameras`, `/api/camera/{name}.jpg`, `/api/camera/{name}/live.mjpeg` | panel | Scrypted snapshots and live view |
| `/api/art.jpg`, `/api/music/*` | panel | Album art and the Music Assistant library browser |
| `POST /api/actions/*` | panel (via HA) | Pause/resume AdGuard, shut down / wake the NAS |
| `/healthz` | everyone | Health check |

Every integration is optional: leave its settings blank and that part of the panel just stays empty.

Run it **one** of two ways.

## Option A: Home Assistant OS add-on (recommended)

Home Assistant then installs, restarts and watches it, and it can use the Supervisor's token to read Home
Assistant (no long-lived token needed).

1. In Home Assistant install **Terminal & SSH** (or *Advanced SSH & Web Terminal*), add your public key to
   `authorized_keys` and enable port 22.
2. From a clone of this repo, copy the add-on across:

   ```sh
   tools/deploy_ha_addon.sh homeassistant.local
   # extra ssh options go after the host, e.g.
   tools/deploy_ha_addon.sh 192.168.1.10 -i ~/.ssh/id_ed25519
   ```

   It copies `companion/` to `/local_apps/guition_companion` (or `/addons` on older releases).
3. **Settings → Apps** (*Add-ons* on older releases) → store → ⋮ → **Check for updates**. *Guition Companion*
   shows up under *Local apps*. Install it.
4. Fill in the **Configuration** tab (see [Settings](#settings) below) and start it. The log should end with
   `Uvicorn running on http://0.0.0.0:8088`.
5. Check it from your computer: `curl http://homeassistant.local:8088/healthz`.

The add-on's URL for the panel is `http://<home-assistant-ip>:8088`. Inside Home Assistant (REST sensors) it is
`http://local-guition-companion:8088`.

To update later, run the deploy script again and press **Rebuild** on the add-on page (or bump `version` in
`companion/config.yaml` so Home Assistant offers it as an update).

The add-on is built for `amd64` only (it bundles ffmpeg and the Intel VAAPI driver for the camera live view).

## Option B: Docker Compose

Any Linux host on your LAN with Docker:

```sh
cd companion
cp .env.example .env      # then edit .env
docker compose up -d --build
curl http://localhost:8088/healthz
```

The panel then uses `http://<docker-host-ip>:8088`. For hardware video decode, `compose.yaml` passes through
`/dev/dri` (with `group_add` for the video and render groups). Remove both if the host has no Intel GPU.

Run only one of the two (add-on or Docker) at a time, or give them different ports.

## Settings

The add-on options and the Docker `.env` are the same settings: lower case in the add-on (`ha_token`), upper case
in `.env` (`HA_TOKEN`). In the add-on, list options take one entry per line. In `.env` they are comma-separated.
[`.env.example`](../companion/.env.example) has a comment on every setting. The main groups:

### Home Assistant (Today, Music)

| Setting | |
|---|---|
| `ha_base_url` | Your Home Assistant URL, e.g. `http://192.168.1.10:8123`. Needed for album art even in the add-on |
| `ha_token` | Long-lived access token (profile → Security). Leave blank in the add-on to use the Supervisor |
| `today_weather_entity` | Weather entity for the Today page. Blank: the first `weather.*` |
| `today_calendars`, `today_todo_lists` | Entities to show. Blank: all of them |
| `music_browse_entity` | Any Music Assistant `media_player` (the Music page's library browser) |

### Trains (UK)

| Setting | |
|---|---|
| `train_provider` | `raildata` (Rail Data Marketplace, recommended) or `rtt` (Realtime Trains) |
| `raildata_api_key` | Free: sign up at [raildata.org.uk](https://raildata.org.uk), subscribe to *Live Departure Board*, copy the consumer key |
| `rtt_station_crs` | Your default station's three-letter code (e.g. `PAD`). The panel can search any station |
| `today_train_crs`, `today_train_windows` | Station and times for the Today page's "next train" line |

### Radar

| Setting | |
|---|---|
| `radar_lat`, `radar_lon` | Centre of the radar map (defaults to central London) |
| `radar_basemap_key` | Free CARTO basemap key ([carto.com/basemaps/apikey](https://carto.com/basemaps/apikey)). Without one the map has a watermark |

### Homelab

| Setting | |
|---|---|
| `proxmox_hosts`, `proxmox_api_token` | `name=https://host:8006` per node and a read-only API token (`user@realm!tokenid=uuid`) |
| `prometheus_url` | kube-prometheus-stack (or any Prometheus with node-exporter and kube-state-metrics) |
| `opnsense_url`, `opnsense_api_key`, `opnsense_api_secret` | WAN throughput and gateway status |
| `adguard_primary_url`, `adguard_backup_url`, `adguard_username`, `adguard_password` | Stats and the pause button |
| `synology_host`, `synology_username`, `synology_password` | Storage stats and shut-down (admin account without 2FA) |
| `upsnap_url`, `upsnap_device_id`, ... | Wake the NAS through [UpSnap](https://github.com/seriousm4x/UpSnap) |

### Cameras (Scrypted)

| Setting | |
|---|---|
| `scrypted_cameras` | `name=snapshot_url` per camera. In Scrypted: enable the Webhook extension on the camera, create a *Camera* webhook, and use the local base URL + `/takePicture` |
| `scrypted_streams` | `name=rtsp_url` per camera for the live view (Scrypted → camera → Rebroadcast). A substream around 896×512 at 15 fps is plenty |
| `camera_live_fps`, `camera_live_quality`, `ffmpeg_hwaccel` | Live-view frame rate, JPEG quality and `auto` / `vaapi` / `none` |

### Security

`companion_api_key`: when set, the `POST` action endpoints need an `X-API-Key` header. `/api/music/play` stays open so
the panel can queue tracks without the key. Uncomment the matching
headers in `homeassistant/rest_commands.yaml` (and `rest_sensors.yaml` if you use it). The companion is meant for your LAN only. Don't
expose port 8088 to the internet.

## Running the tests

```sh
cd companion
python3 -m venv .venv && . .venv/bin/activate
pip install -r requirements.txt
PYTHONPATH=. python -m unittest discover -s tests -v
```

# Troubleshooting

## Flashing

**The uploader can't connect over USB.** Use the port marked **USB_UART**. Unplug, hold **BOOT**, plug back in,
release BOOT, retry. Some USB-C cables are charge-only.

**The panel reboots or the screen flickers under load.** Usually power. Use a 5 V / 2 A or better supply and a
short cable. Laptop ports often can't feed the backlight, Wi-Fi and speaker at once.

**It went back to the old firmware after an OTA.** It was reset (or lost power) before the new build was marked
good. Flash again and leave it alone for a minute.

**Build error about `esp_hosted` or the co-processor firmware.** The C6 image has to match the ESP-Hosted
version your ESPHome release uses. When an ESPHome update bumps ESP-Hosted, update the `url:` and `sha256:` in
`packages/hardware_jc8012p4a1_v3.yaml` from
[the official manifest](https://esphome.github.io/esp-hosted-firmware/manifest/esp32c6.json).

## Touch

**Touch stops working after a software restart or OTA.** The GSL touch controller doesn't always come back from
a soft reset with the stock init. The firmware re-initialises it a few seconds after boot. If touch still doesn't
respond, call the `esphome.<device>_reinit_touch` action from Home Assistant.
If touch works at all, **Settings → Re-init touch** on the panel does the same thing.

## Display

**The UI freezes and the panel resets every so often.** ESPHome's own PPA rotation could block forever on this
board (write-up in `docs/upstream/ppa-rotation-hang/`). The firmware replaces it with a guarded PPA path and a
CPU fallback. If you still see freezes, turn off the **PPA Rotation** switch (CPU only) and check the **Display
Rotation** sensor for timeouts.

**Colours flash light for a moment when switching to dark mode.** Any new widget styled with a colour that isn't
from the palette won't be remapped. See [customising.md](customising.md#theme).

## Data

**A page is empty.** Check the companion first:

```sh
curl http://<companion>:8088/healthz
curl http://<companion>:8088/api/today
```

Then make sure the panel can reach the companion's port (VLAN firewall) and that `companion_base_url` in
`secrets.yaml` is right. The companion's log (add-on *Log* tab, or `docker logs guition-companion`) names the
service that failed.

**Homelab tiles stay at zero.** The panel reads them from `/api/homelab` on the companion: check that URL
returns data. The Kubernetes tile needs `prometheus_url`.

**Homelab buttons do nothing.** Copy `homeassistant/rest_commands.yaml` into Home Assistant (see
[home-assistant.md](home-assistant.md#2-homelab-buttons-rest-commands)) and check its URLs point at the companion.

**Album art is missing.** Set `ha_base_url` on the companion, and allow the panel to reach Music Assistant's
port 8095.

**Live camera is slow or stutters.** Point `scrypted_streams` at a substream (~896×512, 15 fps). With an Intel
GPU, the companion log line `ffmpeg started (hwaccel=vaapi)` confirms hardware decode.

## Voice

**The wake word never triggers.** Check the **Wake Word Detection** sensor (it should say `Listening`) and that
the mic isn't muted (hold the Assist button to toggle mute).

**Assist answers "I can't control that".** The pipeline is sending everything to an LLM agent. Turn on *Prefer
handling commands locally* in the pipeline settings.

## Logs

```sh
esphome logs esphome/guition-hub.yaml --device guition-homelab-hub.local
```

Logs stream over the API, so USB isn't needed. The panel also serves a live screenshot at
`http://<panel>/screen.jpg` (web server login `admin` / `ota_password`).

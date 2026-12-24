# Installing the panel firmware

## What you need

- A Guition **JC8012P4A1 v3** and a USB-C cable that carries data.
- A **5 V / 2 A** (or better) USB-C supply for everyday use.
- **ESPHome 2026.9.1 or newer**: the ESPHome Device Builder add-on in Home Assistant, or the CLI
  (`pip install esphome`). Developed and tested with 2026.11.1.
- The [companion](install-companion.md) running somewhere the panel can reach.

The first build downloads ESP-IDF and the fonts and takes 10–20 minutes. Later builds are much faster.

## 1. Get the files into ESPHome

**CLI:** clone this repository and work in `esphome/`.

**Device Builder add-on:** copy the *contents* of `esphome/` (the YAML, the `.h` files, `packages/`, `images/`,
`components/` and `idf_components/`) into Home Assistant's `/config/esphome/` folder, keeping the folder
structure. `guition-hub.yaml` then shows up as a device.

## 2. Secrets

Copy `esphome/secrets.yaml.example` to `esphome/secrets.yaml` (or merge it into the Device Builder's secrets) and
fill it in:

| Key | |
|---|---|
| `api_encryption_key` | `openssl rand -base64 32`. Home Assistant asks for it when you add the panel. OTA uses it too |
| `ota_password` | Password for the panel's web server (user `admin`) and, by default, its RTSP camera |
| `ap_password` | Password for the fallback hotspot `Guition-Hub-Setup` |
| `companion_base_url` | e.g. `http://192.168.1.10:8088` (add-on) or `http://<docker-host>:8088` |
| `thread_tlv` | Only for Thread ([thread.md](thread.md)). Any placeholder is fine otherwise |

Never commit `secrets.yaml`. It is in `.gitignore`.

## 3. Your entities

Open `esphome/guition-hub.yaml`. The `substitutions:` block at the top names every Home Assistant entity the
panel uses:

- **Rooms** (`temp_N_entity`, `hum_N_entity`, `rad_N_entity`): temperature and humidity sensors and each room's
  radiator `climate` entity. `temp_1` also drives the top bar and the Nightstand clock.
- **Status chips**: front door contact, air quality (VOC / PM2.5), presence, bed occupancy, weather.
- **Doorbell** (`doorbell_entity`, `doorbell_camera`): the doorbell sensor and the camera its pop-up shows.
- **Tiles** (`light_N_name`, `light_N_entity`): 1–7 are dimmable lights (long-press for the light pop-up), 8–9
  switches, 10 a script.
- **Heating and energy**: thermostat, rack and NAS plugs, the template sensors from
  [home-assistant.md](home-assistant.md).
- **Music** (`music_default_player`): the Music Assistant speaker to start on, as `entity_id|Name`. The Music
  page's picker lists every Music Assistant speaker, so you don't list them here.

An entity that doesn't exist just shows as unavailable, so you can start with a few and fill in the rest later.
To change the *number* of rooms or tiles, or their labels and icons, see [customising.md](customising.md).

The time zone (`Europe/London`) is set in two places: under `time:` in `guition-hub.yaml`, and under `time:` for the
onboard clock chip in `packages/hardware_jc8012p4a1_v3.yaml`. Change both to yours.

## 4. First flash over USB

1. Connect the board's **USB_UART** port to your computer.
2. Build and upload:

   ```sh
   esphome run esphome/guition-hub.yaml
   ```

   and pick the serial port (`/dev/cu.usbserial-*` on macOS, `/dev/ttyUSB*` or `/dev/ttyACM*` on Linux, `COMx`
   on Windows).
3. If the uploader can't connect, unplug the cable, **hold BOOT** while plugging it back in, release BOOT and
   try again.

With the Device Builder add-on: **Install → Manual download → Factory format**, then flash the `.bin` from your
computer with [ESPHome Web](https://web.esphome.io).

## 5. Wi-Fi

After the first boot the panel has no Wi-Fi credentials. Either:

- use **ESPHome Web → Connect → Configure Wi-Fi** while it's still on USB (Improv Serial), or
- join the `Guition-Hub-Setup` hotspot (password `ap_password`) and pick your network in the captive portal.

You can also scan and join networks later from **Settings → Network** on the panel itself.

On the first boot with Wi-Fi the panel may update the ESP32-C6's ESP-Hosted firmware to the version this ESPHome
release expects. That takes a minute. Leave it powered.

## 6. Add it to Home Assistant

Home Assistant discovers the panel (ESPHome integration). Add it with your `api_encryption_key`, and turn on
**Allow the device to perform Home Assistant actions** (see [home-assistant.md](home-assistant.md#6-add-the-panel)).

## Updates

After the first flash everything goes over Wi-Fi:

```sh
esphome run esphome/guition-hub.yaml --device guition-homelab-hub.local
```

**Leave the panel alone for about a minute after an OTA.** The new firmware is only marked good once it has run
for a while, so a reset or power cut before that can roll back to the previous build.

The panel shows a full-screen progress overlay during updates.

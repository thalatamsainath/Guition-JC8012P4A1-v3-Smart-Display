# Thread on the onboard ESP32-C6 (experimental)

The panel can join your Thread network as a **router** (it extends the mesh) or act as a **border router**,
using the board's own ESP32-C6. You don't need a dongle. It is off by default because it needs a custom C6
firmware image and an ESP-IDF build, and it is newer and less tested than the rest of the project.

## How it works

- The **ESP32-P4** runs the OpenThread stack (ESPHome's `openthread` component, extended in
  `esphome/components/openthread/`).
- The **ESP32-C6** is the 802.15.4 radio (an OpenThread RCP). It keeps doing Wi-Fi and Bluetooth for the P4 as
  before (ESP-Hosted).
- The two talk spinel over the existing SDIO link. That transport is only in ESP-IDF master so far, so
  `esphome/idf_components/openthread/` backports it to the ESP-IDF version ESPHome uses (5.5.x).

**Thread Mode** (a select in Home Assistant, and **Settings → Thread** on the panel) switches between *Router*,
*Border router* and *Off* at runtime. Router is the default.

## Requirements

- ESPHome **2026.11.x** (the IDF override must match its ESP-IDF version, 5.5.6). With any other ESP-IDF
  version the build stops with an error naming both versions; `idf_components/openthread` then needs
  refreshing. See its README.
- To build the C6 image: git, CMake, Ninja and **Python 3.11+** (ESP-IDF master needs it). About 3 GB of disk
  for ESP-IDF.
- Your Thread network's **active dataset** (Home Assistant → Settings → Devices & services → Thread → ⓘ on the
  preferred network → *Active dataset TLVs*).
- Working IPv6 on the LAN between Home Assistant and the panel (for border-router mode and Matter).

## 1. Build the C6 image

```sh
tools/c6_thread_rcp/build.sh --setup-idf   # first time: clones ESP-IDF master at a pinned commit into ~/esp/esp-idf-master
tools/c6_thread_rcp/build.sh               # builds and copies esphome/firmware/guition_c6_thread_rcp.bin
```

The build is reproducible: the script checks the result against `tools/c6_thread_rcp/image.sha256`, so a
mismatch means something in your toolchain differs. Set `IDF_PATH` to use another ESP-IDF location. The image is
ESP-Hosted 3.1.0 (Wi-Fi + BLE) plus the OpenThread RCP, trimmed to fit the C6's 1.5 MB update slot.

## 2. Turn it on in the firmware

1. In `esphome/packages/hardware_jc8012p4a1_v3.yaml`, under `update: - platform: esp32_hosted`, comment out the
   stock `url:` / `sha256:` lines and uncomment the Thread `path:` / `sha256:` lines.
2. In `esphome/guition-hub.yaml`, uncomment `thread: !include packages/thread_router.yaml` under `packages:`.
3. Put your dataset in `secrets.yaml` as `thread_tlv: "0e08..."`. It contains the network key, so keep it secret.
4. Build and flash the panel as usual.

## 3. Install the C6 image

The Thread image reports the same version as the stock one, so it is never installed automatically. Press
**Install Thread C6 Firmware** (Home Assistant, device configuration) or use **Settings → Thread → Reinstall C6
firmware** on the panel. It takes about a minute, then the panel reconnects.

**Settings → Thread** should then show the panel as a router (or leader, on a new network), with its neighbours.

## Going back

Swap the stock `url:` / `sha256:` lines back in, comment out the `thread:` package, flash, and press the same
install button to put the stock C6 image back.

## Known limitations

- Border routing pauses while Wi-Fi is down and resumes when it returns.
- Tested on one home network alongside an existing border router. Reports from other setups are welcome.
- The panel uses noticeably more RAM with Thread on (the OpenThread message pool lives in PSRAM).

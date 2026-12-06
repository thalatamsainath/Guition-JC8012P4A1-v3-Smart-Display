# ESPHome `openthread` component override (Guition hub)

Local override of ESPHome 2026.x's `esphome/components/openthread` component for the Guition JC8012P4A1 (ESP32-P4 + hosted ESP32-C6).

## Custom patches vs upstream ESPHome

- **`radio: esp32_hosted`** (`__init__.py`, `openthread_esp.cpp`): Adds the `ESP32_HOSTED` RCP option (`RADIO_MODE_TRANSPORT` over ESP-Hosted SDIO to the onboard C6), enables `idf_components/openthread` for custom Spinel transport, probes `esp_hosted_openthread_rcp_query` before `esp_openthread_init()` so stock C6 firmware fails cleanly without aborting, and registers Spinel RCP failure and compatibility callbacks.
- **Runtime `border_routing` switch** (`openthread.h`, `openthread.cpp`, `openthread_esp.cpp`): Allows switching between Router and Border router modes (and pausing/resuming on Wi-Fi backbone drops) via `otBorderRoutingSetEnabled()` without calling `esp_openthread_border_router_deinit()`.
- **Backbone netif watch hook** (`openthread_esp.cpp`): Preserves the Wi-Fi STA lwIP `netif` index and `ff02::2` MLD membership across hosted Wi-Fi restarts so `libopenthread_br`'s prebuilt socket keeps sending RS/RA.
- **Zephyr support trimmed**: `openthread_zephyr.cpp` was removed as this override targets ESP32-IDF only.

## Use and license

Loaded by `packages/thread_router.yaml` as a local external component. It is only used when Thread is enabled
(see `docs/thread.md`).

Upstream: https://github.com/esphome/esphome/tree/dev/esphome/components/openthread. ESPHome's licensing
applies to these files (C/C++: GPL-3.0, Python: MIT); see `NOTICE` at the repository root.

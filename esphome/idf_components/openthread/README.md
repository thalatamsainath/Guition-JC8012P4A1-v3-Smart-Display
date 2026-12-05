# ESP-IDF `openthread` component override (Guition hub)

ESP-IDF 5.5.6's `components/openthread` port files, plus the OpenThread **custom spinel transport**
backported from ESP-IDF master (`CONFIG_OPENTHREAD_RADIO_SPINEL_CUSTOM`). ESP-Hosted 3.1.0 needs it to
carry spinel over the existing P4 <-> C6 SDIO link (`ESP_HOSTED_HOST_FEAT_OPENTHREAD`), so the onboard
ESP32-C6 can be the Thread radio.

- Only Espressif's port layer lives here (~700 KB). The OpenThread core (`openthread/`) and the prebuilt
  `lib/` come from the ESP-IDF install the build uses (`${IDF_PATH}/components/openthread`), see
  `OT_IDF_DIR` in `CMakeLists.txt` and the `srcs_*.cmake` files.
- Host side only: the RCP side (`CONFIG_OPENTHREAD_RCP_CUSTOM`) is built separately for the C6.
- Taken from master: `src/spinel/esp_radio_spinel_custom.cpp`, `private_include/esp_radio_spinel_custom.hpp`,
  `private_include/esp_openthread_transport_priv.h`, `include/esp_openthread_transport.h`, and the matching
  hunks in `Kconfig`, `esp_openthread_types.h`, `esp_openthread_radio_spinel.cpp`, `esp_openthread_state.c`,
  `esp_openthread_common_macro.h`, `openthread-core-esp32x-ftd-config.h` and `srcs_ftd_mtd.cmake`.
- Drop this override once ESPHome ships an ESP-IDF release that has `OPENTHREAD_RADIO_SPINEL_CUSTOM`.
- It must match the ESP-IDF version ESPHome builds with (5.5.6 today). Re-copy and re-apply when that changes.

# ESP-IDF `openthread` component override (Guition hub)

Minimal override of ESP-IDF 5.5.6's `components/openthread` port layer (~16 files instead of 85). All unmodified port sources, headers, linker fragments, OpenThread core (`openthread/`), and prebuilt `lib/` come directly from the ESP-IDF install (`${IDF_PATH}/components/openthread` via `OT_IDF_DIR`).

## What lives here and why

- **Custom Spinel transport (backported from ESP-IDF master, `CONFIG_OPENTHREAD_RADIO_SPINEL_CUSTOM`)**:
  - `src/spinel/esp_radio_spinel_custom.cpp` (+ `private_include/esp_radio_spinel_custom.hpp`): SDIO/transport-backed Spinel interface (`m_rx_buffer` uses `esp_openthread_get_alloc_caps()` so it prefers PSRAM when configured).
  - `include/esp_openthread_transport.h` + hunks in `Kconfig`, `include/esp_openthread_types.h`, `src/port/esp_openthread_radio_spinel.cpp`, `src/port/esp_openthread_state.c`, `private_include/esp_openthread_common_macro.h`, `private_include/openthread-core-esp32x-ftd-config.h`, `CMakeLists.txt`, and `srcs_ftd_mtd.cmake`.
- **Quoted-include wrappers** (`include/esp_openthread.h`, `include/esp_openthread_netif_glue.h`, `include/esp_openthread_spinel.h`): Kept unmodified locally solely because they `#include "esp_openthread_types.h"`, which would otherwise resolve to `${OT_IDF_DIR}/include/esp_openthread_types.h` instead of our overridden copy.
- **Guition border-router infra index fix** (`src/esp_openthread_netif_glue.c`): `otPlatGetInfraIfLinkLayerAddress()` falls back to matching `otBorderRoutingGetInfraIfInfo()` against `aIfIndex` because prebuilt `libopenthread_br.a` passes lwIP's interface index rather than `esp_netif_get_netif_impl_index()`.

Host side only: the RCP side (`CONFIG_OPENTHREAD_RCP_CUSTOM`) is built separately for the ESP32-C6 under `tools/c6_thread_rcp/`. Drop this override once ESPHome ships an ESP-IDF release with `CONFIG_OPENTHREAD_RADIO_SPINEL_CUSTOM` (keep matched to ESP-IDF 5.5.6 until then).

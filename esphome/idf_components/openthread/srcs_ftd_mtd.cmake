# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

# Source files for FTD (Full Thread Device) and MTD (Minimal Thread Device) modes.
# Uses directory-based collection with exclusions.

set(src_dirs
    "src"
    "src/port"
    "src/spinel"
    "${OT_IDF_DIR}/src"
    "${OT_IDF_DIR}/src/port"
    "${OT_IDF_DIR}/src/spinel"
    "${OT_IDF_DIR}/openthread/examples/platforms/utils"
    "${OT_IDF_DIR}/openthread/src/core/api"
    "${OT_IDF_DIR}/openthread/src/core/common"
    "${OT_IDF_DIR}/openthread/src/core/crypto"
    "${OT_IDF_DIR}/openthread/src/core/diags"
    "${OT_IDF_DIR}/openthread/src/core/instance"
    "${OT_IDF_DIR}/openthread/src/core/mac"
    "${OT_IDF_DIR}/openthread/src/core/radio"
    "${OT_IDF_DIR}/openthread/src/core/thread"
    "${OT_IDF_DIR}/openthread/src/core/utils"
    "${OT_IDF_DIR}/openthread/src/lib/hdlc"
    "${OT_IDF_DIR}/openthread/src/lib/spinel"
    "${OT_IDF_DIR}/openthread/src/core/backbone_router"
    "${OT_IDF_DIR}/openthread/src/core/coap"
    "${OT_IDF_DIR}/openthread/src/core/meshcop"
    "${OT_IDF_DIR}/openthread/src/core/net"
    "${OT_IDF_DIR}/openthread/src/lib/platform"
)

set(exclude_srcs
    "${OT_IDF_DIR}/src/esp_openthread_netif_glue.c"
    "${OT_IDF_DIR}/src/port/esp_openthread_radio_spinel.cpp"
    "${OT_IDF_DIR}/src/port/esp_openthread_state.c"
    "${OT_IDF_DIR}/openthread/examples/platforms/utils/logging_rtt.c"
    "${OT_IDF_DIR}/openthread/examples/platforms/utils/soft_source_match_table.c"
    "${OT_IDF_DIR}/openthread/src/core/instance/extension_example.cpp"
)

# SRC_DIRS is not recursive. Multipan host lives under src/spinel_multipan/.
# Shared UartSpinelInterface is used for both single-stack and multipan.
# Only one uart transport implementation is linked.
if(CONFIG_OPENTHREAD_MULTIPAN_HOST_ENABLE)
    list(APPEND src_dirs "${OT_IDF_DIR}/src/spinel_multipan")
    list(APPEND exclude_srcs "${OT_IDF_DIR}/src/spinel/esp_radio_spinel_uart_transport.cpp")
endif()

# CLI sources
if(CONFIG_OPENTHREAD_CLI)
    list(APPEND src_dirs
        "${OT_IDF_DIR}/openthread/examples/apps/cli"
        "${OT_IDF_DIR}/openthread/src/cli")
    list(APPEND exclude_srcs
        "${OT_IDF_DIR}/openthread/examples/apps/cli/main.c")
endif()

# Radio interface exclusions
if(CONFIG_OPENTHREAD_RADIO_NATIVE)
    list(APPEND exclude_srcs
        "src/port/esp_openthread_radio_spinel.cpp"
        "${OT_IDF_DIR}/src/port/esp_spi_spinel_interface.cpp"
        "${OT_IDF_DIR}/src/spinel/esp_radio_spinel.cpp"
        "${OT_IDF_DIR}/src/spinel/esp_radio_spinel_uart_interface.cpp"
        "${OT_IDF_DIR}/src/spinel/esp_radio_spinel_uart_transport.cpp"
        "src/spinel/esp_radio_spinel_custom.cpp")
elseif(CONFIG_OPENTHREAD_RADIO_SPINEL_UART OR
        CONFIG_OPENTHREAD_RADIO_SPINEL_SPI OR
        CONFIG_OPENTHREAD_RADIO_SPINEL_CUSTOM)
    list(APPEND exclude_srcs
        "${OT_IDF_DIR}/src/port/esp_openthread_radio.c"
        "${OT_IDF_DIR}/src/port/esp_openthread_sleep.c")
    if(NOT CONFIG_OPENTHREAD_MULTIPAN_HOST_ENABLE)
        list(APPEND exclude_srcs "${OT_IDF_DIR}/src/spinel/esp_radio_spinel.cpp")
    endif()
    if(CONFIG_OPENTHREAD_RADIO_SPINEL_SPI OR CONFIG_OPENTHREAD_RADIO_SPINEL_CUSTOM)
        list(APPEND exclude_srcs
            "${OT_IDF_DIR}/src/spinel/esp_radio_spinel_uart_interface.cpp"
            "${OT_IDF_DIR}/src/spinel/esp_radio_spinel_uart_transport.cpp")
    endif()
    if(CONFIG_OPENTHREAD_RADIO_SPINEL_UART OR CONFIG_OPENTHREAD_RADIO_SPINEL_CUSTOM)
        list(APPEND exclude_srcs "${OT_IDF_DIR}/src/port/esp_spi_spinel_interface.cpp")
    endif()
    if(CONFIG_OPENTHREAD_RADIO_SPINEL_UART OR CONFIG_OPENTHREAD_RADIO_SPINEL_SPI)
        list(APPEND exclude_srcs "src/spinel/esp_radio_spinel_custom.cpp")
    endif()
elseif(CONFIG_OPENTHREAD_RADIO_154_NONE)
    list(APPEND exclude_srcs
        "src/port/esp_openthread_radio_spinel.cpp"
        "${OT_IDF_DIR}/src/port/esp_spi_spinel_interface.cpp"
        "${OT_IDF_DIR}/src/spinel/esp_radio_spinel.cpp"
        "${OT_IDF_DIR}/src/spinel/esp_radio_spinel_uart_interface.cpp"
        "${OT_IDF_DIR}/src/spinel/esp_radio_spinel_uart_transport.cpp"
        "src/spinel/esp_radio_spinel_custom.cpp"
        "${OT_IDF_DIR}/src/port/esp_openthread_radio.c"
        "${OT_IDF_DIR}/src/port/esp_openthread_sleep.c")
endif()

# TREL
if(NOT CONFIG_OPENTHREAD_RADIO_TREL)
    list(APPEND exclude_srcs
        "${OT_IDF_DIR}/src/port/esp_openthread_trel.c")
endif()

# Border router
if(CONFIG_OPENTHREAD_BORDER_ROUTER)
    list(APPEND src_dirs
        "${OT_IDF_DIR}/openthread/src/core/border_router")
endif()

# FTD-specific
if(CONFIG_OPENTHREAD_FTD)
    set_source_files_properties("${OT_IDF_DIR}/openthread/src/core/net/srp_server.cpp"
        PROPERTIES COMPILE_FLAGS
        -Wno-maybe-uninitialized)
endif()

# NCP vendor hook
if(CONFIG_OPENTHREAD_NCP_VENDOR_HOOK)
    list(APPEND src_dirs
        "${OT_IDF_DIR}/src/ncp")
    if(CONFIG_OPENTHREAD_RCP_UART OR CONFIG_OPENTHREAD_RCP_USB_SERIAL_JTAG)
        list(APPEND exclude_srcs
            "${OT_IDF_DIR}/src/ncp/esp_openthread_ncp_spi.cpp")
    elseif(CONFIG_OPENTHREAD_RCP_SPI)
        list(APPEND exclude_srcs
            "${OT_IDF_DIR}/src/ncp/esp_openthread_ncp_hdlc.cpp")
    endif()
endif()

# Optional features
if(NOT CONFIG_OPENTHREAD_DNS64_CLIENT)
    list(APPEND exclude_srcs
        "${OT_IDF_DIR}/src/esp_openthread_dns64.c")
endif()

if(NOT CONFIG_OPENTHREAD_PLATFORM_NETIF)
    list(APPEND exclude_srcs
        "${OT_IDF_DIR}/src/esp_openthread_lwip_netif.c"
        "src/esp_openthread_netif_glue.c")
endif()

if(NOT CONFIG_FREERTOS_USE_TICKLESS_IDLE)
    list(APPEND exclude_srcs
        "${OT_IDF_DIR}/src/port/esp_openthread_sleep.c")
endif()

if(NOT CONFIG_OPENTHREAD_PLATFORM_MSGPOOL_MANAGEMENT)
    list(APPEND exclude_srcs
        "${OT_IDF_DIR}/src/port/esp_openthread_messagepool.c")
endif()

if(NOT CONFIG_OPENTHREAD_RCP_SPINEL_CONSOLE)
    list(APPEND exclude_srcs
        "${OT_IDF_DIR}/src/ncp/esp_openthread_ncp_console.cpp")
endif()

# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

# Source files for SPINEL_ONLY mode.
# Minimal build for host-side spinel communication.
# Uses explicit whitelist for clarity.

set(private_include_dirs
    "private_include"
    "${OT_IDF_DIR}/openthread/src"
    "${OT_IDF_DIR}/openthread/src/core"
    "${OT_IDF_DIR}/openthread/src/include"
    "${OT_IDF_DIR}/openthread/src/lib"
    "${OT_IDF_DIR}/openthread/src/lib/hdlc"
    "${OT_IDF_DIR}/openthread/src/lib/spinel"
)

set(spinel_srcs
    # ESP spinel sources
    src/spinel/esp_radio_spinel.cpp
    src/spinel/esp_radio_spinel_uart_interface.cpp
    src/spinel/esp_radio_spinel_uart_transport.cpp
    # ESP port (minimal)
    src/port/esp_openthread_alarm.c
    src/port/esp_openthread_logging.c
    # OpenThread spinel library
    ${OT_IDF_DIR}/openthread/src/lib/spinel/spinel.c
    ${OT_IDF_DIR}/openthread/src/lib/spinel/spinel_buffer.cpp
    ${OT_IDF_DIR}/openthread/src/lib/spinel/spinel_decoder.cpp
    ${OT_IDF_DIR}/openthread/src/lib/spinel/spinel_encoder.cpp
    ${OT_IDF_DIR}/openthread/src/lib/spinel/spinel_helper.cpp
    ${OT_IDF_DIR}/openthread/src/lib/spinel/radio_spinel.cpp
    ${OT_IDF_DIR}/openthread/src/lib/spinel/spinel_driver.cpp
    ${OT_IDF_DIR}/openthread/src/lib/spinel/logger.cpp
    # OpenThread HDLC library
    ${OT_IDF_DIR}/openthread/src/lib/hdlc/hdlc.cpp
    # OpenThread platform library
    ${OT_IDF_DIR}/openthread/src/lib/platform/exit_code.c
    # OpenThread core (minimal)
    ${OT_IDF_DIR}/openthread/src/core/api/error_api.cpp
    ${OT_IDF_DIR}/openthread/src/core/api/logging_api.cpp
    ${OT_IDF_DIR}/openthread/src/core/common/error.cpp
    ${OT_IDF_DIR}/openthread/src/core/common/log.cpp
    ${OT_IDF_DIR}/openthread/src/core/common/string.cpp
    ${OT_IDF_DIR}/openthread/src/core/mac/mac_frame.cpp
)

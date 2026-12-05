// SPDX-FileCopyrightText: 2026 Sainath Thalatam
// SPDX-License-Identifier: Apache-2.0

/*
 * Guition hub C6 co-processor: ESP-Hosted Wi-Fi + BLE (VHCI) + OpenThread RCP over the hosted bus.
 *
 * Nothing to start here: the ESP-Hosted OpenThread feature (CONFIG_ESP_HOSTED_CP_FEAT_OPENTHREAD) brings the
 * 802.15.4 RCP up when the P4 asks for it over RPC, and the RCP talks spinel through the custom transport.
 * Based on esp_hosted 3.1.0 examples/bluetooth/esp_hosted_nimble/bleprph_wifi_coex/cp and
 * examples/openthread/rcp_on_hosted_cp/border_router/cp.
 */
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "guition_c6_cp";

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(err);
    }

    ESP_LOGI(TAG, "ESP-Hosted CP: Wi-Fi + BLE + OpenThread RCP");
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}

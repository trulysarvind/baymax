// SPDX-License-Identifier: Apache-2.0

#include "device_input.h"

#include <string.h>

#include "esp_gsp_debug.h"
#include "esp_iris.h"
#include "esp_iris_service_profiles.h"
#include "sdkconfig.h"

#if CONFIG_TULI_USB_TEST_TOUCH
#define PANEL_EDGE 480

static int16_t get_coordinate(const uint8_t *data)
{
    return (int16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static esp_err_t on_pointer(const esp_iris_rpc_request_t *request, uint8_t *response,
                            size_t capacity, size_t *size, void *context)
{
    if (!request || request->payload_size != ESP_IRIS_POINTER_MESSAGE_SIZE ||
            !response || capacity < ESP_IRIS_POINTER_MESSAGE_SIZE || !size) {
        return ESP_ERR_INVALID_SIZE;
    }

    const uint8_t phase = request->payload[0];
    const int16_t x = get_coordinate(request->payload + 2);
    const int16_t y = get_coordinate(request->payload + 4);
    if (phase > 2 || x < 0 || x >= PANEL_EDGE || y < 0 || y >= PANEL_EDGE) {
        return ESP_ERR_INVALID_ARG;
    }
    if (esp_gsp_inject_touch(context, x, y, phase != 2) != ESP_GSP_OK) {
        return ESP_FAIL;
    }
    memcpy(response, request->payload, ESP_IRIS_POINTER_MESSAGE_SIZE);
    *size = ESP_IRIS_POINTER_MESSAGE_SIZE;
    return ESP_OK;
}
#endif

esp_err_t device_input_enable(esp_gsp_handle_t ui)
{
#if CONFIG_TULI_USB_TEST_TOUCH
    return esp_iris_rpc_register(ESP_IRIS_POINTER_SERVICE_ID, ESP_IRIS_POINTER_METHOD_ID,
                                 on_pointer, ui);
#else
    (void)ui;
    return ESP_OK;
#endif
}

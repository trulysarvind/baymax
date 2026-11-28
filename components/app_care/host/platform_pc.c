// SPDX-License-Identifier: Apache-2.0

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#include "app_care.h"
#include "gsp_sim_bridge.h"

static app_care_handle_t controller;

static uint64_t monotonic_ms(void)
{
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
#endif
}

esp_gsp_err_t gsp_bridge_app_init(esp_gsp_handle_t ui)
{
    const app_care_platform_t platform = {.now_ms = monotonic_ms};
    return app_care_create(ui, &platform, &controller);
}

void gsp_bridge_app_deinit(esp_gsp_handle_t ui)
{
    (void)ui;
    app_care_destroy(&controller);
}

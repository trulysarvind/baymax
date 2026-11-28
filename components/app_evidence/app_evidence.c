// SPDX-License-Identifier: Apache-2.0

#include "app_evidence.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "app_voice.h"
#include "driver/jpeg_encode.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"
#include "mosaico_matrix_led.h"
#include "mosaico_module_camera.h"
#include "mosaico_module_interact.h"
#include "sdkconfig.h"

#define EVIDENCE_TASK_STACK_BYTES 8192
#define EVIDENCE_TASK_PRIORITY 4
#define PREVIEW_WIDTH 416
#define PREVIEW_HEIGHT 224
#define PREVIEW_STRIDE (PREVIEW_WIDTH * sizeof(uint16_t))
#define PREVIEW_BYTES (PREVIEW_STRIDE * PREVIEW_HEIGHT)
#define PREVIEW_ALIGNMENT 128
#define PREVIEW_INTERVAL_MS 110
#define EVIDENCE_IDLE_INTERVAL_MS 30
#define GUIDE_GRID_COLUMNS 10
#define GUIDE_GRID_ROWS 6
#define GUIDE_STABLE_FRAMES 3
#define GUIDE_VOICE_INTERVAL_MS 4500
#define GUIDE_DARK_ENTER 45U
#define GUIDE_DARK_EXIT 55U
#define GUIDE_MOTION_ENTER 16U
#define GUIDE_MOTION_EXIT 9U
#define INDICATOR_BRIGHTNESS 8U
#define CAMERA_CROP_WIDTH 326
#define CAMERA_CROP_HEIGHT 606
/* The S31 PPA applies a 4-bit fractional scale and rotates the crop 270 degrees.
 * These crop dimensions produce exactly 416 by 224 output pixels. */
#define CAMERA_SCALE (11.f / 16.f)
#define EVIDENCE_JPEG_LIMIT (256 * 1024)
#define EVIDENCE_JPEG_QUALITY 85
#define EVIDENCE_JPEG_TIMEOUT_MS 1000
#define EVIDENCE_HTTP_TIMEOUT_MS 10000
#define EVIDENCE_TLS_WRITE_BYTES 512

static const char *TAG = "tuli_evidence";

typedef enum {
    INDICATOR_OFF,
    INDICATOR_PREVIEW,
    INDICATOR_DARK,
    INDICATOR_SENT,
} indicator_state_t;

typedef struct {
    mosaico_interact_handle_t interact;
    led_strip_handle_t matrix;
    mosaico_module_lease_t lease;
    indicator_state_t state;
    bool ready;
} capture_indicator_t;

typedef struct {
    uint16_t *pixels;
    atomic_bool in_use;
} preview_buffer_t;

typedef struct {
    uint8_t *data;
    size_t capacity;
    uint32_t length;
} evidence_jpeg_t;

typedef struct {
    uint8_t previous_luma[GUIDE_GRID_COLUMNS * GUIDE_GRID_ROWS];
    care_frame_guide_t candidate;
    care_frame_guide_t spoken;
    unsigned stable_frames;
    TickType_t spoken_at;
} frame_guide_t;

static struct {
    atomic_int status;
    atomic_int guide;
    atomic_bool running;
    atomic_bool stop_requested;
    atomic_bool can_retry_send;
    esp_gsp_handle_t ui;
    uint16_t canvas_bind;
    bool patient_wound;
    preview_buffer_t buffers[2];
    /* The worker owns the camera, the borrowed raw frame and the PPA client. */
    mosaico_camera_handle_t camera;
    mosaico_camera_frame_t frame;
    bool frame_pending;
    bool stream_started;
    ppa_client_handle_t ppa;
} evidence = {
    .status = CARE_EVIDENCE_IDLE,
    .guide = CARE_FRAME_GUIDE_NONE,
};

static void indicator_open(capture_indicator_t *indicator)
{
    if (indicator->ready || indicator->interact || indicator->lease.id) {
        return;
    }
    mosaico_module_mgr_info_t info;
    if (mosaico_module_mgr_get_info(MOSAICO_MODULE_MGR_SLOT_RIGHT, &info) != ESP_OK ||
        info.presence != MOSAICO_MODULE_PRESENCE_PRESENT ||
        info.descriptor_state != MOSAICO_MODULE_DESCRIPTOR_VALID) {
        return;
    }
    if (info.eeprom.board_type == MOSAICO_BOARD_TYPE_INTERACT) {
        mosaico_interact_config_t config = MOSAICO_INTERACT_DEFAULT_CONFIG();
        config.slot = MOSAICO_MODULE_MGR_SLOT_RIGHT;
        config.discovery_timeout_ms = 1;
        config.led_brightness = INDICATOR_BRIGHTNESS;
        indicator->ready = mosaico_interact_open(&config, &indicator->interact) == ESP_OK;
    } else if (info.eeprom.board_type == MOSAICO_BOARD_TYPE_MATRIX_LED) {
        const mosaico_module_mgr_claim_config_t config = {
            .expected_type = MOSAICO_BOARD_TYPE_MATRIX_LED,
            .slot = MOSAICO_MODULE_MGR_SLOT_RIGHT,
        };
        if (mosaico_module_mgr_claim(&config, &indicator->lease) == ESP_OK &&
            mosaico_matrix_led_new((bsp_subboard_slot_t)indicator->lease.slot, &indicator->matrix) == ESP_OK) {
            indicator->ready = led_strip_clear(indicator->matrix) == ESP_OK;
        }
    }
}

static void indicator_set(capture_indicator_t *indicator, indicator_state_t state)
{
    if (!indicator->ready || indicator->state == state) {
        return;
    }
    const mosaico_interact_rgb_t colors[] = {
        [INDICATOR_OFF] = {0, 0, 0},
        [INDICATOR_PREVIEW] = {0, 220, 255},
        [INDICATOR_DARK] = {255, 155, 0},
        [INDICATOR_SENT] = {0, 255, 0},
    };
    const mosaico_interact_rgb_t color = colors[state];
    esp_err_t err;
    if (indicator->interact) {
        err = mosaico_interact_led_set(indicator->interact, 2, color);
    } else {
        err = mosaico_matrix_led_set_pixel(indicator->matrix, 3, 3,
                                          color.r * INDICATOR_BRIGHTNESS / 255U,
                                          color.g * INDICATOR_BRIGHTNESS / 255U,
                                          color.b * INDICATOR_BRIGHTNESS / 255U);
        if (err == ESP_OK) {
            err = led_strip_refresh(indicator->matrix);
        }
    }
    indicator->ready = err == ESP_OK;
    indicator->state = state;
}

static void indicator_close(capture_indicator_t *indicator)
{
    if (indicator->interact) {
        (void)mosaico_interact_led_clear(indicator->interact);
        (void)mosaico_interact_close(indicator->interact);
    }
    if (indicator->matrix) {
        (void)led_strip_clear(indicator->matrix);
        if (led_strip_del(indicator->matrix) != ESP_OK) {
            return;
        }
    }
    if (indicator->lease.id) {
        (void)mosaico_module_mgr_release(&indicator->lease);
    }
}

static esp_err_t return_camera_frame(void)
{
    if (!evidence.frame_pending) {
        return ESP_OK;
    }
    esp_err_t err = mosaico_camera_return_frame(evidence.camera, &evidence.frame);
    if (err == ESP_OK) {
        evidence.frame_pending = false;
    }
    return err;
}

static esp_err_t release_camera(void)
{
    evidence.stream_started = false;
    esp_err_t err = return_camera_frame();
    if (err != ESP_OK) {
        return err;
    }
    /* Delete accepts NULL and closes the stream before releasing the slot. */
    err = mosaico_camera_del(evidence.camera);
    if (err == ESP_OK) {
        evidence.camera = NULL;
    }
    if (evidence.ppa) {
        esp_err_t ppa_err = ppa_unregister_client(evidence.ppa);
        if (ppa_err == ESP_OK) {
            evidence.ppa = NULL;
        }
        if (err == ESP_OK) {
            err = ppa_err;
        }
    }
    return err;
}

static esp_err_t start_camera(const char **stage)
{
    *stage = "release previous camera";
    esp_err_t err = release_camera();
    if (err != ESP_OK) {
        return err;
    }
    const ppa_client_config_t ppa_config = {
        .oper_type = PPA_OPERATION_SRM,
        .max_pending_trans_num = 1,
    };
    *stage = "register camera converter";
    err = ppa_register_client(&ppa_config, &evidence.ppa);
    if (err != ESP_OK) {
        return err;
    }
    const mosaico_camera_config_t config = MOSAICO_CAMERA_DEFAULT_CONFIG();
    *stage = "discover left camera";
    err = mosaico_camera_new(&config, &evidence.camera);
    if (err != ESP_OK) {
        return err;
    }
    *stage = "open left camera";
    err = mosaico_camera_open(evidence.camera);
    if (err != ESP_OK) {
        return err;
    }
    *stage = "start camera";
    err = mosaico_camera_start_stream(evidence.camera);
    evidence.stream_started = err == ESP_OK;
    return err;
}

static esp_err_t convert_frame(const mosaico_camera_frame_t *frame, uint16_t *pixels)
{
    const uint32_t stride = frame->bytes_per_line ? frame->bytes_per_line : frame->width * 2U;
    if (!frame->data || frame->pixel_format != V4L2_PIX_FMT_UYVY ||
        frame->width < CAMERA_CROP_WIDTH || frame->height < CAMERA_CROP_HEIGHT ||
        stride < frame->width * 2U || stride % 4U ||
        frame->size < (size_t)stride * frame->height) {
        return ESP_ERR_INVALID_SIZE;
    }
    const uint32_t invalidate = ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_INVALIDATE;
    esp_err_t err = esp_cache_msync((void *)frame->data, frame->size, invalidate);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_cache_msync(pixels, PREVIEW_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    if (err != ESP_OK) {
        return err;
    }
    const ppa_srm_oper_config_t operation = {
        .in = {
            .buffer = frame->data,
            .pic_w = stride / 2U,
            .pic_h = frame->height,
            .block_w = CAMERA_CROP_WIDTH,
            .block_h = CAMERA_CROP_HEIGHT,
            .block_offset_x = ((frame->width - CAMERA_CROP_WIDTH) / 2U) & ~1U,
            .block_offset_y = (frame->height - CAMERA_CROP_HEIGHT) / 2U,
            .srm_cm = PPA_SRM_COLOR_MODE_YUV422_UYVY,
            .yuv_range = PPA_COLOR_RANGE_LIMIT,
            .yuv_std = PPA_COLOR_CONV_STD_RGB_YUV_BT601,
        },
        .out = {
            .buffer = pixels,
            .buffer_size = PREVIEW_BYTES,
            .pic_w = PREVIEW_WIDTH,
            .pic_h = PREVIEW_HEIGHT,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_270,
        .scale_x = CAMERA_SCALE,
        .scale_y = CAMERA_SCALE,
        .mirror_y = true,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    err = ppa_do_scale_rotate_mirror(evidence.ppa, &operation);
    return err == ESP_OK ? esp_cache_msync(pixels, PREVIEW_BYTES, invalidate) : err;
}

static void discard_jpeg(evidence_jpeg_t *jpeg)
{
    if (jpeg->data) {
        mbedtls_platform_zeroize(jpeg->data, jpeg->capacity);
        free(jpeg->data);
        *jpeg = (evidence_jpeg_t){0};
    }
}

static esp_err_t encode_frame(const uint16_t *pixels, evidence_jpeg_t *jpeg)
{
    const jpeg_encode_memory_alloc_cfg_t output = {
        .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER,
    };
    jpeg->data = jpeg_alloc_encoder_mem(EVIDENCE_JPEG_LIMIT, &output, &jpeg->capacity);
    if (!jpeg->data) {
        return ESP_ERR_NO_MEM;
    }
    const jpeg_encode_engine_cfg_t engine_config = {
        .timeout_ms = EVIDENCE_JPEG_TIMEOUT_MS,
    };
    jpeg_encoder_handle_t engine = NULL;
    esp_err_t err = jpeg_new_encoder_engine(&engine_config, &engine);
    if (err != ESP_OK) {
        return err;
    }
    const jpeg_encode_cfg_t image_config = {
        .width = PREVIEW_WIDTH,
        .height = PREVIEW_HEIGHT,
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV422,
        .image_quality = EVIDENCE_JPEG_QUALITY,
    };
    err = jpeg_encoder_process(engine, &image_config, (const uint8_t *)pixels, PREVIEW_BYTES,
                               jpeg->data, (uint32_t)jpeg->capacity, &jpeg->length);
    const esp_err_t destroy_err = jpeg_del_encoder_engine(engine);
    if (err != ESP_OK) {
        return err;
    }
    if (destroy_err != ESP_OK) {
        return destroy_err;
    }
    return jpeg->length >= 4 && jpeg->length <= EVIDENCE_JPEG_LIMIT ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

static void release_preview_buffer(void *context)
{
    preview_buffer_t *buffer = context;
    atomic_store(&buffer->in_use, false);
}

static esp_err_t allocate_preview_buffers(void)
{
    for (size_t i = 0; i < sizeof(evidence.buffers) / sizeof(evidence.buffers[0]); ++i) {
        preview_buffer_t *buffer = &evidence.buffers[i];
        if (!buffer->pixels) {
            buffer->pixels = heap_caps_aligned_calloc(
                PREVIEW_ALIGNMENT, 1, PREVIEW_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
            if (!buffer->pixels) {
                return ESP_ERR_NO_MEM;
            }
        }
    }
    return ESP_OK;
}

static preview_buffer_t *acquire_preview_buffer(void)
{
    for (size_t i = 0; i < sizeof(evidence.buffers) / sizeof(evidence.buffers[0]); ++i) {
        preview_buffer_t *buffer = &evidence.buffers[i];
        bool expected = false;
        if (atomic_compare_exchange_strong(&buffer->in_use, &expected, true)) {
            return buffer;
        }
    }
    return NULL;
}

static void clear_canvas(void)
{
    if (esp_gsp_canvas_stop(evidence.ui, evidence.canvas_bind) == ESP_GSP_OK) {
        /* A late render still owns any buffer whose release callback has not run. */
        (void)esp_gsp_flush(evidence.ui, 1000);
    }
    for (size_t i = 0; i < sizeof(evidence.buffers) / sizeof(evidence.buffers[0]); ++i) {
        preview_buffer_t *buffer = &evidence.buffers[i];
        if (buffer->pixels && !atomic_load(&buffer->in_use)) {
            mbedtls_platform_zeroize(buffer->pixels, PREVIEW_BYTES);
            free(buffer->pixels);
            buffer->pixels = NULL;
        }
    }
}

static unsigned rgb565_luma(uint16_t pixel)
{
    const unsigned red = ((pixel >> 11) & 31U) << 3;
    const unsigned green = ((pixel >> 5) & 63U) << 2;
    const unsigned blue = (pixel & 31U) << 3;
    return (77U * red + 150U * green + 29U * blue) >> 8;
}

static care_frame_guide_t measure_guide(frame_guide_t *guide, const uint16_t *pixels)
{
    unsigned luma_sum = 0;
    unsigned change_sum = 0;
    for (unsigned row = 0; row < GUIDE_GRID_ROWS; ++row) {
        const unsigned y = (row + 1) * PREVIEW_HEIGHT / (GUIDE_GRID_ROWS + 1);
        for (unsigned column = 0; column < GUIDE_GRID_COLUMNS; ++column) {
            const unsigned x = (column + 1) * PREVIEW_WIDTH / (GUIDE_GRID_COLUMNS + 1);
            const unsigned index = row * GUIDE_GRID_COLUMNS + column;
            const unsigned luma = rgb565_luma(pixels[y * PREVIEW_WIDTH + x]);
            const unsigned previous = guide->previous_luma[index];
            luma_sum += luma;
            change_sum += luma < previous ? previous - luma : luma - previous;
            guide->previous_luma[index] = (uint8_t)luma;
        }
    }

    const care_frame_guide_t current = (care_frame_guide_t)atomic_load(&evidence.guide);
    const unsigned samples = GUIDE_GRID_COLUMNS * GUIDE_GRID_ROWS;
    const unsigned dark_threshold = current == CARE_FRAME_GUIDE_DARK ? GUIDE_DARK_EXIT : GUIDE_DARK_ENTER;
    if (luma_sum < dark_threshold * samples) {
        return CARE_FRAME_GUIDE_DARK;
    }
    const unsigned motion_threshold = current == CARE_FRAME_GUIDE_STEADY ? GUIDE_MOTION_EXIT : GUIDE_MOTION_ENTER;
    if (guide->stable_frames && change_sum >= motion_threshold * samples) {
        return CARE_FRAME_GUIDE_STEADY;
    }
    return CARE_FRAME_GUIDE_ALIGN;
}

static void publish_guide(frame_guide_t *guide, care_frame_guide_t sample)
{
    if (atomic_load(&evidence.status) != CARE_EVIDENCE_LIVE || atomic_load(&evidence.stop_requested)) {
        return;
    }
    if (guide->candidate != sample) {
        guide->candidate = sample;
        guide->stable_frames = 0;
    }
    if (guide->stable_frames < GUIDE_STABLE_FRAMES) {
        ++guide->stable_frames;
    }
    if (guide->stable_frames < GUIDE_STABLE_FRAMES) {
        return;
    }
    atomic_store(&evidence.guide, sample);
    const TickType_t now = xTaskGetTickCount();
    if (guide->spoken != sample &&
        (guide->spoken == CARE_FRAME_GUIDE_NONE || now - guide->spoken_at >= pdMS_TO_TICKS(GUIDE_VOICE_INTERVAL_MS))) {
        guide->spoken = sample;
        guide->spoken_at = now;
        app_voice_frame_guide(sample);
    }
}

static void clear_guide(frame_guide_t *guide)
{
    mbedtls_platform_zeroize(guide, sizeof(*guide));
    if (atomic_exchange(&evidence.guide, CARE_FRAME_GUIDE_NONE) != CARE_FRAME_GUIDE_NONE) {
        app_voice_frame_guide(CARE_FRAME_GUIDE_NONE);
    }
}

static esp_err_t process_preview(evidence_jpeg_t *jpeg, frame_guide_t *guide, const char **stage)
{
    preview_buffer_t *buffer = acquire_preview_buffer();
    if (!buffer) {
        return ESP_OK;
    }
    *stage = "read camera frame";
    esp_err_t err = mosaico_camera_get_frame(evidence.camera, &evidence.frame);
    if (err == ESP_OK) {
        evidence.frame_pending = true;
        *stage = "convert camera frame";
        err = convert_frame(&evidence.frame, buffer->pixels);
        esp_err_t frame_err = return_camera_frame();
        if (err == ESP_OK && frame_err != ESP_OK) {
            *stage = "return camera frame";
            err = frame_err;
        }
    }
    if (err != ESP_OK || atomic_load(&evidence.stop_requested)) {
        release_preview_buffer(buffer);
        return err;
    }

    const bool freeze = atomic_load(&evidence.status) == CARE_EVIDENCE_CAPTURING;
    care_frame_guide_t sample = CARE_FRAME_GUIDE_NONE;
    if (freeze) {
        clear_guide(guide);
        *stage = "stop camera";
        err = release_camera();
        if (err == ESP_OK && !atomic_load(&evidence.stop_requested)) {
            *stage = "encode selected frame";
            err = encode_frame(buffer->pixels, jpeg);
        }
        if (err != ESP_OK || atomic_load(&evidence.stop_requested)) {
            release_preview_buffer(buffer);
            return err;
        }
    } else {
        sample = measure_guide(guide, buffer->pixels);
    }

    *stage = "display camera frame";
    const esp_gsp_err_t render = freeze
        ? esp_gsp_canvas_push(evidence.ui, evidence.canvas_bind, buffer->pixels, PREVIEW_STRIDE,
                              release_preview_buffer, buffer)
        : esp_gsp_canvas_try_push(evidence.ui, evidence.canvas_bind, buffer->pixels, PREVIEW_STRIDE,
                                  release_preview_buffer, buffer);
    if (render != ESP_GSP_OK) {
        release_preview_buffer(buffer);
        return !freeze && render == ESP_GSP_ERR_TIMEOUT ? ESP_OK : ESP_FAIL;
    }
    if (freeze) {
        *stage = "display selected frame";
        if (esp_gsp_flush(evidence.ui, 1000) != ESP_GSP_OK) {
            return ESP_FAIL;
        }
        atomic_store(&evidence.status, CARE_EVIDENCE_FROZEN);
    } else {
        int expected = CARE_EVIDENCE_STARTING;
        (void)atomic_compare_exchange_strong(&evidence.status, &expected, CARE_EVIDENCE_LIVE);
        publish_guide(guide, sample);
    }
    return ESP_OK;
}

static esp_err_t upload_photo(const char *certificate, const uint8_t *photo, uint32_t length,
                              const char *context, int *status_code)
{
    /* This config lives on the dedicated 8 KiB worker stack. */
    const esp_http_client_config_t config = {
        .url = CONFIG_TULI_VOICE_URL "/evidence",
        .method = HTTP_METHOD_POST,
        .cert_pem = certificate,
        .timeout_ms = EVIDENCE_HTTP_TIMEOUT_MS,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = esp_http_client_set_header(client, "Content-Type", "image/jpeg");
    if (err == ESP_OK) {
        err = esp_http_client_set_header(client, "X-Tuli-Context", context);
    }
    if (err == ESP_OK) {
        err = esp_http_client_open(client, (int)length);
    }
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return err;
    }
    /* The TLS AES driver uses an internal DMA bounce buffer for each record. */
    for (uint32_t sent = 0; sent < length;) {
        const uint32_t remaining = length - sent;
        const int chunk = remaining < EVIDENCE_TLS_WRITE_BYTES ? (int)remaining : EVIDENCE_TLS_WRITE_BYTES;
        const int written = esp_http_client_write(client, (const char *)photo + sent, chunk);
        if (written <= 0) {
            err = ESP_FAIL;
            break;
        }
        sent += (uint32_t)written;
    }
    if (err == ESP_OK && esp_http_client_fetch_headers(client) < 0) {
        err = ESP_ERR_HTTP_FETCH_HEADER;
    }
    if (err == ESP_OK) {
        *status_code = esp_http_client_get_status_code(client);
        if (*status_code < 200 || *status_code >= 300) {
            err = ESP_ERR_INVALID_RESPONSE;
        }
    }
    esp_http_client_cleanup(client);
    return err;
}

static void evidence_worker(void *arg)
{
    (void)arg;
    evidence_jpeg_t jpeg = {0};
    frame_guide_t guide = {0};
    capture_indicator_t indicator = {0};
    while (!atomic_load(&evidence.stop_requested)) {
        const int status = atomic_load(&evidence.status);
        const char *stage = "allocate camera preview";
        int status_code = 0;
        esp_err_t err = ESP_OK;

        if (status == CARE_EVIDENCE_STARTING && !evidence.stream_started) {
            atomic_store(&evidence.can_retry_send, false);
            discard_jpeg(&jpeg);
            err = allocate_preview_buffers();
            if (err == ESP_OK) {
                err = start_camera(&stage);
            }
        }
        if (err == ESP_OK && (status == CARE_EVIDENCE_STARTING ||
                             status == CARE_EVIDENCE_LIVE || status == CARE_EVIDENCE_CAPTURING)) {
            err = process_preview(&jpeg, &guide, &stage);
            const int current = atomic_load(&evidence.status);
            if (err == ESP_OK && current == CARE_EVIDENCE_LIVE && !atomic_load(&evidence.stop_requested)) {
                if (status == CARE_EVIDENCE_STARTING) {
                    indicator_open(&indicator);
                }
                indicator_set(&indicator, app_evidence_guide() == CARE_FRAME_GUIDE_DARK
                                               ? INDICATOR_DARK : INDICATOR_PREVIEW);
            } else if (current == CARE_EVIDENCE_FROZEN) {
                indicator_set(&indicator, INDICATOR_OFF);
            }
        }
        if (status == CARE_EVIDENCE_SENDING) {
            stage = "send photo to desk";
            const char *certificate = app_voice_host_certificate();
            err = ESP_ERR_INVALID_STATE;
            if (certificate && strncmp(CONFIG_TULI_VOICE_URL, "https://", 8) == 0 &&
                jpeg.data && !atomic_load(&evidence.stop_requested)) {
                const char *context = evidence.patient_wound ? "wound" : "officer";
                err = upload_photo(certificate, jpeg.data, jpeg.length, context, &status_code);
            }
            if (err == ESP_OK) {
                ESP_LOGI(TAG, "Photo delivered to desk (%" PRIu32 " bytes)", jpeg.length);
                if (!atomic_load(&evidence.stop_requested)) {
                    indicator_set(&indicator, INDICATOR_SENT);
                }
                discard_jpeg(&jpeg);
                atomic_store(&evidence.can_retry_send, false);
                atomic_store(&evidence.status, CARE_EVIDENCE_SAVED);
                app_voice_photo_sent();
            } else {
                atomic_store(&evidence.can_retry_send, jpeg.data != NULL);
            }
        }
        if (err != ESP_OK) {
            clear_guide(&guide);
            indicator_set(&indicator, INDICATOR_OFF);
            if (status != CARE_EVIDENCE_SENDING) {
                (void)release_camera();
                discard_jpeg(&jpeg);
                clear_canvas();
            }
            ESP_LOGW(TAG, "Could not %s: %s (HTTP %d)", stage, esp_err_to_name(err), status_code);
            atomic_store(&evidence.status, CARE_EVIDENCE_FAILED);
        }

        const bool previewing = status == CARE_EVIDENCE_STARTING || status == CARE_EVIDENCE_LIVE;
        vTaskDelay(pdMS_TO_TICKS(previewing ? PREVIEW_INTERVAL_MS : EVIDENCE_IDLE_INTERVAL_MS));
    }

    indicator_close(&indicator);
    clear_guide(&guide);
    discard_jpeg(&jpeg);
    atomic_store(&evidence.can_retry_send, false);
    const esp_err_t err = release_camera();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not release camera: %s", esp_err_to_name(err));
    }
    clear_canvas();
    atomic_store(&evidence.status, CARE_EVIDENCE_IDLE);
    atomic_store(&evidence.running, false);
    vTaskDelete(NULL);
}

bool app_evidence_preview(esp_gsp_handle_t ui, uint16_t canvas_bind, bool patient_wound)
{
    bool expected = false;
    if (atomic_compare_exchange_strong(&evidence.running, &expected, true)) {
        evidence.ui = ui;
        evidence.canvas_bind = canvas_bind;
        evidence.patient_wound = patient_wound;
        atomic_store(&evidence.stop_requested, false);
        atomic_store(&evidence.status, CARE_EVIDENCE_STARTING);
        if (xTaskCreate(evidence_worker, "tuli_camera", EVIDENCE_TASK_STACK_BYTES, NULL,
                        EVIDENCE_TASK_PRIORITY, NULL) == pdPASS) {
            return true;
        }
        ESP_LOGW(TAG, "Could not start camera worker");
        atomic_store(&evidence.status, CARE_EVIDENCE_FAILED);
        atomic_store(&evidence.running, false);
        return false;
    }

    if (atomic_load(&evidence.stop_requested)) {
        return false;
    }
    int status = atomic_load(&evidence.status);
    if (status == CARE_EVIDENCE_FROZEN || status == CARE_EVIDENCE_SAVED ||
        status == CARE_EVIDENCE_FAILED) {
        return atomic_compare_exchange_strong(&evidence.status, &status, CARE_EVIDENCE_STARTING);
    }
    return false;
}

bool app_evidence_lock(void)
{
    int expected = CARE_EVIDENCE_LIVE;
    return !atomic_load(&evidence.stop_requested) &&
           atomic_compare_exchange_strong(&evidence.status, &expected, CARE_EVIDENCE_CAPTURING);
}

bool app_evidence_send(void)
{
    if (atomic_load(&evidence.stop_requested)) {
        return false;
    }
    int status = atomic_load(&evidence.status);
    if (status == CARE_EVIDENCE_FROZEN ||
        (status == CARE_EVIDENCE_FAILED && atomic_load(&evidence.can_retry_send))) {
        return atomic_compare_exchange_strong(&evidence.status, &status, CARE_EVIDENCE_SENDING);
    }
    return false;
}

void app_evidence_end(void)
{
    if (atomic_load(&evidence.running)) {
        atomic_store(&evidence.stop_requested, true);
    }
}

care_evidence_status_t app_evidence_status(void)
{
    return (care_evidence_status_t)atomic_load(&evidence.status);
}

care_frame_guide_t app_evidence_guide(void)
{
    if (atomic_load(&evidence.status) != CARE_EVIDENCE_LIVE || atomic_load(&evidence.stop_requested)) {
        return CARE_FRAME_GUIDE_NONE;
    }
    return (care_frame_guide_t)atomic_load(&evidence.guide);
}

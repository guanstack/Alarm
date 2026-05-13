/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO., LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdbool.h>
#include <stdio.h>
#include <inttypes.h>
#include <stdint.h>
#include <string.h>

#include "nvs_flash.h"

#include "freertos/FreeRTOS.h"
#include "freertos/ringbuf.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_check.h"
#include "esp_ae_eq.h"
#include "esp_codec_dev.h"
#include "esp_console.h"
#include "esp_log.h"

#include "audio_processor.h"
#include "esp_board_manager_adapter.h"

static const char *TAG = "AUDIO_PLAY_EQ";

#define CONSOLE_PROMPT         "audio_play_eq> "
#define DEFAULT_PLAY_URL       "/sdcard/test.wav"
#define PLAY_URL_MAX_LEN       128
#define EQ_RINGBUF_SIZE        (16 * 1024)
#define EQ_TASK_STACK_SIZE     4096
#define EQ_TASK_PRIORITY       6

#define EQ_FILTER_PARA(_filter_type, _fc, _q, _gain) \
    (esp_ae_eq_filter_para_t) {                      \
        .filter_type = (_filter_type),               \
        .fc = (_fc),                                 \
        .q = (_q),                                   \
        .gain = (_gain),                             \
    }

typedef struct {
    esp_codec_dev_handle_t  play_dev;
    RingbufHandle_t         ringbuf;
    TaskHandle_t            task_handle;
    SemaphoreHandle_t       lock;
    esp_ae_eq_handle_t      eq_handle;
    size_t                  frame_bytes;
} eq_output_ctx_t;

static audio_play_handle_t s_playback = NULL;
static char s_play_url[PLAY_URL_MAX_LEN] = DEFAULT_PLAY_URL;
static eq_output_ctx_t s_eq_output = {0};

static esp_err_t eq_output_init(eq_output_ctx_t *ctx, esp_codec_dev_handle_t play_dev,
                                uint32_t sample_rate, uint8_t channel, uint8_t bits_per_sample);
static void eq_output_reset(eq_output_ctx_t *ctx);
static void eq_output_task(void *arg);

static esp_err_t board_audio_write_cb(uint8_t *data, int data_size, void *ctx)
{
    eq_output_ctx_t *eq_ctx = (eq_output_ctx_t *)ctx;

    if (eq_ctx == NULL || eq_ctx->ringbuf == NULL || data == NULL || data_size <= 0) {
        return ESP_FAIL;
    }
    if (xRingbufferSend(eq_ctx->ringbuf, data, data_size, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGW(TAG, "failed to queue %d bytes to EQ ringbuffer", data_size);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static const char *audio_play_state_to_name(audio_play_state_t state)
{
    switch (state) {
        case AUDIO_PLAY_STATE_IDLE:
            return "IDLE";
        case AUDIO_PLAY_STATE_PLAYING:
            return "PLAYING";
        case AUDIO_PLAY_STATE_FINISHED:
            return "FINISHED";
        case AUDIO_PLAY_STATE_STOPPED:
            return "STOPPED";
        case AUDIO_PLAY_STATE_PAUSED:
            return "PAUSED";
        case AUDIO_PLAY_STATE_ERROR:
            return "ERROR";
        default:
            return "UNKNOWN";
    }
}

static void playback_event_cb(audio_play_state_t state, void *ctx)
{
    (void)ctx;
    ESP_LOGI(TAG, "playback event: %s (%d)", audio_play_state_to_name(state), state);
}

static void log_status(void)
{
    ESP_LOGI(TAG, "status: playback=%p current_url=%s", s_playback, s_play_url);
    ESP_LOGI(TAG, "commands:");
    ESP_LOGI(TAG, "  play [url]");
    ESP_LOGI(TAG, "  stop");
    ESP_LOGI(TAG, "  pause");
    ESP_LOGI(TAG, "  resume");
    ESP_LOGI(TAG, "  status");
}

static int play_cmd(int argc, char **argv)
{
    esp_err_t ret = ESP_OK;

    if (argc > 2) {
        ESP_LOGI(TAG, "Usage: play [url]");
        return 0;
    }

    if (argc == 2) {
        size_t path_len = strlen(argv[1]);

        if (path_len == 0 || path_len >= sizeof(s_play_url)) {
            ESP_LOGE(TAG, "Invalid play url length: %u", (unsigned)path_len);
            return 1;
        }
        memcpy(s_play_url, argv[1], path_len + 1);
    }

    eq_output_reset(&s_eq_output);
    ret = audio_playback_play(s_playback, s_play_url);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "play failed: %s", esp_err_to_name(ret));
        return 1;
    }
    ESP_LOGI(TAG, "playing: %s", s_play_url);
    return 0;
}

static int stop_cmd(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    esp_err_t ret = audio_playback_stop(s_playback);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "stop failed: %s", esp_err_to_name(ret));
        return 1;
    }
    eq_output_reset(&s_eq_output);
    return 0;
}

static int pause_cmd(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    esp_err_t ret = audio_playback_pause(s_playback);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "pause failed: %s", esp_err_to_name(ret));
        return 1;
    }
    return 0;
}

static int resume_cmd(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    esp_err_t ret = audio_playback_resume(s_playback);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "resume failed: %s", esp_err_to_name(ret));
        return 1;
    }
    return 0;
}

static int status_cmd(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    log_status();
    return 0;
}

static esp_err_t console_init(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    const esp_console_cmd_t play_cmd_desc = {
        .command = "play",
        .help = "play [url], default: /sdcard/test.wav",
        .func = play_cmd,
    };
    const esp_console_cmd_t stop_cmd_desc = {
        .command = "stop",
        .help = "stop playback",
        .func = stop_cmd,
    };
    const esp_console_cmd_t pause_cmd_desc = {
        .command = "pause",
        .help = "pause playback",
        .func = pause_cmd,
    };
    const esp_console_cmd_t resume_cmd_desc = {
        .command = "resume",
        .help = "resume playback",
        .func = resume_cmd,
    };
    const esp_console_cmd_t status_cmd_desc = {
        .command = "status",
        .help = "show audio_play_eq status",
        .func = status_cmd,
    };

    repl_config.prompt = CONSOLE_PROMPT;
    repl_config.task_priority = 23;
    repl_config.task_core_id = 1;

#if CONFIG_ESP_CONSOLE_UART
    {
        esp_console_dev_uart_config_t uart_config = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
        ESP_RETURN_ON_ERROR(esp_console_new_repl_uart(&uart_config, &repl_config, &repl), TAG,
                            "Failed to create UART console");
    }
#elif CONFIG_ESP_CONSOLE_USB_CDC
    {
        esp_console_dev_usb_cdc_config_t cdc_config = ESP_CONSOLE_DEV_CDC_CONFIG_DEFAULT();
        ESP_RETURN_ON_ERROR(esp_console_new_repl_usb_cdc(&cdc_config, &repl_config, &repl), TAG,
                            "Failed to create USB CDC console");
    }
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    {
        esp_console_dev_usb_serial_jtag_config_t usbjtag_config = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
        ESP_RETURN_ON_ERROR(esp_console_new_repl_usb_serial_jtag(&usbjtag_config, &repl_config, &repl), TAG,
                            "Failed to create USB Serial JTAG console");
    }
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif

    ESP_RETURN_ON_ERROR(esp_console_register_help_command(), TAG, "Failed to register help command");
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&play_cmd_desc), TAG, "Failed to register play command");
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&stop_cmd_desc), TAG, "Failed to register stop command");
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&pause_cmd_desc), TAG, "Failed to register pause command");
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&resume_cmd_desc), TAG, "Failed to register resume command");
    ESP_RETURN_ON_ERROR(esp_console_cmd_register(&status_cmd_desc), TAG, "Failed to register status command");
    ESP_RETURN_ON_ERROR(esp_console_start_repl(repl), TAG, "Failed to start REPL");
    return ESP_OK;
}

static esp_err_t eq_output_init(eq_output_ctx_t *ctx, esp_codec_dev_handle_t play_dev,
                                uint32_t sample_rate, uint8_t channel, uint8_t bits_per_sample)
{
    esp_ae_eq_filter_para_t base_filters[] = {
        EQ_FILTER_PARA(ESP_AE_EQ_FILTER_HIGH_PASS, 120, 0.7f, 0.0f),
        EQ_FILTER_PARA(ESP_AE_EQ_FILTER_PEAK, 350, 1.1f, -2.5f),
        EQ_FILTER_PARA(ESP_AE_EQ_FILTER_PEAK, 2200, 0.5f, 8.0f),
        EQ_FILTER_PARA(ESP_AE_EQ_FILTER_PEAK, 4500, 1.2f, 1.5f),
    };
    esp_ae_eq_filter_para_t eq_filters[sizeof(base_filters) / sizeof(base_filters[0])] = {0};
    esp_ae_eq_cfg_t eq_cfg = {0};
    uint8_t filter_num = 0;
    esp_ae_err_t ae_ret = ESP_AE_ERR_OK;

    if (ctx == NULL || play_dev == NULL || channel == 0 || bits_per_sample == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(ctx, 0, sizeof(*ctx));
    ctx->play_dev = play_dev;
    ctx->frame_bytes = channel * (bits_per_sample >> 3);
    if (ctx->frame_bytes == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    for (size_t i = 0; i < sizeof(base_filters) / sizeof(base_filters[0]); ++i) {
        if (base_filters[i].fc < (sample_rate / 2)) {
            eq_filters[filter_num++] = base_filters[i];
        }
    }
    if (filter_num == 0) {
        ESP_LOGE(TAG, "no valid EQ filters for sample_rate=%" PRIu32, sample_rate);
        return ESP_ERR_INVALID_ARG;
    }

    eq_cfg.sample_rate = sample_rate;
    eq_cfg.channel = channel;
    eq_cfg.bits_per_sample = bits_per_sample;
    eq_cfg.filter_num = filter_num;
    eq_cfg.para = eq_filters;
    ae_ret = esp_ae_eq_open(&eq_cfg, &ctx->eq_handle);
    ESP_RETURN_ON_FALSE(ae_ret == ESP_AE_ERR_OK, ESP_FAIL, TAG, "failed to open EQ");

    ctx->lock = xSemaphoreCreateMutex();
    if (ctx->lock == NULL) {
        esp_ae_eq_close(ctx->eq_handle);
        ctx->eq_handle = NULL;
        return ESP_ERR_NO_MEM;
    }

    ctx->ringbuf = xRingbufferCreate(EQ_RINGBUF_SIZE, RINGBUF_TYPE_NOSPLIT);
    if (ctx->ringbuf == NULL) {
        vSemaphoreDelete(ctx->lock);
        ctx->lock = NULL;
        esp_ae_eq_close(ctx->eq_handle);
        ctx->eq_handle = NULL;
        return ESP_ERR_NO_MEM;
    }

    if (xTaskCreate(eq_output_task, "eq_output_task", EQ_TASK_STACK_SIZE, ctx,
                    EQ_TASK_PRIORITY, &ctx->task_handle) != pdPASS) {
        vRingbufferDelete(ctx->ringbuf);
        ctx->ringbuf = NULL;
        vSemaphoreDelete(ctx->lock);
        ctx->lock = NULL;
        esp_ae_eq_close(ctx->eq_handle);
        ctx->eq_handle = NULL;
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "EQ output initialized: sample_rate=%" PRIu32 " channel=%u bits=%u filters=%u",
             sample_rate, channel, bits_per_sample, filter_num);
    return ESP_OK;
}

static void eq_output_reset(eq_output_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }

    if (ctx->eq_handle != NULL) {
        esp_ae_err_t ae_ret;

        xSemaphoreTake(ctx->lock, portMAX_DELAY);
        ae_ret = esp_ae_eq_reset(ctx->eq_handle);
        xSemaphoreGive(ctx->lock);
        if (ae_ret != ESP_AE_ERR_OK) {
            ESP_LOGW(TAG, "failed to reset EQ: %d", ae_ret);
        }
    }

    if (ctx->ringbuf != NULL) {
        while (true) {
            size_t item_size = 0;
            void *item = xRingbufferReceive(ctx->ringbuf, &item_size, 0);
            if (item == NULL) {
                break;
            }
            vRingbufferReturnItem(ctx->ringbuf, item);
        }
    }
}

static void eq_output_task(void *arg)
{
    eq_output_ctx_t *ctx = (eq_output_ctx_t *)arg;

    while (true) {
        size_t item_size = 0;
        uint8_t *item = (uint8_t *)xRingbufferReceive(ctx->ringbuf, &item_size, portMAX_DELAY);

        if (item == NULL) {
            continue;
        }

        if (item_size < ctx->frame_bytes) {
            ESP_LOGW(TAG, "drop short EQ chunk: %u bytes", (unsigned)item_size);
            vRingbufferReturnItem(ctx->ringbuf, item);
            continue;
        }

        size_t process_size = item_size - (item_size % ctx->frame_bytes);
        if (process_size != item_size) {
            ESP_LOGW(TAG, "trim EQ chunk from %u to %u bytes for frame alignment",
                     (unsigned)item_size, (unsigned)process_size);
        }

        if (process_size > 0) {
            uint32_t sample_num = process_size / ctx->frame_bytes;
            esp_ae_err_t ae_ret = ESP_AE_ERR_INVALID_PARAMETER;

            xSemaphoreTake(ctx->lock, portMAX_DELAY);
            ae_ret = esp_ae_eq_process(ctx->eq_handle, sample_num,
                                       (esp_ae_sample_t)item, (esp_ae_sample_t)item);
            xSemaphoreGive(ctx->lock);
            if (ae_ret != ESP_AE_ERR_OK) {
                ESP_LOGW(TAG, "EQ process failed: %d, fallback to raw write", ae_ret);
            }
            if (esp_codec_dev_write(ctx->play_dev, item, process_size) != ESP_CODEC_DEV_OK) {
                ESP_LOGW(TAG, "codec write failed after EQ");
            }
        }

        vRingbufferReturnItem(ctx->ringbuf, item);
    }
}

static esp_err_t app_audio_init(void)
{
    esp_board_manager_adapter_info_t bsp_info = {0};
    esp_board_manager_adapter_config_t bsp_config = ESP_BOARD_MANAGER_ADAPTER_CONFIG_DEFAULT();
    audio_manager_config_t manager_config = DEFAULT_AUDIO_MANAGER_CONFIG();
    audio_play_config_t playback_config = DEFAULT_AUDIO_PLAY_CONFIG();

    ESP_RETURN_ON_ERROR(esp_board_manager_adapter_init(&bsp_config, &bsp_info), TAG,
                        "Failed to init board manager adapter");

    ESP_RETURN_ON_ERROR(eq_output_init(&s_eq_output, bsp_info.play_dev, 16000, 1, 16),
                        TAG, "Failed to init EQ output");

    manager_config.play_io.write_cb = board_audio_write_cb;
    manager_config.play_io.write_ctx = &s_eq_output;
    ESP_RETURN_ON_ERROR(audio_manager_init(&manager_config), TAG, "Failed to init audio manager");

    esp_codec_dev_sample_info_t fs = {
            .sample_rate = 16000,
            .bits_per_sample = 16,
            .channel = 1,
            .channel_mask = 0x01,
        };
    esp_codec_dev_open(bsp_info.play_dev, &fs);
    ESP_RETURN_ON_ERROR(esp_codec_dev_set_out_vol(bsp_info.play_dev, 60), TAG, "Failed to set output volume");

    playback_config.type = AUDIO_PLAY_TYPE_PLAYBACK;
    playback_config.event_cb = playback_event_cb;
    playback_config.event_cb_ctx = NULL;
    ESP_RETURN_ON_ERROR(audio_playback_open(&playback_config, &s_playback), TAG,
                        "Failed to open playback player");

    ESP_LOGI(TAG, "Default play url: %s", s_play_url);
    return ESP_OK;
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(app_audio_init());
    ESP_ERROR_CHECK(console_init());

    log_status();
    ESP_LOGI(TAG, "Auto play default file from SD card");
    ret = audio_playback_play(s_playback, s_play_url);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Auto play failed for %s: %s", s_play_url, esp_err_to_name(ret));
        ESP_LOGI(TAG, "Use `play /sdcard/<file>` to start another file from the console");
    }
}

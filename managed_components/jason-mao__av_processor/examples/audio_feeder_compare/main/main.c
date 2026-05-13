/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO., LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvs_flash.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_check.h"
#include "esp_codec_dev.h"
#include "esp_console.h"
#include "esp_log.h"
#include "esp_random.h"

#include "audio_processor.h"
#include "esp_board_manager_adapter.h"

static const char *TAG = "FEEDER_COMPARE";
static const char *EXAMPLE_NAME = "audio_feeder_compare";

#define CONSOLE_PROMPT                "feeder_cmp> "
#define PCM_SAMPLE_RATE               16000
#define PCM_BITS_PER_SAMPLE           16
#define PCM_CHANNELS                  1
#define PCM_FRAME_BYTES               2048
#define PCM_FRAME_DURATION_MS         ((PCM_FRAME_BYTES * 1000) / (PCM_SAMPLE_RATE * PCM_CHANNELS * (PCM_BITS_PER_SAMPLE / 8)))
#define PCM_DEFAULT_FILE_PATH         "/sdcard/feeder.pcm"
#define PCM_PATH_MAX_LEN              128

#define NET_JITTER_DOWN_MS_MAX        60
#define NET_JITTER_UP_MS_MAX          60
#define PLAYER_VOLUME_PERCENT         60
#define PRODUCER_TASK_STACK_SIZE      6144
#define OUTPUT_IDLE_POLL_MS           40
#define OUTPUT_IDLE_STABLE_POLLS      3
#define OUTPUT_IDLE_TIMEOUT_MS        5000

#define ELASTIC_CAPACITY_FRAMES       16
#define ELASTIC_START_WATERMARK       6
#define ELASTIC_LOW_WATERMARK         4
#define ELASTIC_TARGET_WATERMARK      8
#define ELASTIC_HIGH_WATERMARK        12
#define ELASTIC_SPEED_MIN             0.82f
#define ELASTIC_SPEED_NORMAL          1.00f
#define ELASTIC_SPEED_MAX             1.18f
#define ELASTIC_TASK_STACK_SIZE       6144

typedef enum {
    PLAYBACK_MODE_DIRECT = 0,
    PLAYBACK_MODE_ELASTIC,
} playback_mode_t;

typedef struct {
    SemaphoreHandle_t               lock;
    TaskHandle_t                    producer_task;
    audio_feeder_handle_t           feeder;
    esp_board_manager_adapter_info_t board;
    playback_mode_t                 mode;
    bool                            running;
    bool                            stop_requested;
    char                            file_path[PCM_PATH_MAX_LEN];
    uint32_t                        frames_read;
    uint32_t                        frames_fed;
    uint32_t                        frames_dropped;
    size_t                          bytes_read;
    size_t                          bytes_fed;
    size_t                          bytes_written;
    int                             output_volume_percent;
} demo_ctx_t;

static demo_ctx_t s_demo = {
    .mode = PLAYBACK_MODE_DIRECT,
    .output_volume_percent = PLAYER_VOLUME_PERCENT,
};
static esp_console_repl_t *s_repl = NULL;

static const char *playback_mode_to_string(playback_mode_t mode)
{
    return (mode == PLAYBACK_MODE_ELASTIC) ? "elastic" : "direct";
}

static esp_err_t board_audio_write_cb(uint8_t *data, int data_size, void *ctx)
{
    esp_codec_dev_handle_t play_dev = (esp_codec_dev_handle_t)ctx;
    int ret = esp_codec_dev_write(play_dev, data, data_size);

    if (ret == ESP_CODEC_DEV_OK) {
        xSemaphoreTake(s_demo.lock, portMAX_DELAY);
        s_demo.bytes_written += data_size;
        xSemaphoreGive(s_demo.lock);
        return ESP_OK;
    }
    return ESP_FAIL;
}

static uint32_t get_simulated_network_delay_ms(void)
{
    const int32_t down = NET_JITTER_DOWN_MS_MAX;
    const int32_t up = NET_JITTER_UP_MS_MAX;
    const int32_t span = down + up + 1;
    int32_t offset = 0;
    int32_t delay = PCM_FRAME_DURATION_MS;

    if (span > 1) {
        offset = (int32_t)(esp_random() % (uint32_t)span) - down;
    }
    delay += offset;
    if (delay < 1) {
        delay = 1;
    }
    return (uint32_t)delay;
}

static bool demo_is_stop_requested(void)
{
    bool stop = false;

    xSemaphoreTake(s_demo.lock, portMAX_DELAY);
    stop = s_demo.stop_requested;
    xSemaphoreGive(s_demo.lock);
    return stop;
}

static void demo_reset_stats_locked(void)
{
    s_demo.stop_requested = false;
    s_demo.frames_read = 0;
    s_demo.frames_fed = 0;
    s_demo.frames_dropped = 0;
    s_demo.bytes_read = 0;
    s_demo.bytes_fed = 0;
    s_demo.bytes_written = 0;
}

static void log_status_snapshot(void)
{
    playback_mode_t mode;
    bool running;
    bool stop_requested;
    char file_path[PCM_PATH_MAX_LEN];
    uint32_t frames_read;
    uint32_t frames_fed;
    uint32_t frames_dropped;
    size_t bytes_read;
    size_t bytes_fed;
    size_t bytes_written;
    int output_volume_percent;
    audio_feeder_handle_t feeder = NULL;

    xSemaphoreTake(s_demo.lock, portMAX_DELAY);
    mode = s_demo.mode;
    running = s_demo.running;
    stop_requested = s_demo.stop_requested;
    strlcpy(file_path, s_demo.file_path, sizeof(file_path));
    frames_read = s_demo.frames_read;
    frames_fed = s_demo.frames_fed;
    frames_dropped = s_demo.frames_dropped;
    bytes_read = s_demo.bytes_read;
    bytes_fed = s_demo.bytes_fed;
    bytes_written = s_demo.bytes_written;
    output_volume_percent = s_demo.output_volume_percent;
    feeder = s_demo.feeder;
    xSemaphoreGive(s_demo.lock);

    ESP_LOGI(TAG,
             "mode=%s running=%s stop=%s vol=%d file=%s read_frames=%" PRIu32 " fed_frames=%" PRIu32 " dropped=%" PRIu32 " read_bytes=%u fed_bytes=%u written_bytes=%u",
             playback_mode_to_string(mode),
             running ? "yes" : "no",
             stop_requested ? "yes" : "no",
             output_volume_percent,
             file_path[0] ? file_path : "(none)",
             frames_read,
             frames_fed,
             frames_dropped,
             (unsigned)bytes_read,
             (unsigned)bytes_fed,
             (unsigned)bytes_written);

    if (mode == PLAYBACK_MODE_ELASTIC && feeder != NULL) {
        elastic_pcm_buffer_status_t status = {0};
        if (audio_feeder_get_elastic_pcm_buffer_status(feeder, &status) == ESP_OK) {
            ESP_LOGI(TAG,
                     "elastic level=%u/%u state=%s prefill=%s speed=%.2fx underflow=%" PRIu32 " overflow=%" PRIu32,
                     (unsigned)status.level,
                     (unsigned)status.capacity,
                     elastic_pcm_buffer_state_to_string(status.state),
                     status.prefill_mode ? "yes" : "no",
                     status.recommended_speed,
                     status.underflow_count,
                     status.overflow_count);
        }
    }
}

static esp_err_t demo_open_feeder(playback_mode_t mode, audio_feeder_handle_t *out_feeder)
{
    audio_feeder_config_t feeder_config = DEFAULT_AUDIO_FEEDER_CONFIG();
    esp_err_t ret = ESP_OK;

    if (!out_feeder) {
        return ESP_ERR_INVALID_ARG;
    }

    feeder_config.decoder_cfg.format = AV_PROCESSOR_FORMAT_ID_PCM;
    feeder_config.decoder_cfg.u.pcm.audio_info.sample_rate = PCM_SAMPLE_RATE;
    feeder_config.decoder_cfg.u.pcm.audio_info.sample_bits = PCM_BITS_PER_SAMPLE;
    feeder_config.decoder_cfg.u.pcm.audio_info.channels = PCM_CHANNELS;
    feeder_config.decoder_cfg.u.pcm.audio_info.frame_duration = PCM_FRAME_DURATION_MS;

    if (mode == PLAYBACK_MODE_ELASTIC) {
        feeder_config.elastic_pcm_buffer.enable = true;
        feeder_config.elastic_pcm_buffer.buffer_cfg.capacity = ELASTIC_CAPACITY_FRAMES;
        feeder_config.elastic_pcm_buffer.buffer_cfg.frame_size = 0;
        feeder_config.elastic_pcm_buffer.buffer_cfg.start_watermark = ELASTIC_START_WATERMARK;
        feeder_config.elastic_pcm_buffer.buffer_cfg.low_watermark = ELASTIC_LOW_WATERMARK;
        feeder_config.elastic_pcm_buffer.buffer_cfg.target_watermark = ELASTIC_TARGET_WATERMARK;
        feeder_config.elastic_pcm_buffer.buffer_cfg.high_watermark = ELASTIC_HIGH_WATERMARK;
        feeder_config.elastic_pcm_buffer.buffer_cfg.min_speed = ELASTIC_SPEED_MIN;
        feeder_config.elastic_pcm_buffer.buffer_cfg.normal_speed = ELASTIC_SPEED_NORMAL;
        feeder_config.elastic_pcm_buffer.buffer_cfg.max_speed = ELASTIC_SPEED_MAX;
        feeder_config.elastic_pcm_buffer.consumer_task_stack_size = ELASTIC_TASK_STACK_SIZE;
    }

    ESP_RETURN_ON_ERROR(audio_feeder_open(&feeder_config, out_feeder), TAG, "Failed to open feeder");
    ESP_GOTO_ON_ERROR(audio_feeder_start(*out_feeder), err, TAG, "Failed to start feeder");
    return ESP_OK;

err:
    if (*out_feeder) {
        audio_feeder_close(*out_feeder);
        *out_feeder = NULL;
    }
    return ESP_FAIL;
}

static void demo_wait_for_output_idle(audio_feeder_handle_t feeder, playback_mode_t mode)
{
    size_t last_bytes_written = 0;
    int stable_polls = 0;
    int waited_ms = 0;

    while (waited_ms < OUTPUT_IDLE_TIMEOUT_MS) {
        size_t bytes_written = 0;
        bool elastic_idle = true;

        xSemaphoreTake(s_demo.lock, portMAX_DELAY);
        bytes_written = s_demo.bytes_written;
        xSemaphoreGive(s_demo.lock);

        if (mode == PLAYBACK_MODE_ELASTIC && feeder != NULL) {
            elastic_pcm_buffer_status_t status = {0};
            if (audio_feeder_get_elastic_pcm_buffer_status(feeder, &status) == ESP_OK) {
                elastic_idle = (status.level == 0);
            }
        }

        if (bytes_written == last_bytes_written && elastic_idle) {
            stable_polls++;
            if (stable_polls >= OUTPUT_IDLE_STABLE_POLLS) {
                break;
            }
        } else {
            stable_polls = 0;
        }

        last_bytes_written = bytes_written;
        vTaskDelay(pdMS_TO_TICKS(OUTPUT_IDLE_POLL_MS));
        waited_ms += OUTPUT_IDLE_POLL_MS;
    }
}

static void demo_close_feeder(audio_feeder_handle_t feeder, playback_mode_t mode)
{
    if (!feeder) {
        return;
    }
    demo_wait_for_output_idle(feeder, mode);
    (void)audio_feeder_stop(feeder);
    (void)audio_feeder_close(feeder);
}

static void producer_task(void *arg)
{
    playback_mode_t mode;
    char file_path[PCM_PATH_MAX_LEN];
    audio_feeder_handle_t feeder = NULL;
    FILE *fp = NULL;
    uint8_t frame[PCM_FRAME_BYTES];
    esp_err_t ret = ESP_OK;

    (void)arg;

    xSemaphoreTake(s_demo.lock, portMAX_DELAY);
    mode = s_demo.mode;
    strlcpy(file_path, s_demo.file_path, sizeof(file_path));
    xSemaphoreGive(s_demo.lock);

    ESP_LOGI(TAG,
             "Start feeder compare: mode=%s file=%s chunk=%d bytes (%d ms) jitter=[-%d,+%d] ms",
             playback_mode_to_string(mode), file_path, PCM_FRAME_BYTES, PCM_FRAME_DURATION_MS,
             NET_JITTER_DOWN_MS_MAX, NET_JITTER_UP_MS_MAX);

    ret = demo_open_feeder(mode, &feeder);
    if (ret != ESP_OK) {
        goto cleanup;
    }

    xSemaphoreTake(s_demo.lock, portMAX_DELAY);
    s_demo.feeder = feeder;
    xSemaphoreGive(s_demo.lock);

    fp = fopen(file_path, "rb");
    if (fp == NULL) {
        ESP_LOGE(TAG, "Failed to open PCM file: %s", file_path);
        ret = ESP_ERR_NOT_FOUND;
        goto cleanup;
    }

    while (!demo_is_stop_requested()) {
        size_t bytes_read = fread(frame, 1, sizeof(frame), fp);
        uint32_t delay_ms = 0;

        if (bytes_read == 0) {
            break;
        }
        if (bytes_read < sizeof(frame)) {
            memset(frame + bytes_read, 0, sizeof(frame) - bytes_read);
        }

        xSemaphoreTake(s_demo.lock, portMAX_DELAY);
        s_demo.frames_read++;
        s_demo.bytes_read += sizeof(frame);
        xSemaphoreGive(s_demo.lock);

        delay_ms = get_simulated_network_delay_ms();
        vTaskDelay(pdMS_TO_TICKS(delay_ms));

        if (demo_is_stop_requested()) {
            break;
        }

        ret = audio_feeder_feed_data(feeder, frame, sizeof(frame));
        xSemaphoreTake(s_demo.lock, portMAX_DELAY);
        if (ret == ESP_OK) {
            s_demo.frames_fed++;
            s_demo.bytes_fed += sizeof(frame);
        } else {
            s_demo.frames_dropped++;
        }
        xSemaphoreGive(s_demo.lock);

        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "Failed to feed PCM frame: %s", esp_err_to_name(ret));
            vTaskDelay(pdMS_TO_TICKS(40));
        }
    }

cleanup:
    if (fp != NULL) {
        fclose(fp);
    }
    demo_close_feeder(feeder, mode);

    xSemaphoreTake(s_demo.lock, portMAX_DELAY);
    if (s_demo.feeder == feeder) {
        s_demo.feeder = NULL;
    }
    s_demo.running = false;
    s_demo.stop_requested = false;
    s_demo.producer_task = NULL;
    xSemaphoreGive(s_demo.lock);

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Playback finished with error: %s", esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "Playback finished");
    }
    log_status_snapshot();
    vTaskDelete(NULL);
}

static int demo_start_playback(const char *file_path)
{
    size_t path_len = strlen(file_path);

    if (path_len == 0 || path_len >= sizeof(s_demo.file_path)) {
        return 1;
    }

    xSemaphoreTake(s_demo.lock, portMAX_DELAY);
    if (s_demo.running) {
        xSemaphoreGive(s_demo.lock);
        return 1;
    }

    demo_reset_stats_locked();
    s_demo.running = true;
    strlcpy(s_demo.file_path, file_path, sizeof(s_demo.file_path));
    xSemaphoreGive(s_demo.lock);

    if (xTaskCreate(producer_task, "feeder_compare", PRODUCER_TASK_STACK_SIZE, NULL, 5, &s_demo.producer_task) != pdPASS) {
        xSemaphoreTake(s_demo.lock, portMAX_DELAY);
        s_demo.running = false;
        s_demo.stop_requested = false;
        s_demo.producer_task = NULL;
        xSemaphoreGive(s_demo.lock);
        return 1;
    }
    return 0;
}

static int cmd_play(int argc, char **argv)
{
    const char *file_path = (argc >= 2) ? argv[1] : PCM_DEFAULT_FILE_PATH;

    if (demo_start_playback(file_path) != 0) {
        printf("[%s] failed to start playback, or playback is already running\n", EXAMPLE_NAME);
        return 1;
    }

    printf("[%s] start playback: mode=%s file=%s\n",
           EXAMPLE_NAME, playback_mode_to_string(s_demo.mode), file_path);
    return 0;
}

static int cmd_stop(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    xSemaphoreTake(s_demo.lock, portMAX_DELAY);
    if (!s_demo.running) {
        xSemaphoreGive(s_demo.lock);
        printf("[%s] playback is not running\n", EXAMPLE_NAME);
        return 0;
    }
    s_demo.stop_requested = true;
    xSemaphoreGive(s_demo.lock);

    printf("[%s] stop requested\n", EXAMPLE_NAME);
    return 0;
}

static int cmd_mode(int argc, char **argv)
{
    playback_mode_t mode;

    xSemaphoreTake(s_demo.lock, portMAX_DELAY);
    if (argc == 1) {
        printf("[%s] current mode: %s\n", EXAMPLE_NAME, playback_mode_to_string(s_demo.mode));
        xSemaphoreGive(s_demo.lock);
        return 0;
    }

    if (s_demo.running) {
        xSemaphoreGive(s_demo.lock);
        printf("[%s] cannot change mode while playback is running\n", EXAMPLE_NAME);
        return 1;
    }

    if (strcmp(argv[1], "elastic") == 0 || strcmp(argv[1], "jb") == 0) {
        mode = PLAYBACK_MODE_ELASTIC;
    } else if (strcmp(argv[1], "direct") == 0) {
        mode = PLAYBACK_MODE_DIRECT;
    } else {
        xSemaphoreGive(s_demo.lock);
        printf("[%s] usage: mode [elastic|jb|direct]\n", EXAMPLE_NAME);
        return 1;
    }

    s_demo.mode = mode;
    xSemaphoreGive(s_demo.lock);

    printf("[%s] playback mode set to %s\n", EXAMPLE_NAME, playback_mode_to_string(mode));
    return 0;
}

static int cmd_status(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    log_status_snapshot();
    return 0;
}

static int cmd_vol(int argc, char **argv)
{
    long volume = 0;
    char *end = NULL;
    esp_err_t ret = ESP_OK;

    if (argc == 1) {
        xSemaphoreTake(s_demo.lock, portMAX_DELAY);
        printf("[%s] current volume: %d\n", EXAMPLE_NAME, s_demo.output_volume_percent);
        xSemaphoreGive(s_demo.lock);
        return 0;
    }
    if (argc != 2) {
        printf("[%s] usage: vol [0-100]\n", EXAMPLE_NAME);
        return 1;
    }
    if (s_demo.board.play_dev == NULL) {
        printf("[%s] playback device is not ready\n", EXAMPLE_NAME);
        return 1;
    }

    volume = strtol(argv[1], &end, 10);
    if (end == argv[1] || *end != '\0' || volume < 0 || volume > 100) {
        printf("[%s] usage: vol [0-100]\n", EXAMPLE_NAME);
        return 1;
    }

    ret = esp_codec_dev_set_out_vol((esp_codec_dev_handle_t)s_demo.board.play_dev, (int)volume);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set output volume: %s", esp_err_to_name(ret));
        return 1;
    }

    xSemaphoreTake(s_demo.lock, portMAX_DELAY);
    s_demo.output_volume_percent = (int)volume;
    xSemaphoreGive(s_demo.lock);

    printf("[%s] volume set to %ld\n", EXAMPLE_NAME, volume);
    return 0;
}

static void register_console_commands(void)
{
    const esp_console_cmd_t play_cmd = {
        .command = "play",
        .help = "play PCM file from SD card, default path is " PCM_DEFAULT_FILE_PATH,
        .func = cmd_play,
    };
    const esp_console_cmd_t stop_cmd = {
        .command = "stop",
        .help = "stop current feeder playback after current buffered data drains",
        .func = cmd_stop,
    };
    const esp_console_cmd_t mode_cmd = {
        .command = "mode",
        .help = "get or set playback mode: mode [elastic|direct], `jb` is kept as alias",
        .func = cmd_mode,
    };
    const esp_console_cmd_t status_cmd = {
        .command = "status",
        .help = "print playback statistics and feeder elastic buffer status",
        .func = cmd_status,
    };
    const esp_console_cmd_t vol_cmd = {
        .command = "vol",
        .help = "get or set playback volume: vol [0-100]",
        .func = cmd_vol,
    };

    ESP_ERROR_CHECK(esp_console_cmd_register(&play_cmd));
    ESP_ERROR_CHECK(esp_console_cmd_register(&stop_cmd));
    ESP_ERROR_CHECK(esp_console_cmd_register(&mode_cmd));
    ESP_ERROR_CHECK(esp_console_cmd_register(&status_cmd));
    ESP_ERROR_CHECK(esp_console_cmd_register(&vol_cmd));
    esp_console_register_help_command();
}

static esp_err_t console_init(void)
{
    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();

    repl_config.prompt = CONSOLE_PROMPT;

#if CONFIG_ESP_CONSOLE_UART
    {
        esp_console_dev_uart_config_t uart_config = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
        ESP_RETURN_ON_ERROR(esp_console_new_repl_uart(&uart_config, &repl_config, &s_repl), TAG,
                            "Failed to create UART console");
    }
#elif CONFIG_ESP_CONSOLE_USB_CDC
    {
        esp_console_dev_usb_cdc_config_t cdc_config = ESP_CONSOLE_DEV_CDC_CONFIG_DEFAULT();
        ESP_RETURN_ON_ERROR(esp_console_new_repl_usb_cdc(&cdc_config, &repl_config, &s_repl), TAG,
                            "Failed to create USB CDC console");
    }
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    {
        esp_console_dev_usb_serial_jtag_config_t usbjtag_config = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
        ESP_RETURN_ON_ERROR(esp_console_new_repl_usb_serial_jtag(&usbjtag_config, &repl_config, &s_repl), TAG,
                            "Failed to create USB Serial JTAG console");
    }
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif

    register_console_commands();
    ESP_RETURN_ON_ERROR(esp_console_start_repl(s_repl), TAG, "Failed to start REPL");
    return ESP_OK;
}

static esp_err_t app_audio_init(void)
{
    esp_board_manager_adapter_config_t bsp_config = ESP_BOARD_MANAGER_ADAPTER_CONFIG_DEFAULT();
    audio_manager_config_t manager_config = DEFAULT_AUDIO_MANAGER_CONFIG();
    esp_codec_dev_sample_info_t play_fs = {
        .sample_rate = PCM_SAMPLE_RATE,
        .bits_per_sample = PCM_BITS_PER_SAMPLE,
        .channel = PCM_CHANNELS,
        .channel_mask = ESP_CODEC_DEV_MAKE_CHANNEL_MASK(0),
    };

    ESP_RETURN_ON_ERROR(esp_board_manager_adapter_init(&bsp_config, &s_demo.board), TAG,
                        "Failed to init board manager adapter");
    ESP_RETURN_ON_FALSE(s_demo.board.play_dev != NULL, ESP_ERR_NOT_FOUND, TAG, "Playback device is not available");

    ESP_RETURN_ON_ERROR(esp_codec_dev_open((esp_codec_dev_handle_t)s_demo.board.play_dev, &play_fs), TAG,
                        "Failed to open playback codec device");
    ESP_RETURN_ON_ERROR(esp_codec_dev_set_out_vol((esp_codec_dev_handle_t)s_demo.board.play_dev, PLAYER_VOLUME_PERCENT), TAG,
                        "Failed to set playback volume");
    xSemaphoreTake(s_demo.lock, portMAX_DELAY);
    s_demo.output_volume_percent = PLAYER_VOLUME_PERCENT;
    xSemaphoreGive(s_demo.lock);

    manager_config.play_io.write_cb = board_audio_write_cb;
    manager_config.play_io.write_ctx = s_demo.board.play_dev;
    memcpy(manager_config.mic_layout, s_demo.board.mic_layout, sizeof(manager_config.mic_layout));
    manager_config.source_format.sample_rate = s_demo.board.sample_rate;
    manager_config.source_format.sample_bits = s_demo.board.sample_bits;
    manager_config.source_format.channels = s_demo.board.channels;
    manager_config.sink_format.sample_rate = PCM_SAMPLE_RATE;
    manager_config.sink_format.sample_bits = PCM_BITS_PER_SAMPLE;
    manager_config.sink_format.channels = PCM_CHANNELS;

    ESP_RETURN_ON_ERROR(audio_manager_init(&manager_config), TAG, "Failed to init audio manager");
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

    s_demo.lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(s_demo.lock != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    strlcpy(s_demo.file_path, PCM_DEFAULT_FILE_PATH, sizeof(s_demo.file_path));

    ESP_ERROR_CHECK(app_audio_init());
    ESP_ERROR_CHECK(console_init());

    ESP_LOGI(TAG, "Example: %s", EXAMPLE_NAME);
    ESP_LOGI(TAG, "This example compares feeder direct playback and feeder elastic playback.");
    ESP_LOGI(TAG, "Commands:");
    ESP_LOGI(TAG, "  mode elastic");
    ESP_LOGI(TAG, "  mode jb");
    ESP_LOGI(TAG, "  mode direct");
    ESP_LOGI(TAG, "  play " PCM_DEFAULT_FILE_PATH);
    ESP_LOGI(TAG, "  stop");
    ESP_LOGI(TAG, "  vol [0-100]");
    ESP_LOGI(TAG, "  status");

    if (demo_start_playback(PCM_DEFAULT_FILE_PATH) != 0) {
        ESP_LOGE(TAG, "auto playback start failed: mode=%s file=%s",
                 playback_mode_to_string(s_demo.mode), PCM_DEFAULT_FILE_PATH);
    } else {
        ESP_LOGI(TAG, "auto playback started: mode=%s file=%s",
                 playback_mode_to_string(s_demo.mode), PCM_DEFAULT_FILE_PATH);
    }
}

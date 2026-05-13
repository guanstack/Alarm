/*
 * SPDX-FileCopyrightText: 2025 Espressif Systems (Shanghai) CO., LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nvs_flash.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_check.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "audio_processor.h"
#include "esp_board_manager_adapter.h"

static const char *TAG = "AUDIO_MEM_LEAK";

#define TEST_ITERATIONS         50
#define TEST_DELAY_MS           1000
#define AUDIO_BUFFER_SIZE       1024
#define FEEDER_PCM_FRAME_BYTES  640

typedef struct {
    const char *name;
    uint32_t    iterations;
    uint32_t    completed_iterations;
    size_t      start_free_8bit;
    size_t      end_free_8bit;
    size_t      min_free_8bit;
    size_t      min_largest_block;
    int32_t     avg_open_cost;
    int32_t     max_open_cost;
    int32_t     final_retained;
    int32_t     max_retained;
    bool        success;
} module_test_stats_t;

typedef esp_err_t (*module_test_fn_t)(module_test_stats_t *stats);

typedef struct {
    esp_board_manager_adapter_info_t board_info;
    bool                             manager_initialized;
    bool                             board_initialized;
} app_context_t;

static app_context_t s_app = {0};

static esp_err_t board_audio_write_cb(uint8_t *data, int data_size, void *ctx)
{
    esp_codec_dev_handle_t play_dev = (esp_codec_dev_handle_t)ctx;
    return esp_codec_dev_write(play_dev, data, data_size) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL;
}

static esp_err_t board_audio_read_cb(uint8_t *data, int data_size, void *ctx)
{
    esp_codec_dev_handle_t rec_dev = (esp_codec_dev_handle_t)ctx;
    esp_err_t ret = esp_codec_dev_read(rec_dev, data, data_size);
    return ret == ESP_OK ? ESP_OK : ESP_FAIL;
}

static size_t get_free_8bit(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_8BIT);
}

static size_t get_largest_8bit(void)
{
    return heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
}

static int32_t diff_size(size_t before, size_t after)
{
    return (int32_t)before - (int32_t)after;
}

static void stats_begin(module_test_stats_t *stats, const char *name)
{
    memset(stats, 0, sizeof(*stats));
    stats->name = name;
    stats->iterations = TEST_ITERATIONS;
    stats->start_free_8bit = get_free_8bit();
    stats->min_free_8bit = stats->start_free_8bit;
    stats->min_largest_block = get_largest_8bit();
    stats->success = false;
}

static void stats_update_min(module_test_stats_t *stats)
{
    size_t free_8bit = get_free_8bit();
    size_t largest_8bit = get_largest_8bit();

    if (free_8bit < stats->min_free_8bit) {
        stats->min_free_8bit = free_8bit;
    }
    if (largest_8bit < stats->min_largest_block) {
        stats->min_largest_block = largest_8bit;
    }
}

static void stats_record_iteration(module_test_stats_t *stats, uint32_t iter,
                                   size_t before_open, size_t after_open, size_t after_close)
{
    int32_t open_cost = diff_size(before_open, after_open);
    int32_t retained = diff_size(stats->start_free_8bit, after_close);

    stats->avg_open_cost += open_cost;
    stats->completed_iterations++;
    if (open_cost > stats->max_open_cost) {
        stats->max_open_cost = open_cost;
    }
    if (retained > stats->max_retained) {
        stats->max_retained = retained;
    }
    stats_update_min(stats);

    ESP_LOGI(TAG,
             "[%s] iter=%" PRIu32 "/%u open_cost=%" PRId32 " retained=%" PRId32 " free8=%u largest8=%u",
             stats->name, iter + 1, TEST_ITERATIONS,
             open_cost, retained,
             (unsigned)after_close, (unsigned)get_largest_8bit());
}

static void stats_finish(module_test_stats_t *stats, bool success)
{
    stats->end_free_8bit = get_free_8bit();
    stats->final_retained = diff_size(stats->start_free_8bit, stats->end_free_8bit);
    if (stats->completed_iterations > 0) {
        stats->avg_open_cost /= (int32_t)stats->completed_iterations;
    }
    stats->success = success;
}

static void stats_print_summary(const module_test_stats_t *stats)
{
    ESP_LOGI(TAG,
             "[summary] %s success=%s start_free=%u end_free=%u final_retained=%" PRId32
             " iters=%" PRIu32 "/%" PRIu32 " avg_open=%" PRId32 " max_open=%" PRId32 " max_retained=%" PRId32
             " min_free=%u min_largest=%u",
             stats->name,
             stats->success ? "yes" : "no",
             (unsigned)stats->start_free_8bit,
             (unsigned)stats->end_free_8bit,
             stats->final_retained,
             stats->completed_iterations,
             stats->iterations,
             stats->avg_open_cost,
             stats->max_open_cost,
             stats->max_retained,
             (unsigned)stats->min_free_8bit,
             (unsigned)stats->min_largest_block);
}

static void log_heap_snapshot(const char *tag)
{
    ESP_LOGI(TAG,
             "[heap] %s free8=%u min8=%u largest8=%u internal=%u largest_internal=%u",
             tag,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

static esp_err_t setup_board_adapter(void)
{
    esp_board_manager_adapter_config_t bsp_config = ESP_BOARD_MANAGER_ADAPTER_CONFIG_DEFAULT();

    ESP_RETURN_ON_ERROR(esp_board_manager_adapter_init(&bsp_config, &s_app.board_info), TAG,
                        "Failed to init board manager adapter");
    s_app.board_initialized = true;
    return ESP_OK;
}

static esp_err_t setup_audio_manager(void)
{
    audio_manager_config_t manager_config = DEFAULT_AUDIO_MANAGER_CONFIG();
    esp_codec_dev_sample_info_t fs = {0};

    manager_config.play_io.write_cb = board_audio_write_cb;
    manager_config.play_io.write_ctx = s_app.board_info.play_dev;
    manager_config.rec_io.read_cb = board_audio_read_cb;
    manager_config.rec_io.read_ctx = s_app.board_info.rec_dev;
    strcpy(manager_config.mic_layout, s_app.board_info.mic_layout);
    manager_config.board_sample_rate = s_app.board_info.sample_rate;
    manager_config.board_bits = s_app.board_info.sample_bits;
    manager_config.board_channels = s_app.board_info.channels;
    ESP_RETURN_ON_ERROR(audio_manager_init(&manager_config), TAG, "Failed to init audio manager");
    s_app.manager_initialized = true;

    fs.sample_rate = s_app.board_info.sample_rate;
    fs.bits_per_sample = s_app.board_info.sample_bits;
    fs.channel = s_app.board_info.channels;
    ESP_RETURN_ON_ERROR(esp_codec_dev_open(s_app.board_info.rec_dev, &fs), TAG, "Failed to open rec dev");
    ESP_RETURN_ON_ERROR(esp_codec_dev_open(s_app.board_info.play_dev, &fs), TAG, "Failed to open play dev");
    ESP_RETURN_ON_ERROR(esp_codec_dev_set_out_vol(s_app.board_info.play_dev, 60), TAG, "Failed to set output volume");
    ESP_RETURN_ON_ERROR(esp_codec_dev_set_in_gain(s_app.board_info.rec_dev, 26.0), TAG, "Failed to set input gain");
    return ESP_OK;
}

static esp_err_t test_recorder_module(module_test_stats_t *stats)
{
    uint32_t i = 0;
    uint8_t audio_data[AUDIO_BUFFER_SIZE] = {0};
    av_processor_encoder_config_t encoder_cfg = {0};

    stats_begin(stats, "recorder");

    encoder_cfg.format = AV_PROCESSOR_FORMAT_ID_PCM;
    encoder_cfg.params.pcm.audio_info.sample_rate = 16000;
    encoder_cfg.params.pcm.audio_info.sample_bits = 16;
    encoder_cfg.params.pcm.audio_info.channels = 1;
    encoder_cfg.params.pcm.audio_info.frame_duration = 20;

    for (i = 0; i < TEST_ITERATIONS; i++) {
        audio_recorder_handle_t recorder = NULL;
        audio_recorder_config_t recorder_config = DEFAULT_AUDIO_RECORDER_CONFIG();
        TickType_t start_tick = xTaskGetTickCount();
        size_t before_open = get_free_8bit();
        size_t after_open = 0;
        size_t after_close = 0;

        recorder_config.encoder_cfg = encoder_cfg;
        ESP_RETURN_ON_ERROR(audio_recorder_open(&recorder_config, &recorder), TAG, "Failed to open recorder");
        after_open = get_free_8bit();
        stats_update_min(stats);

        while ((xTaskGetTickCount() - start_tick) < pdMS_TO_TICKS(TEST_DELAY_MS)) {
            int ret = audio_recorder_read_data(recorder, audio_data, AUDIO_BUFFER_SIZE);
            if (ret < 0) {
                vTaskDelay(pdMS_TO_TICKS(20));
            }
        }

        ESP_RETURN_ON_ERROR(audio_recorder_close(recorder), TAG, "Failed to close recorder");
        vTaskDelay(pdMS_TO_TICKS(TEST_DELAY_MS));
        after_close = get_free_8bit();
        stats_record_iteration(stats, i, before_open, after_open, after_close);
    }

    stats_finish(stats, true);
    return ESP_OK;
}

static esp_err_t test_feeder_module(module_test_stats_t *stats)
{
    uint32_t i = 0;
    uint8_t silence[FEEDER_PCM_FRAME_BYTES] = {0};
    av_processor_decoder_config_t decoder_cfg = {0};

    stats_begin(stats, "feeder");

    decoder_cfg.format = AV_PROCESSOR_FORMAT_ID_PCM;
    decoder_cfg.params.pcm.audio_info.sample_rate = 16000;
    decoder_cfg.params.pcm.audio_info.sample_bits = 16;
    decoder_cfg.params.pcm.audio_info.channels = 1;
    decoder_cfg.params.pcm.audio_info.frame_duration = 20;

    for (i = 0; i < TEST_ITERATIONS; i++) {
        audio_feeder_handle_t feeder = NULL;
        audio_feeder_config_t feeder_config = DEFAULT_AUDIO_FEEDER_CONFIG();
        size_t before_open = get_free_8bit();
        size_t after_open = 0;
        size_t after_close = 0;

        feeder_config.decoder_cfg = decoder_cfg;
        ESP_RETURN_ON_ERROR(audio_feeder_open(&feeder_config, &feeder), TAG, "Failed to open feeder");
        ESP_RETURN_ON_ERROR(audio_feeder_start(feeder), TAG, "Failed to start feeder");
        after_open = get_free_8bit();
        stats_update_min(stats);

        (void)audio_feeder_feed_data(feeder, silence, sizeof(silence));
        vTaskDelay(pdMS_TO_TICKS(TEST_DELAY_MS));

        ESP_RETURN_ON_ERROR(audio_feeder_stop(feeder), TAG, "Failed to stop feeder");
        ESP_RETURN_ON_ERROR(audio_feeder_close(feeder), TAG, "Failed to close feeder");
        vTaskDelay(pdMS_TO_TICKS(TEST_DELAY_MS));
        after_close = get_free_8bit();
        stats_record_iteration(stats, i, before_open, after_open, after_close);
    }

    stats_finish(stats, true);
    return ESP_OK;
}

static esp_err_t test_playback_module(module_test_stats_t *stats)
{
    uint32_t i = 0;

    stats_begin(stats, "playback");

    for (i = 0; i < TEST_ITERATIONS; i++) {
        audio_play_handle_t playback = NULL;
        audio_play_config_t playback_config = DEFAULT_AUDIO_PLAY_CONFIG();
        size_t before_open = get_free_8bit();
        size_t after_open = 0;
        size_t after_close = 0;

        ESP_RETURN_ON_ERROR(audio_play_open(&playback_config, &playback), TAG, "Failed to open playback");
        after_open = get_free_8bit();
        stats_update_min(stats);
        vTaskDelay(pdMS_TO_TICKS(TEST_DELAY_MS));

        ESP_RETURN_ON_ERROR(audio_play_close(playback), TAG, "Failed to close playback");
        vTaskDelay(pdMS_TO_TICKS(TEST_DELAY_MS));
        after_close = get_free_8bit();
        stats_record_iteration(stats, i, before_open, after_open, after_close);
    }

    stats_finish(stats, true);
    return ESP_OK;
}

static esp_err_t test_prompt_module(module_test_stats_t *stats)
{
    uint32_t i = 0;

    stats_begin(stats, "prompt");

    for (i = 0; i < TEST_ITERATIONS; i++) {
        audio_play_handle_t prompt = NULL;
        audio_play_config_t prompt_config = DEFAULT_AUDIO_PLAY_PROMPT_CONFIG();
        size_t before_open = get_free_8bit();
        size_t after_open = 0;
        size_t after_close = 0;

        ESP_RETURN_ON_ERROR(audio_play_open(&prompt_config, &prompt), TAG, "Failed to open prompt");
        after_open = get_free_8bit();
        stats_update_min(stats);
        vTaskDelay(pdMS_TO_TICKS(TEST_DELAY_MS));

        ESP_RETURN_ON_ERROR(audio_play_close(prompt), TAG, "Failed to close prompt");
        vTaskDelay(pdMS_TO_TICKS(TEST_DELAY_MS));
        after_close = get_free_8bit();
        stats_record_iteration(stats, i, before_open, after_open, after_close);
    }

    stats_finish(stats, true);
    return ESP_OK;
}

static void run_module_test(const char *name, module_test_fn_t fn, module_test_stats_t *stats)
{
    esp_err_t ret = ESP_OK;

    ESP_LOGI(TAG, "========== Start %s test ==========", name);
    log_heap_snapshot(name);
    ret = fn(stats);
    if (ret != ESP_OK) {
        stats_finish(stats, false);
        ESP_LOGE(TAG, "%s test failed: %s", name, esp_err_to_name(ret));
    }
    stats_print_summary(stats);
    log_heap_snapshot(name);
    ESP_LOGI(TAG, "========== End %s test ==========", name);
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    module_test_stats_t recorder_stats;
    module_test_stats_t feeder_stats;
    module_test_stats_t playback_stats;
    module_test_stats_t prompt_stats;
    size_t boot_before = get_free_8bit();
    size_t board_ready = 0;
    size_t manager_before = 0;
    size_t manager_after = 0;
    size_t manager_end = 0;
    size_t final_end = 0;

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    log_heap_snapshot("boot");
    ESP_ERROR_CHECK(setup_board_adapter());
    log_heap_snapshot("board_ready");
    board_ready = get_free_8bit();
    manager_before = get_free_8bit();
    ESP_ERROR_CHECK(setup_audio_manager());
    manager_after = get_free_8bit();
    ESP_LOGI(TAG, "[summary] manager init cost=%" PRId32 " free_before=%u free_after=%u",
             diff_size(manager_before, manager_after),
             (unsigned)manager_before, (unsigned)manager_after);

    run_module_test("recorder", test_recorder_module, &recorder_stats);
    run_module_test("feeder", test_feeder_module, &feeder_stats);
    run_module_test("playback", test_playback_module, &playback_stats);
    run_module_test("prompt", test_prompt_module, &prompt_stats);

    if (s_app.board_info.play_dev) {
        esp_codec_dev_close(s_app.board_info.play_dev);
    }
    if (s_app.board_info.rec_dev) {
        esp_codec_dev_close(s_app.board_info.rec_dev);
    }
    if (s_app.manager_initialized) {
        ESP_ERROR_CHECK(audio_manager_deinit());
        s_app.manager_initialized = false;
    }
    manager_end = get_free_8bit();

    ESP_LOGI(TAG, "========== Final Summary ==========");
    stats_print_summary(&recorder_stats);
    stats_print_summary(&feeder_stats);
    stats_print_summary(&playback_stats);
    stats_print_summary(&prompt_stats);
    ESP_LOGI(TAG, "[summary] manager final_retained=%" PRId32 " free_after_deinit=%u",
             diff_size(manager_before, manager_end), (unsigned)manager_end);

    if (s_app.board_initialized) {
        ESP_ERROR_CHECK(esp_board_manager_adapter_deinit());
        s_app.board_initialized = false;
    }
    final_end = get_free_8bit();
    ESP_LOGI(TAG, "[summary] board final_retained=%" PRId32 " free_after_board_deinit=%u",
             diff_size(board_ready, final_end), (unsigned)final_end);
    ESP_LOGI(TAG, "[summary] total final_retained_from_boot=%" PRId32 " free_after_all=%u",
             diff_size(boot_before, final_end), (unsigned)final_end);
    log_heap_snapshot("done");

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

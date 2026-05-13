/*
 * SPDX-FileCopyrightText: 2025 Espressif Systems (Shanghai) CO., LTD
 * SPDX-License-Identifier: LicenseRef-Espressif-Modified-MIT
 *
 * See LICENSE file for details.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "unity.h"
#include "av_processor_type.h"
#include "audio_processor.h"
#include "video_processor.h"

static const char *TAG = "TEST_APP_AV_PROCESSOR";

typedef enum {
    AUDIO_CODEC_FORMAT_PCM = 0,
    AUDIO_CODEC_FORMAT_G711A,
    AUDIO_CODEC_FORMAT_OPUS,
} audio_codec_format_t;

static esp_err_t test_audio_read_cb(uint8_t *data, int data_size, void *ctx)
{
    (void)ctx;
    if (!data || data_size <= 0) {
        return ESP_FAIL;
    }
    memset(data, 0, data_size);
    return ESP_OK;
}

static esp_err_t test_audio_write_cb(uint8_t *data, int data_size, void *ctx)
{
    (void)data;
    (void)ctx;
    return data_size >= 0 ? ESP_OK : ESP_FAIL;
}

static void configure_audio_codec(audio_codec_format_t format, av_processor_encoder_config_t *recorder_cfg, av_processor_decoder_config_t *feeder_cfg)
{
    if (format == AUDIO_CODEC_FORMAT_G711A) {
        recorder_cfg->format = AV_PROCESSOR_FORMAT_ID_G711A;
        recorder_cfg->params.g711.audio_info.sample_rate = 16000;
        recorder_cfg->params.g711.audio_info.sample_bits = 16;
        recorder_cfg->params.g711.audio_info.channels = 1;
        recorder_cfg->params.g711.audio_info.frame_duration = 20;
    }
    else if (format == AUDIO_CODEC_FORMAT_OPUS) {
        recorder_cfg->format = AV_PROCESSOR_FORMAT_ID_OPUS;
        recorder_cfg->params.opus.audio_info.sample_rate = 16000;
        recorder_cfg->params.opus.audio_info.sample_bits = 16;
        recorder_cfg->params.opus.audio_info.channels = 1;
        recorder_cfg->params.opus.audio_info.frame_duration = 60;
        recorder_cfg->params.opus.enable_vbr = false;
        recorder_cfg->params.opus.bitrate = 24000;
    }
    if (format == AUDIO_CODEC_FORMAT_G711A) {
        feeder_cfg->format = AV_PROCESSOR_FORMAT_ID_G711A;
        feeder_cfg->params.g711.audio_info.sample_rate = 16000;
        feeder_cfg->params.g711.audio_info.sample_bits = 16;
        feeder_cfg->params.g711.audio_info.channels = 1;
        feeder_cfg->params.g711.audio_info.frame_duration = 20;
    } else if (format == AUDIO_CODEC_FORMAT_OPUS) {
        feeder_cfg->format = AV_PROCESSOR_FORMAT_ID_OPUS;
        feeder_cfg->params.opus.audio_info.sample_rate = 16000;
        feeder_cfg->params.opus.audio_info.sample_bits = 16;
        feeder_cfg->params.opus.audio_info.channels = 1;
        feeder_cfg->params.opus.audio_info.frame_duration = 60;
    }
}

static audio_manager_config_t default_audio_manager_config(void)
{
    audio_manager_config_t config = DEFAULT_AUDIO_MANAGER_CONFIG();
    config.play_io.write_cb = test_audio_write_cb;
    config.rec_io.read_cb = test_audio_read_cb;
    strncpy(config.mic_layout, "RMNM", sizeof(config.mic_layout) - 1);
    config.mic_layout[sizeof(config.mic_layout) - 1] = '\0';
    config.board_bits = 16;
    config.board_channels = 1;
    return config;
}

typedef struct {
    size_t free_8bit;
    size_t free_32bit;
} heap_snapshot_t;

static heap_snapshot_t heap_snapshot_take(void)
{
    heap_snapshot_t snap = {
        .free_8bit = heap_caps_get_free_size(MALLOC_CAP_8BIT),
        .free_32bit = heap_caps_get_free_size(MALLOC_CAP_32BIT),
    };
    return snap;
}

static void assert_heap_leak_below(const char *case_name, heap_snapshot_t before, size_t threshold_8bit, size_t threshold_32bit)
{
    heap_snapshot_t after = heap_snapshot_take();
    size_t leak_8bit = (before.free_8bit > after.free_8bit) ? (before.free_8bit - after.free_8bit) : 0;
    size_t leak_32bit = (before.free_32bit > after.free_32bit) ? (before.free_32bit - after.free_32bit) : 0;
    ESP_LOGI(TAG, "[%s] 8bit before=%u after=%u leak=%u threshold=%u",
             case_name, (unsigned)before.free_8bit, (unsigned)after.free_8bit,
             (unsigned)leak_8bit, (unsigned)threshold_8bit);
    ESP_LOGI(TAG, "[%s] 32bit before=%u after=%u leak=%u threshold=%u",
             case_name, (unsigned)before.free_32bit, (unsigned)after.free_32bit,
             (unsigned)leak_32bit, (unsigned)threshold_32bit);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32((uint32_t)leak_8bit, (uint32_t)threshold_8bit);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32((uint32_t)leak_32bit, (uint32_t)threshold_32bit);
}

#define RECORDER_READ_BUF_SIZE 1024
#define RECORDER_READ_TASK_STACK 4096

typedef struct {
    TaskHandle_t task_handle;
    volatile bool stop_flag;
    uint8_t *read_buf;
    audio_recorder_handle_t recorder;
} recorder_read_task_ctx_t;

static void recorder_read_task(void *arg)
{
    recorder_read_task_ctx_t *ctx = (recorder_read_task_ctx_t *)arg;
    while (!ctx->stop_flag) {
        int ret = audio_recorder_read_data(ctx->recorder, ctx->read_buf, RECORDER_READ_BUF_SIZE);
        if (ret < 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    vTaskDelete(NULL);
}

static void recorder_read_task_start(recorder_read_task_ctx_t *ctx)
{
    ctx->stop_flag = false;
    ctx->read_buf = malloc(RECORDER_READ_BUF_SIZE);
    TEST_ASSERT_NOT_NULL(ctx->read_buf);
    BaseType_t ok = xTaskCreate(recorder_read_task, "rec_read", RECORDER_READ_TASK_STACK, ctx, 5, &ctx->task_handle);
    TEST_ASSERT_EQUAL(pdPASS, ok);
}

static void recorder_read_task_stop(recorder_read_task_ctx_t *ctx)
{
    ctx->stop_flag = true;
    vTaskDelay(pdMS_TO_TICKS(150));
    free(ctx->read_buf);
    ctx->read_buf = NULL;
    ctx->task_handle = NULL;
}

TEST_CASE("test audio manager init and deinit", "[av_processor]")
{
    audio_manager_config_t config = default_audio_manager_config();
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
}

TEST_CASE("test audio manager invalid args", "[av_processor]")
{
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_manager_init(NULL));
}

TEST_CASE("test audio playback open and close", "[av_processor]")
{
    audio_manager_config_t config = default_audio_manager_config();
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));
    vTaskDelay(pdMS_TO_TICKS(100));

    audio_playback_config_t playback_config = DEFAULT_AUDIO_PLAYBACK_CONFIG();
    for (int i = 0; i < 5; i++) {
        audio_playback_handle_t playback = NULL;
        esp_err_t ret = audio_playback_open(&playback_config, &playback);
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (ret == ESP_OK) {
            TEST_ASSERT_EQUAL(ESP_OK, audio_playback_close(playback));
            playback = NULL;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
    vTaskDelay(pdMS_TO_TICKS(100));
}

TEST_CASE("test audio recorder open and close (SR and VC model switch)", "[av_processor]")
{
    audio_manager_config_t config = default_audio_manager_config();
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));
    vTaskDelay(pdMS_TO_TICKS(100));

    recorder_read_task_ctx_t read_ctx = {0};

    audio_recorder_config_t recorder_config = DEFAULT_AUDIO_RECORDER_CONFIG();
    av_processor_afe_config_t afe_config = DEFAULT_AV_PROCESSOR_AFE_CONFIG();
    av_processor_encoder_config_t recorder_cfg = {0};
    av_processor_decoder_config_t feeder_cfg = {0};

    configure_audio_codec(AUDIO_CODEC_FORMAT_G711A, &recorder_cfg, &feeder_cfg);
    (void)feeder_cfg;
    memcpy(&recorder_config.afe_config, &afe_config, sizeof(av_processor_afe_config_t));
    memcpy((void *)&recorder_config.encoder_cfg, &recorder_cfg, sizeof(av_processor_encoder_config_t));
    int recorder_count = 0;
    audio_recorder_handle_t recorder = NULL;
    for (int i = 0; i < 10; i++) {
        ESP_LOGI(TAG, "test audio recorder open and close (SR and VC model switch), count: %d", i);
        if (recorder_count % 2 == 0) {
            recorder_config.afe_config.frontend_type = AV_PROCESSOR_FRONTEND_TYPE_AFE;
            recorder_config.afe_config.mode.afe.afe_type = AFE_TYPE_SR;
            recorder_config.afe_config.mode.afe.algo_mask |= AV_PROCESSOR_AFE_FLAG_AI_MODE_WAKEUP;
        } else {
            recorder_config.afe_config.frontend_type = AV_PROCESSOR_FRONTEND_TYPE_AFE;
            recorder_config.afe_config.mode.afe.afe_type = AFE_TYPE_VC;
            recorder_config.afe_config.mode.afe.algo_mask &= ~AV_PROCESSOR_AFE_FLAG_AI_MODE_WAKEUP;
        }
        recorder_count++;
        ESP_LOGI(TAG, "start open recorder");
        esp_err_t ret = audio_recorder_open(&recorder_config, &recorder);
        if (ret == ESP_OK) {
            read_ctx.recorder = recorder;
            recorder_read_task_start(&read_ctx);
        }
        vTaskDelay(pdMS_TO_TICKS(500));
        ESP_LOGI(TAG, "start close recorder");
        if (ret == ESP_OK) {
            recorder_read_task_stop(&read_ctx);
            TEST_ASSERT_EQUAL(ESP_OK, audio_recorder_close(recorder));
            recorder = NULL;
        }
        ESP_LOGI(TAG, "end close recorder");
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
    vTaskDelay(pdMS_TO_TICKS(100));
}

TEST_CASE("test audio recorder pause and resume", "[av_processor]")
{
    audio_manager_config_t config = default_audio_manager_config();
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));
    vTaskDelay(pdMS_TO_TICKS(100));

    audio_recorder_handle_t recorder = NULL;
    recorder_read_task_ctx_t read_ctx = {0};

    audio_recorder_config_t recorder_config = DEFAULT_AUDIO_RECORDER_CONFIG();
    recorder_config.encoder_cfg.format = AV_PROCESSOR_FORMAT_ID_PCM;
    recorder_config.encoder_cfg.params.pcm.audio_info.sample_rate = 16000;
    recorder_config.encoder_cfg.params.pcm.audio_info.sample_bits = 16;
    recorder_config.encoder_cfg.params.pcm.audio_info.channels = 1;
    recorder_config.encoder_cfg.params.pcm.audio_info.frame_duration = 20;

    TEST_ASSERT_EQUAL(ESP_OK, audio_recorder_open(&recorder_config, &recorder));
    read_ctx.recorder = recorder;
    recorder_read_task_start(&read_ctx);
    vTaskDelay(pdMS_TO_TICKS(2000));
    for (int i = 0; i < 10; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        ESP_LOGI(TAG, "test audio pause count: %d", i);
        TEST_ASSERT_EQUAL(ESP_OK, audio_recorder_pause(recorder));
        vTaskDelay(pdMS_TO_TICKS(2000));
        ESP_LOGI(TAG, "test audio resume count: %d", i);
        TEST_ASSERT_EQUAL(ESP_OK, audio_recorder_resume(recorder));
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    recorder_read_task_stop(&read_ctx);
    TEST_ASSERT_EQUAL(ESP_OK, audio_recorder_close(recorder));

    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
    vTaskDelay(pdMS_TO_TICKS(100));
}

TEST_CASE("test audio feeder open and close", "[av_processor]")
{
    audio_manager_config_t config = default_audio_manager_config();
    config.board_bits = 32;
    config.board_channels = 2;
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));
    vTaskDelay(pdMS_TO_TICKS(100));

    audio_feeder_config_t feeder_config = DEFAULT_AUDIO_FEEDER_CONFIG();
    feeder_config.decoder_cfg.format = AV_PROCESSOR_FORMAT_ID_PCM;
    for (int i = 0; i < 20; i++) {
        ESP_LOGI(TAG, "test audio feeder open and close, count: %d", i);
        audio_feeder_handle_t feeder = NULL;
        esp_err_t ret = audio_feeder_open(&feeder_config, &feeder);
        vTaskDelay(pdMS_TO_TICKS(500));
        if (ret == ESP_OK) {
            TEST_ASSERT_EQUAL(ESP_OK, audio_feeder_close(feeder));
            feeder = NULL;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
    vTaskDelay(pdMS_TO_TICKS(100));
}

TEST_CASE("test audio prompt open and close idle repeatedly", "[av_processor]")
{
    audio_manager_config_t config = default_audio_manager_config();
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));

    audio_prompt_config_t prompt_config = DEFAULT_AUDIO_PROMPT_CONFIG();
    for (int i = 0; i < 20; i++) {
        audio_prompt_handle_t prompt = NULL;
        esp_err_t ret = audio_prompt_open(&prompt_config, &prompt);
        if (ret == ESP_OK) {
            TEST_ASSERT_EQUAL(ESP_OK, audio_prompt_close(prompt));
            prompt = NULL;
        }
    }

    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
}

TEST_CASE("test invalid args on public APIs", "[av_processor]")
{
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_playback_open(NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_playback_play(NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_playback_play_to_end(NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_prompt_open(NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_prompt_play(NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_recorder_open(NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_recorder_pause(NULL));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_recorder_resume(NULL));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_recorder_read_data(NULL, NULL, 128));

    uint8_t buf[16] = {0};
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_recorder_read_data(NULL, buf, 0));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_feeder_open(NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_feeder_feed_data(NULL, NULL, 16));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_feeder_feed_data(NULL, buf, 0));
}

TEST_CASE("test video invalid handles and configs", "[av_processor]")
{
    TEST_ASSERT_NULL(video_render_open(NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, video_render_set_mode(NULL, true));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, video_render_start(NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, video_render_stop(NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, video_render_feed_frame(NULL, NULL));
    video_render_close(NULL);
    video_capture_config_t capture_cfg = {0};
    TEST_ASSERT_NULL(video_capture_open(NULL));
    capture_cfg.sink_num = 0;
    TEST_ASSERT_NULL(video_capture_open(&capture_cfg));
    capture_cfg.sink_num = DEFAULT_VID_MAX_PATH + 1;
    TEST_ASSERT_NULL(video_capture_open(&capture_cfg));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, video_capture_start(NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, video_capture_fetch_frame_acquire(NULL, 0, NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, video_capture_fetch_frame_release(NULL, 0, NULL));
    video_capture_close(NULL);
}

TEST_CASE("test leak playback open close loop", "[av_processor][leak]")
{
    audio_manager_config_t config = default_audio_manager_config();
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));

    audio_playback_config_t playback_config = DEFAULT_AUDIO_PLAYBACK_CONFIG();
    heap_snapshot_t before = heap_snapshot_take();
    for (int i = 0; i < 30; i++) {
        audio_playback_handle_t playback = NULL;
        esp_err_t ret = audio_playback_open(&playback_config, &playback);
        if (ret == ESP_OK) {
            TEST_ASSERT_EQUAL(ESP_OK, audio_playback_close(playback));
            playback = NULL;
        }
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    assert_heap_leak_below("playback_open_close", before, 1024, 1024);

    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
}

TEST_CASE("test leak prompt open close loop", "[av_processor][leak]")
{
    audio_manager_config_t config = default_audio_manager_config();
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));

    audio_prompt_config_t prompt_config = DEFAULT_AUDIO_PROMPT_CONFIG();
    heap_snapshot_t before = heap_snapshot_take();
    for (int i = 0; i < 30; i++) {
        audio_prompt_handle_t prompt = NULL;
        esp_err_t ret = audio_prompt_open(&prompt_config, &prompt);
        if (ret == ESP_OK) {
            TEST_ASSERT_EQUAL(ESP_OK, audio_prompt_close(prompt));
            prompt = NULL;
        }
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    assert_heap_leak_below("prompt_open_close", before, 1024, 1024);

    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
}

TEST_CASE("test leak feeder open close loop", "[av_processor][leak]")
{
    audio_manager_config_t config = default_audio_manager_config();
    config.board_bits = 32;
    config.board_channels = 2;
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));

    audio_feeder_config_t feeder_config = DEFAULT_AUDIO_FEEDER_CONFIG();
    feeder_config.decoder_cfg.format = AV_PROCESSOR_FORMAT_ID_PCM;
    heap_snapshot_t before = heap_snapshot_take();
    for (int i = 0; i < 20; i++) {
        audio_feeder_handle_t feeder = NULL;
        esp_err_t ret = audio_feeder_open(&feeder_config, &feeder);
        if (ret == ESP_OK) {
            TEST_ASSERT_EQUAL(ESP_OK, audio_feeder_close(feeder));
            feeder = NULL;
        }
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    assert_heap_leak_below("feeder_open_close", before, 1536, 1536);

    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
}

TEST_CASE("test leak recorder open failure loop", "[av_processor][leak]")
{
    audio_manager_config_t config = default_audio_manager_config();
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));

    audio_recorder_config_t recorder_config = DEFAULT_AUDIO_RECORDER_CONFIG();
    recorder_config.encoder_cfg.format = AV_PROCESSOR_FORMAT_ID_PCM;
    recorder_config.encoder_cfg.params.pcm.audio_info.sample_rate = 16000;
    recorder_config.encoder_cfg.params.pcm.audio_info.sample_bits = 16;
    recorder_config.encoder_cfg.params.pcm.audio_info.channels = 1;
    recorder_config.encoder_cfg.params.pcm.audio_info.frame_duration = 20;

    heap_snapshot_t before = heap_snapshot_take();
    for (int i = 0; i < 20; i++) {
        audio_recorder_handle_t recorder = NULL;
        esp_err_t ret = audio_recorder_open(&recorder_config, &recorder);
        if (ret == ESP_OK) {
            TEST_ASSERT_EQUAL(ESP_OK, audio_recorder_close(recorder));
        }
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    assert_heap_leak_below("recorder_open_loop", before, 2048, 2048);

    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
}

TEST_CASE("test leak manager init deinit loop", "[av_processor][leak]")
{
    heap_snapshot_t before = heap_snapshot_take();
    for (int i = 0; i < 50; i++) {
        audio_manager_config_t config = default_audio_manager_config();
        TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));
        TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    assert_heap_leak_below("manager_init_deinit", before, 512, 512);
}

TEST_CASE("test leak feeder run stop loop", "[av_processor][leak]")
{
    audio_manager_config_t config = default_audio_manager_config();
    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_init(&config));

    audio_feeder_config_t feeder_config = DEFAULT_AUDIO_FEEDER_CONFIG();
    feeder_config.decoder_cfg.format = AV_PROCESSOR_FORMAT_ID_PCM;
    audio_feeder_handle_t feeder = NULL;
    esp_err_t open_ret = audio_feeder_open(&feeder_config, &feeder);
    if (open_ret == ESP_OK) {
        heap_snapshot_t before = heap_snapshot_take();
        for (int i = 0; i < 30; i++) {
            TEST_ASSERT_EQUAL(ESP_OK, audio_feeder_start(feeder));
            TEST_ASSERT_EQUAL(ESP_OK, audio_feeder_stop(feeder));
        }
        vTaskDelay(pdMS_TO_TICKS(50));
        assert_heap_leak_below("feeder_run_stop", before, 1024, 1024);
        TEST_ASSERT_EQUAL(ESP_OK, audio_feeder_close(feeder));
        feeder = NULL;
    }

    TEST_ASSERT_EQUAL(ESP_OK, audio_manager_deinit());
}

TEST_CASE("test leak invalid arg storm", "[av_processor][leak]")
{
    heap_snapshot_t before = heap_snapshot_take();
    uint8_t buf[16] = {0};
    for (int i = 0; i < 200; i++) {
        (void)audio_manager_init(NULL);
        (void)audio_playback_open(NULL, NULL);
        (void)audio_playback_play(NULL, NULL);
        (void)audio_prompt_open(NULL, NULL);
        (void)audio_prompt_play(NULL, NULL);
        (void)audio_recorder_open(NULL, NULL);
        (void)audio_recorder_read_data(NULL, NULL, 32);
        (void)audio_recorder_read_data(NULL, buf, 0);
        (void)audio_feeder_open(NULL, NULL);
        (void)audio_feeder_feed_data(NULL, NULL, 16);
        (void)audio_feeder_feed_data(NULL, buf, 0);
        (void)video_render_open(NULL);
        (void)video_capture_open(NULL);
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    assert_heap_leak_below("invalid_arg_storm", before, 512, 512);
}

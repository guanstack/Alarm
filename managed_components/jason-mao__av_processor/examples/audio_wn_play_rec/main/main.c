/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO., LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <inttypes.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "esp_check.h"
#include "esp_codec_dev.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_partition.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#include "audio_processor.h"
#include "esp_board_manager_includes.h"
#include "dev_audio_codec.h"

static const char *TAG = "AUDIO_WN_PLAY_REC";

#define REC_READ_SIZE (1024)
#define FLASH_RECORD_SIZE (256 * 1024)
#define FLASH_RECORD_LABEL "recdata"
#define FLASH_FRAME_MAGIC 0x4F50
#define FLASH_FRAME_ALIGN 4
#define OPUS_FRAME_LEN_MIN 8
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_SSID          "xtworks"
#define WIFI_PASS          "esp123456"

static audio_recorder_handle_t s_recorder = NULL;
static audio_feeder_handle_t   s_feeder = NULL;
static volatile bool           s_wakeup_detected = false;
static EventGroupHandle_t      s_wifi_event_group = NULL;
static size_t                  s_last_mem_total = 0;
static size_t                  s_last_mem_internal = 0;
static uint32_t                s_flash_frame_count = 0;
static uint32_t                s_flash_read_frame_count = 0;

typedef struct {
    uint16_t magic;
    uint16_t len;
} flash_frame_header_t;

static void log_mem_step(const char *step)
{
    size_t total = heap_caps_get_free_size(MALLOC_CAP_DEFAULT);
    size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);

    if (s_last_mem_total == 0) {
        ESP_LOGI(TAG, "[MEM] %s baseline: total=%u, internal=%u",
                 step, (unsigned)total, (unsigned)internal);
    } else {
        ESP_LOGI(TAG, "[MEM] %s delta: total=%d, internal=%d",
                 step,
                 (int)total - (int)s_last_mem_total,
                 (int)internal - (int)s_last_mem_internal);
    }
    s_last_mem_total = total;
    s_last_mem_internal = internal;
    ESP_GMF_MEM_SHOW(TAG);
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    (void)arg;
    (void)event_data;

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
        return;
    }
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "Wi-Fi disconnected, retry");
        esp_wifi_connect();
        xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        return;
    }
    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Wi-Fi connected, ip:" IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static esp_err_t wifi_init_sta(void)
{
    log_mem_step("wifi_init_begin");

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "Failed to erase NVS");
        ret = nvs_flash_init();
    }
    ESP_RETURN_ON_ERROR(ret, TAG, "Failed to init NVS");

    s_wifi_event_group = xEventGroupCreate();
    ESP_RETURN_ON_FALSE(s_wifi_event_group != NULL, ESP_ERR_NO_MEM, TAG, "Failed to create Wi-Fi event group");

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "Failed to init netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "Failed to create event loop");
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "Failed to init Wi-Fi");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL), TAG, "Failed to register Wi-Fi event");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL), TAG, "Failed to register IP event");

    wifi_config_t wifi_config = {
        .sta = {
            .scan_method = WIFI_FAST_SCAN,
            .sort_method = WIFI_CONNECT_AP_BY_SIGNAL,
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    strcpy((char *)wifi_config.sta.ssid, WIFI_SSID);
    strcpy((char *)wifi_config.sta.password, WIFI_PASS);

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "Failed to set Wi-Fi mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wifi_config), TAG, "Failed to set Wi-Fi config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Failed to start Wi-Fi");
    log_mem_step("wifi_started");

    ESP_LOGI(TAG, "Connecting Wi-Fi SSID:%s", WIFI_SSID);
    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group, WIFI_CONNECTED_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(30000));
    ESP_RETURN_ON_FALSE((bits & WIFI_CONNECTED_BIT) != 0, ESP_ERR_TIMEOUT, TAG, "Wi-Fi connect timeout");
    log_mem_step("wifi_connected");
    return ESP_OK;
}

static esp_err_t board_audio_write_cb(uint8_t *data, int data_size, void *ctx)
{
    esp_codec_dev_handle_t play_dev = (esp_codec_dev_handle_t)ctx;
    return esp_codec_dev_write(play_dev, data, data_size) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL;
}

static esp_err_t board_audio_read_cb(uint8_t *data, int data_size, void *ctx)
{
    esp_codec_dev_handle_t rec_dev = (esp_codec_dev_handle_t)ctx;
    return esp_codec_dev_read(rec_dev, data, data_size) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL;
}

static void audio_recorder_event_cb(audio_recorder_handle_t recorder, void *event, void *ctx)
{
    (void)recorder;
    (void)ctx;

    audio_recorder_wn_event_t *wn_event = (audio_recorder_wn_event_t *)event;
    if (wn_event == NULL) {
        ESP_LOGW(TAG, "WakeNet callback got NULL event");
        return;
    }
    s_wakeup_detected = true;
    ESP_LOGI(TAG, "Wake word detected, trigger channel: %" PRIi32, wn_event->trigger_ch);
}

static const esp_partition_t *find_record_partition(void)
{
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                           ESP_PARTITION_SUBTYPE_ANY,
                                                           FLASH_RECORD_LABEL);
    if (part == NULL) {
        ESP_LOGE(TAG, "Partition %s not found", FLASH_RECORD_LABEL);
        return NULL;
    }
    if (part->size < FLASH_RECORD_SIZE) {
        ESP_LOGE(TAG, "Partition %s too small: %u", FLASH_RECORD_LABEL, (unsigned)part->size);
        return NULL;
    }
    ESP_LOGI(TAG, "Record partition %s offset=0x%" PRIx32 " size=%u",
             part->label, part->address, (unsigned)part->size);
    return part;
}

static esp_err_t prepare_record_partition(const esp_partition_t *part)
{
    ESP_RETURN_ON_FALSE(part != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid record partition");
    ESP_LOGI(TAG, "Erasing record partition...");
    return esp_partition_erase_range(part, 0, part->size);
}

static size_t flash_align_up(size_t size)
{
    return (size + FLASH_FRAME_ALIGN - 1) & ~(FLASH_FRAME_ALIGN - 1);
}

static esp_err_t flash_write_aligned(const esp_partition_t *part, size_t offset, const uint8_t *data, size_t len)
{
    size_t aligned_len = len & ~(FLASH_FRAME_ALIGN - 1);
    uint8_t tail[FLASH_FRAME_ALIGN] = {0};

    if (aligned_len > 0) {
        ESP_RETURN_ON_ERROR(esp_partition_write(part, offset, data, aligned_len), TAG, "Failed to write aligned payload");
    }
    if (aligned_len < len) {
        size_t tail_len = len - aligned_len;
        memcpy(tail, data + aligned_len, tail_len);
        ESP_RETURN_ON_ERROR(esp_partition_write(part, offset + aligned_len, tail, sizeof(tail)), TAG, "Failed to write tail payload");
    }
    return ESP_OK;
}

static esp_err_t flash_write_frame(const esp_partition_t *part, size_t *offset, const uint8_t *data, uint16_t len)
{
    flash_frame_header_t header = {
        .magic = FLASH_FRAME_MAGIC,
        .len = len,
    };
    size_t payload_size = flash_align_up(len);

    ESP_RETURN_ON_FALSE(part != NULL && offset != NULL && data != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid flash write args");
    ESP_RETURN_ON_FALSE(len > 0, ESP_ERR_INVALID_ARG, TAG, "Invalid frame length");
    ESP_RETURN_ON_FALSE(len >= OPUS_FRAME_LEN_MIN, ESP_ERR_INVALID_SIZE, TAG, "Frame too short for OPUS");
    ESP_RETURN_ON_FALSE((*offset + sizeof(header) + payload_size) <= FLASH_RECORD_SIZE,
                        ESP_ERR_NO_MEM, TAG, "Flash record partition full");

    ESP_RETURN_ON_ERROR(esp_partition_write(part, *offset, &header, sizeof(header)), TAG, "Failed to write frame header");
    *offset += sizeof(header);
    ESP_RETURN_ON_ERROR(flash_write_aligned(part, *offset, data, len), TAG, "Failed to write frame payload");
    *offset += payload_size;
    s_flash_frame_count++;
    if (s_flash_frame_count <= 10) {
        ESP_LOGI(TAG, "Flash write frame #%" PRIu32 " len=%u offset=%u",
                 s_flash_frame_count, len, (unsigned)*offset);
    }
    return ESP_OK;
}

static esp_err_t flash_read_frame(const esp_partition_t *part, size_t used_size, size_t *offset, uint8_t *data, size_t buf_size, uint16_t *out_len)
{
    flash_frame_header_t header = {0};
    size_t payload_size = 0;

    ESP_RETURN_ON_FALSE(part != NULL && offset != NULL && data != NULL && out_len != NULL,
                        ESP_ERR_INVALID_ARG, TAG, "Invalid flash read args");
    ESP_RETURN_ON_FALSE((*offset + sizeof(header)) <= used_size, ESP_ERR_INVALID_SIZE, TAG, "No flash frame header");

    ESP_RETURN_ON_ERROR(esp_partition_read(part, *offset, &header, sizeof(header)), TAG, "Failed to read frame header");
    ESP_RETURN_ON_FALSE(header.magic == FLASH_FRAME_MAGIC, ESP_ERR_INVALID_CRC, TAG, "Invalid flash frame magic");
    ESP_RETURN_ON_FALSE(header.len >= OPUS_FRAME_LEN_MIN && header.len <= buf_size,
                        ESP_ERR_INVALID_SIZE, TAG, "Invalid flash frame length");
    payload_size = flash_align_up(header.len);
    ESP_RETURN_ON_FALSE((*offset + sizeof(header) + payload_size) <= used_size,
                        ESP_ERR_INVALID_SIZE, TAG, "Incomplete flash frame");

    *offset += sizeof(header);
    ESP_RETURN_ON_ERROR(esp_partition_read(part, *offset, data, header.len), TAG, "Failed to read frame payload");
    *offset += payload_size;
    *out_len = header.len;
    s_flash_read_frame_count++;
    if (s_flash_read_frame_count <= 10) {
        ESP_LOGI(TAG, "Flash read frame #%" PRIu32 " len=%u offset=%u",
                 s_flash_read_frame_count, header.len, (unsigned)*offset);
    }
    return ESP_OK;
}

static esp_err_t audio_wn_play_rec_init(void)
{
    esp_err_t ret = ESP_OK;
    dev_audio_codec_handles_t *adc_handle = NULL;
    dev_audio_codec_handles_t *dac_handle = NULL;
    bool adc_inited = false;
    bool dac_inited = false;
    bool adc_opened = false;
    bool dac_opened = false;
    audio_manager_config_t manager_cfg = DEFAULT_AUDIO_MANAGER_CONFIG();
    audio_recorder_config_t recorder_cfg = DEFAULT_AUDIO_RECORDER_CONFIG();
    audio_feeder_config_t feeder_cfg = DEFAULT_AUDIO_FEEDER_CONFIG();
    av_processor_afe_config_t custom_cfg = DEFAULT_AV_PROCESSOR_CUSTOM_CONFIG();
    log_mem_step("audio_init_begin");

    ret = esp_board_manager_init_device_by_name(ESP_BOARD_DEVICE_NAME_AUDIO_DAC);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize audio DAC device");
        goto cleanup;
    }
    dac_inited = true;
    log_mem_step("dac_device_inited");

    ret = esp_board_manager_init_device_by_name(ESP_BOARD_DEVICE_NAME_AUDIO_ADC);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize audio ADC device");
        goto cleanup;
    }
    adc_inited = true;
    log_mem_step("adc_device_inited");

    ret = esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_AUDIO_DAC, (void **)&dac_handle);
    if (ret != ESP_OK || dac_handle == NULL) {
        ESP_LOGE(TAG, "Failed to get DAC device handle");
        ret = ESP_FAIL;
        goto cleanup;
    }

    ret = esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_AUDIO_ADC, (void **)&adc_handle);
    if (ret != ESP_OK || adc_handle == NULL) {
        ESP_LOGE(TAG, "Failed to get ADC device handle");
        ret = ESP_FAIL;
        goto cleanup;
    }

    esp_codec_dev_sample_info_t fs = {
        .sample_rate = 16000,
        .channel = 1,
        .bits_per_sample = 16,
    };

    ret = esp_codec_dev_open(dac_handle->codec_dev, &fs);
    if (ret != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Failed to open DAC codec device");
        ret = ESP_FAIL;
        goto cleanup;
    }
    dac_opened = true;
    log_mem_step("dac_opened");

    ret = esp_codec_dev_open(adc_handle->codec_dev, &fs);
    if (ret != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Failed to open ADC codec device");
        ret = ESP_FAIL;
        goto cleanup;
    }
    adc_opened = true;
    log_mem_step("adc_opened");

    manager_cfg.play_io.write_cb = board_audio_write_cb;
    manager_cfg.play_io.write_ctx = dac_handle->codec_dev;
    manager_cfg.rec_io.read_cb = board_audio_read_cb;
    manager_cfg.rec_io.read_ctx = adc_handle->codec_dev;
    manager_cfg.board_sample_rate = 16000;
    manager_cfg.board_bits = 16;
    manager_cfg.board_channels = 1;
    strcpy(manager_cfg.mic_layout, "M");
    ESP_RETURN_ON_ERROR(audio_manager_init(&manager_cfg), TAG, "Failed to init audio manager");
    log_mem_step("audio_manager_inited");

    esp_codec_dev_set_out_vol(dac_handle->codec_dev, 60);
    esp_codec_dev_set_in_gain(adc_handle->codec_dev, 26.0);

    custom_cfg.frontend_type = AV_PROCESSOR_FRONTEND_TYPE_CUSTOM;
    custom_cfg.mode.custom.algo_mask = AV_PROCESSOR_CUSTOM_FLAG_WAKENET_ENABLE;

    recorder_cfg.afe_config = custom_cfg;
    recorder_cfg.recorder_event_cb = audio_recorder_event_cb;
    recorder_cfg.encoder_cfg.format = AV_PROCESSOR_FORMAT_ID_OPUS;
    recorder_cfg.encoder_cfg.params.opus.audio_info.sample_rate = 16000;
    recorder_cfg.encoder_cfg.params.opus.audio_info.sample_bits = 16;
    recorder_cfg.encoder_cfg.params.opus.audio_info.channels = 1;
    recorder_cfg.encoder_cfg.params.opus.audio_info.frame_duration = 60;
    recorder_cfg.encoder_cfg.params.opus.bitrate = 32000;
    recorder_cfg.encoder_cfg.params.opus.enable_vbr = false;

    ESP_RETURN_ON_ERROR(audio_recorder_open(&recorder_cfg, &s_recorder), TAG, "Failed to open recorder");
    log_mem_step("recorder_opened");

    feeder_cfg.decoder_cfg.format = AV_PROCESSOR_FORMAT_ID_OPUS;
    feeder_cfg.decoder_cfg.params.opus.audio_info.sample_rate = 16000;
    feeder_cfg.decoder_cfg.params.opus.audio_info.sample_bits = 16;
    feeder_cfg.decoder_cfg.params.opus.audio_info.channels = 1;
    feeder_cfg.decoder_cfg.params.opus.audio_info.frame_duration = 60;
    ESP_RETURN_ON_ERROR(audio_feeder_open(&feeder_cfg, &s_feeder), TAG, "Failed to open feeder");
    log_mem_step("feeder_opened");
    ESP_RETURN_ON_ERROR(audio_feeder_start(s_feeder), TAG, "Failed to start feeder");
    log_mem_step("feeder_started");

    ESP_LOGI(TAG, "WakeNet/play/record example initialized");
    return ESP_OK;

cleanup:
    if (dac_opened && dac_handle && dac_handle->codec_dev) {
        esp_codec_dev_close(dac_handle->codec_dev);
    }
    if (adc_opened && adc_handle && adc_handle->codec_dev) {
        esp_codec_dev_close(adc_handle->codec_dev);
    }
    if (adc_inited) {
        esp_board_manager_deinit_device_by_name(ESP_BOARD_DEVICE_NAME_AUDIO_ADC);
    }
    if (dac_inited) {
        esp_board_manager_deinit_device_by_name(ESP_BOARD_DEVICE_NAME_AUDIO_DAC);
    }
    return ret;
}

void app_main(void)
{
    uint8_t *rec_buf = malloc(REC_READ_SIZE);
    uint8_t *play_buf = malloc(REC_READ_SIZE);
    const esp_partition_t *record_part = NULL;
    size_t write_offset = 0;
    size_t read_offset = 0;
    uint16_t play_len = 0;
    uint32_t short_frame_count = 0;
    log_mem_step("app_main_enter");

    if (rec_buf == NULL || play_buf == NULL) {
        ESP_LOGE(TAG, "No memory for flash record buffers");
        free(rec_buf);
        free(play_buf);
        return;
    }

    record_part = find_record_partition();
    if (record_part == NULL) {
        free(rec_buf);
        free(play_buf);
        return;
    }
    if (prepare_record_partition(record_part) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to erase record partition");
        free(rec_buf);
        free(play_buf);
        return;
    }

    if (audio_wn_play_rec_init() != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize WakeNet/play/record example");
        return;
    }

    ESP_LOGI(TAG, "Start recording OPUS frames to flash, target=%u bytes", FLASH_RECORD_SIZE);
    while (write_offset < FLASH_RECORD_SIZE) {
        int ret = audio_recorder_read_data(s_recorder, rec_buf, REC_READ_SIZE);
        if (ret <= 0) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (ret < OPUS_FRAME_LEN_MIN) {
            short_frame_count++;
            if ((short_frame_count % 20) == 1) {
                ESP_LOGW(TAG, "Skip short OPUS frame len=%d count=%" PRIu32, ret, short_frame_count);
            }
            continue;
        }

        if ((write_offset + sizeof(flash_frame_header_t) + flash_align_up((size_t)ret)) > FLASH_RECORD_SIZE) {
            break;
        }
        if (flash_write_frame(record_part, &write_offset, rec_buf, (uint16_t)ret) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to write OPUS frame to flash");
            return;
        }
        if ((write_offset % (64 * 1024)) == 0 || write_offset == FLASH_RECORD_SIZE) {
            ESP_LOGI(TAG, "Flash record progress: %u/%u", (unsigned)write_offset, FLASH_RECORD_SIZE);
        }
    }

    if (write_offset == 0) {
        ESP_LOGE(TAG, "No valid OPUS frames recorded");
        return;
    }

    ESP_LOGI(TAG, "Flash record finished, recorded=%u bytes, frames=%" PRIu32,
             (unsigned)write_offset, s_flash_frame_count);
    ESP_GMF_MEM_SHOW(TAG);

    if (s_recorder) {
        audio_recorder_close(s_recorder);
        s_recorder = NULL;
        log_mem_step("recorder_closed");
    }

    while (true) {
        if (read_offset >= write_offset) {
            read_offset = 0;
            ESP_LOGI(TAG, "Replay flash data from start");
        }
        if (flash_read_frame(record_part, write_offset, &read_offset, play_buf, REC_READ_SIZE, &play_len) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to read OPUS frame from flash");
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (audio_feeder_feed_data(s_feeder, play_buf, play_len) != ESP_OK) {
            ESP_LOGW(TAG, "Failed to feed %u bytes from flash", (unsigned)play_len);
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
    }
}

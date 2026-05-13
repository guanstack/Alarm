/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO., LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_check.h"
#include "esp_log.h"
#include "es8311_codec.h"

#include "esp_spot_codec_board.h"

#define TAG "ESP_SPOT_CODEC"

#define AUDIO_INPUT_SAMPLE_RATE  16000
#define AUDIO_OUTPUT_SAMPLE_RATE 16000
#define AUDIO_CODEC_ES8311_ADDR  ES8311_CODEC_DEFAULT_ADDR

#if CONFIG_IDF_TARGET_ESP32S3
#define AUDIO_I2S_GPIO_MCLK      GPIO_NUM_NC
#define AUDIO_I2S_GPIO_WS        GPIO_NUM_17
#define AUDIO_I2S_GPIO_BCLK      GPIO_NUM_16
#define AUDIO_I2S_GPIO_DIN       GPIO_NUM_15
#define AUDIO_I2S_GPIO_DOUT      GPIO_NUM_18
#define AUDIO_CODEC_PA_PIN       GPIO_NUM_40
#define AUDIO_CODEC_I2C_SDA_PIN  GPIO_NUM_2
#define AUDIO_CODEC_I2C_SCL_PIN  GPIO_NUM_1
#define MCU_VCC_CTL              GPIO_NUM_4
#define PERP_VCC_CTL             GPIO_NUM_6
#elif CONFIG_IDF_TARGET_ESP32C5
#define AUDIO_I2S_GPIO_MCLK      GPIO_NUM_NC
#define AUDIO_I2S_GPIO_WS        GPIO_NUM_8
#define AUDIO_I2S_GPIO_BCLK      GPIO_NUM_7
#define AUDIO_I2S_GPIO_DIN       GPIO_NUM_6
#define AUDIO_I2S_GPIO_DOUT      GPIO_NUM_9
#define AUDIO_CODEC_PA_PIN       GPIO_NUM_23
#define AUDIO_CODEC_I2C_SDA_PIN  GPIO_NUM_25
#define AUDIO_CODEC_I2C_SCL_PIN  GPIO_NUM_26
#define MCU_VCC_CTL              GPIO_NUM_2
#define PERP_VCC_CTL             GPIO_NUM_0
#else
#error "Unsupported target for ESP-Spot codec board"
#endif

static i2c_master_bus_handle_t s_i2c_bus;
static i2s_chan_handle_t       s_tx_handle;
static i2s_chan_handle_t       s_rx_handle;
static esp_codec_dev_handle_t  s_codec_dev;
static bool                    s_board_inited;

static esp_err_t esp_spot_power_init(void)
{
    gpio_config_t power_cfg = {
        .pin_bit_mask = (1ULL << MCU_VCC_CTL) | (1ULL << PERP_VCC_CTL) | (1ULL << AUDIO_CODEC_PA_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&power_cfg), TAG, "Failed to configure codec power GPIOs");
    ESP_RETURN_ON_ERROR(gpio_set_level(AUDIO_CODEC_PA_PIN, 0), TAG, "Failed to set PA pin");
    ESP_RETURN_ON_ERROR(gpio_set_level(MCU_VCC_CTL, 1), TAG, "Failed to enable MCU power");
    ESP_RETURN_ON_ERROR(gpio_set_level(PERP_VCC_CTL, 1), TAG, "Failed to enable peripheral power");
    return ESP_OK;
}

static esp_err_t esp_spot_i2c_init(void)
{
    i2c_master_bus_config_t i2c_bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
        .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority = 0,
        .trans_queue_depth = 0,
        .flags = {
            .enable_internal_pullup = 1,
        },
    };
    return i2c_new_master_bus(&i2c_bus_cfg, &s_i2c_bus);
}

static esp_err_t esp_spot_i2s_init(void)
{
    i2s_chan_config_t chan_cfg = {
        .id = I2S_NUM_0,
        .role = I2S_ROLE_MASTER,
        .dma_desc_num = 6,
        .dma_frame_num = 240,
        .auto_clear_after_cb = true,
        .auto_clear_before_cb = false,
        .intr_priority = 0,
    };
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_tx_handle, &s_rx_handle), TAG, "Failed to create I2S channels");

    i2s_std_config_t std_cfg = {
        .clk_cfg = {
            .sample_rate_hz = AUDIO_OUTPUT_SAMPLE_RATE,
            .clk_src = I2S_CLK_SRC_DEFAULT,
            .mclk_multiple = I2S_MCLK_MULTIPLE_256,
#ifdef I2S_HW_VERSION_2
            .ext_clk_freq_hz = 0,
#endif
        },
        .slot_cfg = {
            .data_bit_width = I2S_DATA_BIT_WIDTH_16BIT,
            .slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO,
            .slot_mode = I2S_SLOT_MODE_STEREO,
            .slot_mask = I2S_STD_SLOT_BOTH,
            .ws_width = I2S_DATA_BIT_WIDTH_16BIT,
            .ws_pol = false,
            .bit_shift = true,
#ifdef I2S_HW_VERSION_2
            .left_align = true,
            .big_endian = false,
            .bit_order_lsb = false,
#endif
        },
        .gpio_cfg = {
            .mclk = AUDIO_I2S_GPIO_MCLK,
            .bclk = AUDIO_I2S_GPIO_BCLK,
            .ws = AUDIO_I2S_GPIO_WS,
            .dout = AUDIO_I2S_GPIO_DOUT,
            .din = AUDIO_I2S_GPIO_DIN,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx_handle, &std_cfg), TAG, "Failed to init I2S TX");
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_rx_handle, &std_cfg), TAG, "Failed to init I2S RX");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx_handle), TAG, "Failed to enable I2S TX");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_rx_handle), TAG, "Failed to enable I2S RX");
    return ESP_OK;
}

static esp_err_t esp_spot_codec_open(void)
{
    audio_codec_i2s_cfg_t i2s_cfg = {
        .port = I2S_NUM_0,
        .rx_handle = s_rx_handle,
        .tx_handle = s_tx_handle,
    };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&i2s_cfg);
    ESP_RETURN_ON_FALSE(data_if, ESP_ERR_NO_MEM, TAG, "Failed to create I2S codec data interface");

    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = I2C_NUM_0,
        .addr = AUDIO_CODEC_ES8311_ADDR,
        .bus_handle = s_i2c_bus,
    };
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    ESP_RETURN_ON_FALSE(ctrl_if, ESP_ERR_NO_MEM, TAG, "Failed to create I2C codec control interface");

    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    ESP_RETURN_ON_FALSE(gpio_if, ESP_ERR_NO_MEM, TAG, "Failed to create codec GPIO interface");

    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .master_mode = false,
        .pa_pin = AUDIO_CODEC_PA_PIN,
        .use_mclk = false,
        .hw_gain = {
            .pa_voltage = 5.0,
            .codec_dac_voltage = 3.3,
        },
        .pa_reverted = false,
    };
    const audio_codec_if_t *codec_if = es8311_codec_new(&es8311_cfg);
    ESP_RETURN_ON_FALSE(codec_if, ESP_ERR_NO_MEM, TAG, "Failed to create ES8311 codec interface");

    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    s_codec_dev = esp_codec_dev_new(&dev_cfg);
    ESP_RETURN_ON_FALSE(s_codec_dev, ESP_ERR_NO_MEM, TAG, "Failed to create codec device");

    esp_codec_dev_sample_info_t sample_cfg = {
        .bits_per_sample = 16,
        .channel = 1,
        .sample_rate = AUDIO_INPUT_SAMPLE_RATE,
    };
    ESP_RETURN_ON_FALSE(esp_codec_dev_open(s_codec_dev, &sample_cfg) == ESP_CODEC_DEV_OK,
                        ESP_FAIL, TAG, "Failed to open codec device");
    ESP_RETURN_ON_FALSE(esp_codec_dev_set_in_gain(s_codec_dev, 30.0) == ESP_CODEC_DEV_OK,
                        ESP_FAIL, TAG, "Failed to set codec input gain");
    ESP_RETURN_ON_FALSE(esp_codec_dev_set_out_vol(s_codec_dev, 60) == ESP_CODEC_DEV_OK,
                        ESP_FAIL, TAG, "Failed to set codec output volume");
    return ESP_OK;
}

esp_err_t esp_spot_codec_board_init(esp_spot_codec_board_handle_t *board)
{
    ESP_RETURN_ON_FALSE(board, ESP_ERR_INVALID_ARG, TAG, "Invalid board handle");

    if (!s_board_inited) {
        ESP_RETURN_ON_ERROR(esp_spot_power_init(), TAG, "Failed to init power control");
        ESP_RETURN_ON_ERROR(esp_spot_i2c_init(), TAG, "Failed to init I2C bus");
        ESP_RETURN_ON_ERROR(esp_spot_i2s_init(), TAG, "Failed to init I2S bus");
        ESP_RETURN_ON_ERROR(esp_spot_codec_open(), TAG, "Failed to init ES8311 codec");
        s_board_inited = true;
        ESP_LOGI(TAG, "ESP-Spot codec board initialized");
    }

    memset(board, 0, sizeof(*board));
    board->play_dev = s_codec_dev;
    board->rec_dev = s_codec_dev;
    board->sample_rate = AUDIO_INPUT_SAMPLE_RATE;
    board->bits_per_sample = 16;
    board->channels = 1;
    strcpy(board->mic_layout, "M");
    return ESP_OK;
}

/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO., LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_codec_dev.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    esp_codec_dev_handle_t play_dev;
    esp_codec_dev_handle_t rec_dev;
    int                    sample_rate;
    int                    bits_per_sample;
    int                    channels;
    char                   mic_layout[8];
} esp_spot_codec_board_handle_t;

esp_err_t esp_spot_codec_board_init(esp_spot_codec_board_handle_t *board);

#ifdef __cplusplus
}
#endif

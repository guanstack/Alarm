/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */
#pragma once

#include "lvgl.h"
#include "brookesia/lib_utils/state_base.hpp"
#include "common.hpp"

class ScreenPrayer : public esp_brookesia::lib_utils::StateBase {
public:
    ScreenPrayer();
    ~ScreenPrayer();

    bool on_enter(const std::string &from_state, const std::string &action) override;
    bool on_exit(const std::string &to_state, const std::string &action) override;

private:
    void create_ui();
    void destroy_ui();
    void show_selection();
    void show_countdown();
    void start_prayer(int minutes);
    void stop_prayer();
    static void timer_cb(lv_timer_t *timer);

    lv_obj_t *container_ = nullptr;
    lv_obj_t *selection_panel_ = nullptr;
    lv_obj_t *countdown_panel_ = nullptr;
    lv_obj_t *time_label_ = nullptr;
    lv_obj_t *roller_ = nullptr;
    lv_timer_t *countdown_timer_ = nullptr;
    int remaining_seconds_ = 0;
    int screen_w_ = 0;
    int screen_h_ = 0;
};

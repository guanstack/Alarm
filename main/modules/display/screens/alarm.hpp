/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */
#pragma once

#include "lvgl.h"
#include "brookesia/lib_utils/state_base.hpp"
#include "common.hpp"

class ScreenAlarm : public esp_brookesia::lib_utils::StateBase {
public:
    ScreenAlarm();
    ~ScreenAlarm();

    bool on_enter(const std::string &from_state, const std::string &action) override;
    bool on_exit(const std::string &to_state, const std::string &action) override;

private:
    void create_ui();
    void destroy_ui();
    void show_list();
    void show_editor(int edit_index = -1);  // -1 = add new
    void refresh_list();

    /* ring overlay */
    void show_ring_overlay();
    void hide_ring_overlay();
    static void ring_check_cb(lv_timer_t *timer);

    lv_obj_t *container_ = nullptr;
    lv_obj_t *list_panel_ = nullptr;
    lv_obj_t *editor_panel_ = nullptr;
    lv_obj_t *ring_overlay_ = nullptr;
    lv_obj_t *hour_roller_ = nullptr;
    lv_obj_t *minute_roller_ = nullptr;
    lv_obj_t *list_content_ = nullptr;
    lv_timer_t *ring_timer_ = nullptr;
    int editing_index_ = -1;   // -1 = adding new
    int screen_w_ = 0;
    int screen_h_ = 0;
};

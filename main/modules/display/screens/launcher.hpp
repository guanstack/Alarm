/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */
#pragma once

#include "lvgl.h"
#include "brookesia/lib_utils/state_base.hpp"
#include "brookesia/service_manager/event/registry.hpp"
#include "common.hpp"

class ScreenLauncher : public esp_brookesia::lib_utils::StateBase {
public:
    ScreenLauncher();
    ~ScreenLauncher();

    bool on_enter(const std::string &from_state, const std::string &action) override;
    bool on_exit(const std::string &to_state, const std::string &action) override;

    int get_current_page() const { return current_page_; }
    int get_page_count() const { return PAGE_COUNT; }
    void on_page_left();
    void on_page_right();

private:
    void create_ui();
    void destroy_ui();
    void create_page(int index);
    void show_page(int index);
    void update_dots();

    static constexpr int PAGE_COUNT = 6;

    lv_obj_t *pages_[PAGE_COUNT] = {};
    lv_obj_t *dots_[PAGE_COUNT] = {};
    int current_page_ = 0;

    int screen_w_ = 0;
    int screen_h_ = 0;
};

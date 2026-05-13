/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */
#include <string>
#include <vector>
#include "esp_lv_adapter.h"
#include "private/utils.hpp"
#include "brookesia/service_helper.hpp"
#include "modules/display/display.hpp"
#include "prayer.hpp"

using namespace esp_brookesia;
using AudioHelper = service::helper::Audio;

extern "C" {
LV_FONT_DECLARE(font_puhui_30_4);
LV_FONT_DECLARE(font_puhui_16_4);
}

/* ─── colour palette ─── */
static constexpr lv_color_t BG_COLOR    = LV_COLOR_MAKE(0x06, 0x09, 0x13);
static constexpr lv_color_t TEXT_WHITE  = LV_COLOR_MAKE(0xFF, 0xFF, 0xFF);
static constexpr lv_color_t TEXT_GREY   = LV_COLOR_MAKE(0xA0, 0xA0, 0xA0);
static constexpr lv_color_t ACCENT      = LV_COLOR_MAKE(0xF1, 0xE6, 0xD0);
static constexpr lv_color_t BTN_BG     = LV_COLOR_MAKE(0x1E, 0x2A, 0x3A);
static constexpr lv_color_t BTN_BORDER = LV_COLOR_MAKE(0x2A, 0x3A, 0x4A);

static const char *PRAYER_MUSIC_URL = "file:///sdcard/prayer/music.mp3";

ScreenPrayer::ScreenPrayer()
    : StateBase(BROOKESIA_DESCRIBE_TO_STR(DisplayScreen::Prayer))
{
}

ScreenPrayer::~ScreenPrayer() = default;

bool ScreenPrayer::on_enter(const std::string &from_state, const std::string &action)
{
    BROOKESIA_LOG_TRACE_GUARD_WITH_THIS();
    BROOKESIA_LOGI("Entering '%1%' from '%2%'", get_name(), from_state);

    create_ui();
    show_selection();

    lv_display_t *lv_disp = lv_display_get_default();
    BROOKESIA_CHECK_NULL_RETURN(lv_disp, false, "No default display");
    auto ret = esp_lv_adapter_set_dummy_draw(lv_disp, false);
    BROOKESIA_CHECK_ESP_ERR_RETURN(ret, false, "Failed to disable dummy draw");

    return true;
}

bool ScreenPrayer::on_exit(const std::string &to_state, const std::string &action)
{
    BROOKESIA_LOG_TRACE_GUARD_WITH_THIS();
    BROOKESIA_LOGI("Exiting '%1%' to '%2%'", get_name(), to_state);

    stop_prayer();
    destroy_ui();
    return true;
}

/* ─── UI creation ─── */

void ScreenPrayer::create_ui()
{
    lv_display_t *lv_disp = lv_display_get_default();
    screen_w_ = lv_display_get_horizontal_resolution(lv_disp);
    screen_h_ = lv_display_get_vertical_resolution(lv_disp);

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, BG_COLOR, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_STATE_DEFAULT);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* main container */
    container_ = lv_obj_create(scr);
    lv_obj_remove_style_all(container_);
    lv_obj_set_size(container_, screen_w_, screen_h_);
    lv_obj_set_pos(container_, 0, 0);
    lv_obj_clear_flag(container_, LV_OBJ_FLAG_SCROLLABLE);

    /* ── selection panel ── */
    selection_panel_ = lv_obj_create(container_);
    lv_obj_remove_style_all(selection_panel_);
    lv_obj_set_size(selection_panel_, screen_w_, screen_h_);
    lv_obj_set_pos(selection_panel_, 0, 0);
    lv_obj_clear_flag(selection_panel_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(selection_panel_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(selection_panel_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(selection_panel_, 16, LV_STATE_DEFAULT);

    /* title */
    lv_obj_t *title = lv_label_create(selection_panel_);
    lv_label_set_text(title, "选择时长");
    lv_obj_set_style_text_color(title, ACCENT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(title, &font_puhui_30_4, LV_STATE_DEFAULT);

    /* roller */
    roller_ = lv_roller_create(selection_panel_);
    static char roller_opts[512];
    int pos = 0;
    for (int i = 1; i <= 60; i++) {
        if (i > 1) roller_opts[pos++] = '\n';
        pos += snprintf(roller_opts + pos, sizeof(roller_opts) - pos, "%d", i);
    }
    lv_roller_set_options(roller_, roller_opts, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_selected(roller_, 4, LV_ANIM_OFF); /* default 5 min */
    lv_roller_set_visible_row_count(roller_, 3);
    lv_obj_set_width(roller_, 120);
    lv_obj_set_style_text_font(roller_, &font_puhui_30_4, LV_PART_MAIN);
    lv_obj_set_style_text_color(roller_, TEXT_WHITE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(roller_, BTN_BG, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(roller_, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_text_color(roller_, ACCENT, LV_PART_SELECTED);
    lv_obj_set_style_bg_color(roller_, BTN_BG, LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(roller_, LV_OPA_COVER, LV_PART_SELECTED);

    /* "分钟" label */
    lv_obj_t *unit = lv_label_create(selection_panel_);
    lv_label_set_text(unit, "分钟");
    lv_obj_set_style_text_color(unit, TEXT_GREY, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(unit, &font_puhui_16_4, LV_STATE_DEFAULT);

    /* confirm button */
    lv_obj_t *btn = lv_obj_create(selection_panel_);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, 160, 48);
    lv_obj_set_style_radius(btn, 24, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(btn, BTN_BG, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(btn, 1, LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(btn, BTN_BORDER, LV_STATE_DEFAULT);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(btn, [](lv_event_t *e) {
        auto *self = static_cast<ScreenPrayer *>(lv_event_get_user_data(e));
        int sel = lv_roller_get_selected(self->roller_);
        self->start_prayer(sel + 1);
    }, LV_EVENT_CLICKED, this);

    lv_obj_t *btn_text = lv_label_create(btn);
    lv_label_set_text(btn_text, "确认");
    lv_obj_set_style_text_color(btn_text, ACCENT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(btn_text, &font_puhui_16_4, LV_STATE_DEFAULT);
    lv_obj_center(btn_text);

    /* ── countdown panel ── */
    countdown_panel_ = lv_obj_create(container_);
    lv_obj_remove_style_all(countdown_panel_);
    lv_obj_set_size(countdown_panel_, screen_w_, screen_h_);
    lv_obj_set_pos(countdown_panel_, 0, 0);
    lv_obj_clear_flag(countdown_panel_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(countdown_panel_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(countdown_panel_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(countdown_panel_, 20, LV_STATE_DEFAULT);
    lv_obj_add_flag(countdown_panel_, LV_OBJ_FLAG_HIDDEN);

    /* countdown title */
    lv_obj_t *cd_title = lv_label_create(countdown_panel_);
    lv_label_set_text(cd_title, "祷告中");
    lv_obj_set_style_text_color(cd_title, TEXT_GREY, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(cd_title, &font_puhui_16_4, LV_STATE_DEFAULT);

    /* time display */
    time_label_ = lv_label_create(countdown_panel_);
    lv_label_set_text(time_label_, "00:00");
    lv_obj_set_style_text_color(time_label_, ACCENT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(time_label_, &font_puhui_30_4, LV_STATE_DEFAULT);

    /* stop button */
    lv_obj_t *stop_btn = lv_obj_create(countdown_panel_);
    lv_obj_remove_style_all(stop_btn);
    lv_obj_set_size(stop_btn, 160, 48);
    lv_obj_set_style_radius(stop_btn, 24, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(stop_btn, BTN_BG, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(stop_btn, LV_OPA_COVER, LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(stop_btn, 1, LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(stop_btn, BTN_BORDER, LV_STATE_DEFAULT);
    lv_obj_add_flag(stop_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(stop_btn, [](lv_event_t *e) {
        auto *self = static_cast<ScreenPrayer *>(lv_event_get_user_data(e));
        self->stop_prayer();
        self->show_selection();
    }, LV_EVENT_CLICKED, this);

    lv_obj_t *stop_text = lv_label_create(stop_btn);
    lv_label_set_text(stop_text, "停止");
    lv_obj_set_style_text_color(stop_text, ACCENT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(stop_text, &font_puhui_16_4, LV_STATE_DEFAULT);
    lv_obj_center(stop_text);
}

void ScreenPrayer::destroy_ui()
{
    if (countdown_timer_) {
        lv_timer_delete(countdown_timer_);
        countdown_timer_ = nullptr;
    }
    if (container_) {
        lv_obj_delete(container_);
        container_ = nullptr;
        selection_panel_ = nullptr;
        countdown_panel_ = nullptr;
        time_label_ = nullptr;
        roller_ = nullptr;
    }
}

void ScreenPrayer::show_selection()
{
    if (selection_panel_) lv_obj_clear_flag(selection_panel_, LV_OBJ_FLAG_HIDDEN);
    if (countdown_panel_) lv_obj_add_flag(countdown_panel_, LV_OBJ_FLAG_HIDDEN);
}

void ScreenPrayer::show_countdown()
{
    if (selection_panel_) lv_obj_add_flag(selection_panel_, LV_OBJ_FLAG_HIDDEN);
    if (countdown_panel_) lv_obj_clear_flag(countdown_panel_, LV_OBJ_FLAG_HIDDEN);
}

/* ─── prayer logic ─── */

void ScreenPrayer::start_prayer(int minutes)
{
    remaining_seconds_ = minutes * 60;

    /* update display */
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d", remaining_seconds_ / 60, remaining_seconds_ % 60);
    lv_label_set_text(time_label_, buf);
    show_countdown();

    /* start audio playback (loop many times) */
    AudioHelper::PlayUrlConfig config{};
    config.interrupt = true;
    config.loop_count = 9999;
    std::vector<std::string> urls = { PRAYER_MUSIC_URL };
    AudioHelper::call_function_async(
        AudioHelper::FunctionId::PlayUrls,
        BROOKESIA_DESCRIBE_TO_JSON(urls).as_array(),
        BROOKESIA_DESCRIBE_TO_JSON(config).as_object()
    );

    /* start 1-second timer */
    countdown_timer_ = lv_timer_create(timer_cb, 1000, this);
}

void ScreenPrayer::stop_prayer()
{
    /* stop timer */
    if (countdown_timer_) {
        lv_timer_delete(countdown_timer_);
        countdown_timer_ = nullptr;
    }

    /* stop audio */
    AudioHelper::call_function_async(
        AudioHelper::FunctionId::PlayControl,
        BROOKESIA_DESCRIBE_TO_STR(AudioHelper::PlayControlAction::Stop)
    );

    remaining_seconds_ = 0;
}

void ScreenPrayer::timer_cb(lv_timer_t *timer)
{
    auto *self = static_cast<ScreenPrayer *>(lv_timer_get_user_data(timer));
    self->remaining_seconds_--;

    if (self->remaining_seconds_ <= 0) {
        self->stop_prayer();
        self->show_selection();
        return;
    }

    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d", self->remaining_seconds_ / 60, self->remaining_seconds_ % 60);
    lv_label_set_text(self->time_label_, buf);
}

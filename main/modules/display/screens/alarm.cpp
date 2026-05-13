/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */
#include "esp_lv_adapter.h"
#include "private/utils.hpp"
#include "brookesia/service_helper.hpp"
#include "modules/display/display.hpp"
#include "modules/alarm_manager.hpp"
#include "alarm.hpp"

using namespace esp_brookesia;

extern "C" {
LV_FONT_DECLARE(font_puhui_30_4);
LV_FONT_DECLARE(font_puhui_16_4);
}

/* ─── colour palette (matching prayer.cpp) ─── */
static constexpr lv_color_t BG_COLOR    = LV_COLOR_MAKE(0x06, 0x09, 0x13);
static constexpr lv_color_t TEXT_WHITE  = LV_COLOR_MAKE(0xFF, 0xFF, 0xFF);
static constexpr lv_color_t TEXT_GREY   = LV_COLOR_MAKE(0xA0, 0xA0, 0xA0);
static constexpr lv_color_t ACCENT      = LV_COLOR_MAKE(0xF1, 0xE6, 0xD0);
static constexpr lv_color_t BTN_BG     = LV_COLOR_MAKE(0x1E, 0x2A, 0x3A);
static constexpr lv_color_t BTN_BORDER = LV_COLOR_MAKE(0x2A, 0x3A, 0x4A);
static constexpr lv_color_t GREEN      = LV_COLOR_MAKE(0x4C, 0xAF, 0x50);
static constexpr lv_color_t RED        = LV_COLOR_MAKE(0xE5, 0x39, 0x35);

ScreenAlarm::ScreenAlarm()
    : StateBase(BROOKESIA_DESCRIBE_TO_STR(DisplayScreen::Alarm))
{
}

ScreenAlarm::~ScreenAlarm() = default;

bool ScreenAlarm::on_enter(const std::string &from_state, const std::string &action)
{
    BROOKESIA_LOG_TRACE_GUARD_WITH_THIS();
    BROOKESIA_LOGI("Entering '%1%' from '%2%'", get_name(), from_state);

    create_ui();
    show_list();

    lv_display_t *lv_disp = lv_display_get_default();
    BROOKESIA_CHECK_NULL_RETURN(lv_disp, false, "No default display");
    auto ret = esp_lv_adapter_set_dummy_draw(lv_disp, false);
    BROOKESIA_CHECK_ESP_ERR_RETURN(ret, false, "Failed to disable dummy draw");

    return true;
}

bool ScreenAlarm::on_exit(const std::string &to_state, const std::string &action)
{
    BROOKESIA_LOG_TRACE_GUARD_WITH_THIS();
    BROOKESIA_LOGI("Exiting '%1%' to '%2%'", get_name(), to_state);

    destroy_ui();
    return true;
}

/* ─── helper: create a rounded button ─── */
static lv_obj_t *create_btn(lv_obj_t *parent, const char *text, int w, int h,
                             lv_color_t bg, lv_color_t txt_color,
                             const lv_font_t *font, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_obj_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_radius(btn, h / 2, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(btn, bg, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(btn, 1, LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(btn, BTN_BORDER, LV_STATE_DEFAULT);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, txt_color, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(label, font, LV_STATE_DEFAULT);
    lv_obj_center(label);

    return btn;
}

/* ═══════════════════ UI creation ═══════════════════ */

void ScreenAlarm::create_ui()
{
    lv_display_t *lv_disp = lv_display_get_default();
    screen_w_ = lv_display_get_horizontal_resolution(lv_disp);
    screen_h_ = lv_display_get_vertical_resolution(lv_disp);

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, BG_COLOR, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_STATE_DEFAULT);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    container_ = lv_obj_create(scr);
    lv_obj_remove_style_all(container_);
    lv_obj_set_size(container_, screen_w_, screen_h_);
    lv_obj_set_pos(container_, 0, 0);
    lv_obj_clear_flag(container_, LV_OBJ_FLAG_SCROLLABLE);

    /* ── List panel ── */
    list_panel_ = lv_obj_create(container_);
    lv_obj_remove_style_all(list_panel_);
    lv_obj_set_size(list_panel_, screen_w_, screen_h_);
    lv_obj_set_pos(list_panel_, 0, 0);
    lv_obj_clear_flag(list_panel_, LV_OBJ_FLAG_SCROLLABLE);

    /* title */
    lv_obj_t *title = lv_label_create(list_panel_);
    lv_label_set_text(title, LV_SYMBOL_BELL " 闹钟");
    lv_obj_set_style_text_color(title, ACCENT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(title, &font_puhui_30_4, LV_STATE_DEFAULT);
    lv_obj_set_pos(title, 20, 16);

    /* scrollable list area */
    list_content_ = lv_obj_create(list_panel_);
    lv_obj_remove_style_all(list_content_);
    lv_obj_set_size(list_content_, screen_w_ - 20, screen_h_ - 120);
    lv_obj_set_pos(list_content_, 10, 60);
    lv_obj_set_flex_flow(list_content_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list_content_, 8, LV_STATE_DEFAULT);
    lv_obj_add_flag(list_content_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list_content_, LV_DIR_VER);

    /* add button */
    create_btn(list_panel_, LV_SYMBOL_PLUS " 添加", 140, 42, BTN_BG, ACCENT, &font_puhui_16_4,
               [](lv_event_t *e) {
                   auto *self = static_cast<ScreenAlarm *>(lv_event_get_user_data(e));
                   self->show_editor(-1);
               }, this);
    lv_obj_t *add_btn = lv_obj_get_child(list_panel_, -1);
    lv_obj_align(add_btn, LV_ALIGN_BOTTOM_MID, 0, -16);

    /* ── Editor panel ── */
    editor_panel_ = lv_obj_create(container_);
    lv_obj_remove_style_all(editor_panel_);
    lv_obj_set_size(editor_panel_, screen_w_, screen_h_);
    lv_obj_set_pos(editor_panel_, 0, 0);
    lv_obj_clear_flag(editor_panel_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(editor_panel_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(editor_panel_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(editor_panel_, 12, LV_STATE_DEFAULT);
    lv_obj_add_flag(editor_panel_, LV_OBJ_FLAG_HIDDEN);

    /* editor title */
    lv_obj_t *ed_title = lv_label_create(editor_panel_);
    lv_label_set_text(ed_title, "设置闹钟");
    lv_obj_set_style_text_color(ed_title, ACCENT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(ed_title, &font_puhui_30_4, LV_STATE_DEFAULT);

    /* roller row */
    lv_obj_t *roller_row = lv_obj_create(editor_panel_);
    lv_obj_remove_style_all(roller_row);
    lv_obj_set_size(roller_row, 220, 120);
    lv_obj_set_flex_flow(roller_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(roller_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(roller_row, 8, LV_STATE_DEFAULT);
    lv_obj_clear_flag(roller_row, LV_OBJ_FLAG_SCROLLABLE);

    /* hour roller */
    hour_roller_ = lv_roller_create(roller_row);
    static char hour_opts[256];
    int pos = 0;
    for (int i = 0; i < 24; i++) {
        if (i > 0) hour_opts[pos++] = '\n';
        pos += snprintf(hour_opts + pos, sizeof(hour_opts) - pos, "%02d", i);
    }
    lv_roller_set_options(hour_roller_, hour_opts, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(hour_roller_, 3);
    lv_obj_set_width(hour_roller_, 80);
    lv_obj_set_style_text_font(hour_roller_, &font_puhui_30_4, LV_PART_MAIN);
    lv_obj_set_style_text_color(hour_roller_, TEXT_WHITE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(hour_roller_, BTN_BG, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(hour_roller_, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_text_color(hour_roller_, ACCENT, LV_PART_SELECTED);
    lv_obj_set_style_bg_color(hour_roller_, BTN_BG, LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(hour_roller_, LV_OPA_COVER, LV_PART_SELECTED);

    /* colon label */
    lv_obj_t *colon = lv_label_create(roller_row);
    lv_label_set_text(colon, ":");
    lv_obj_set_style_text_color(colon, ACCENT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(colon, &font_puhui_30_4, LV_STATE_DEFAULT);

    /* minute roller */
    minute_roller_ = lv_roller_create(roller_row);
    static char min_opts[512];
    pos = 0;
    for (int i = 0; i < 60; i++) {
        if (i > 0) min_opts[pos++] = '\n';
        pos += snprintf(min_opts + pos, sizeof(min_opts) - pos, "%02d", i);
    }
    lv_roller_set_options(minute_roller_, min_opts, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(minute_roller_, 3);
    lv_obj_set_width(minute_roller_, 80);
    lv_obj_set_style_text_font(minute_roller_, &font_puhui_30_4, LV_PART_MAIN);
    lv_obj_set_style_text_color(minute_roller_, TEXT_WHITE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(minute_roller_, BTN_BG, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(minute_roller_, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_text_color(minute_roller_, ACCENT, LV_PART_SELECTED);
    lv_obj_set_style_bg_color(minute_roller_, BTN_BG, LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(minute_roller_, LV_OPA_COVER, LV_PART_SELECTED);

    /* button row */
    lv_obj_t *btn_row = lv_obj_create(editor_panel_);
    lv_obj_remove_style_all(btn_row);
    lv_obj_set_size(btn_row, 260, 48);
    lv_obj_set_flex_flow(btn_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btn_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(btn_row, 20, LV_STATE_DEFAULT);
    lv_obj_clear_flag(btn_row, LV_OBJ_FLAG_SCROLLABLE);

    /* cancel button */
    create_btn(btn_row, "取消", 100, 42, BTN_BG, TEXT_GREY, &font_puhui_16_4,
               [](lv_event_t *e) {
                   auto *self = static_cast<ScreenAlarm *>(lv_event_get_user_data(e));
                   self->show_list();
               }, this);

    /* confirm button */
    create_btn(btn_row, "确认", 100, 42, BTN_BG, ACCENT, &font_puhui_16_4,
               [](lv_event_t *e) {
                   auto *self = static_cast<ScreenAlarm *>(lv_event_get_user_data(e));
                   uint8_t hour = static_cast<uint8_t>(lv_roller_get_selected(self->hour_roller_));
                   uint8_t minute = static_cast<uint8_t>(lv_roller_get_selected(self->minute_roller_));
                   auto &mgr = AlarmManager::get_instance();
                   if (self->editing_index_ >= 0) {
                       mgr.remove_alarm(self->editing_index_);
                       mgr.add_alarm(hour, minute, 0);
                   } else {
                       mgr.add_alarm(hour, minute, 0);
                   }
                   self->show_list();
               }, this);

    /* ── Ring check timer (periodically checks if alarm is ringing) ── */
    ring_timer_ = lv_timer_create(ring_check_cb, 500, this);

    refresh_list();
}

void ScreenAlarm::destroy_ui()
{
    if (ring_timer_) {
        lv_timer_delete(ring_timer_);
        ring_timer_ = nullptr;
    }
    if (container_) {
        lv_obj_delete(container_);
        container_ = nullptr;
        list_panel_ = nullptr;
        editor_panel_ = nullptr;
        list_content_ = nullptr;
        hour_roller_ = nullptr;
        minute_roller_ = nullptr;
    }
    if (ring_overlay_) {
        lv_obj_delete(ring_overlay_);
        ring_overlay_ = nullptr;
    }
}

void ScreenAlarm::show_list()
{
    if (list_panel_) lv_obj_clear_flag(list_panel_, LV_OBJ_FLAG_HIDDEN);
    if (editor_panel_) lv_obj_add_flag(editor_panel_, LV_OBJ_FLAG_HIDDEN);
    refresh_list();
}

void ScreenAlarm::show_editor(int edit_index)
{
    editing_index_ = edit_index;
    if (list_panel_) lv_obj_add_flag(list_panel_, LV_OBJ_FLAG_HIDDEN);
    if (editor_panel_) lv_obj_clear_flag(editor_panel_, LV_OBJ_FLAG_HIDDEN);

    if (edit_index >= 0) {
        auto &alarms = AlarmManager::get_instance().get_alarms();
        if (edit_index < static_cast<int>(alarms.size())) {
            lv_roller_set_selected(hour_roller_, alarms[edit_index].hour, LV_ANIM_OFF);
            lv_roller_set_selected(minute_roller_, alarms[edit_index].minute, LV_ANIM_OFF);
        }
    } else {
        lv_roller_set_selected(hour_roller_, 7, LV_ANIM_OFF);   // default 07:00
        lv_roller_set_selected(minute_roller_, 0, LV_ANIM_OFF);
    }
}

void ScreenAlarm::refresh_list()
{
    if (!list_content_) return;

    /* clear existing children */
    lv_obj_clean(list_content_);

    auto &alarms = AlarmManager::get_instance().get_alarms();

    if (alarms.empty()) {
        lv_obj_t *empty = lv_label_create(list_content_);
        lv_label_set_text(empty, "暂无闹钟");
        lv_obj_set_style_text_color(empty, TEXT_GREY, LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(empty, &font_puhui_16_4, LV_STATE_DEFAULT);
        lv_obj_set_width(empty, screen_w_ - 40);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, LV_STATE_DEFAULT);
        return;
    }

    for (int i = 0; i < static_cast<int>(alarms.size()); i++) {
        auto &a = alarms[i];

        /* row container */
        lv_obj_t *row = lv_obj_create(list_content_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, screen_w_ - 30, 52);
        lv_obj_set_style_radius(row, 12, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_color(row, BTN_BG, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_opa(row, LV_OPA_80, LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(row, 1, LV_STATE_DEFAULT);
        lv_obj_set_style_border_color(row, BTN_BORDER, LV_STATE_DEFAULT);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        /* time label */
        char time_buf[8];
        snprintf(time_buf, sizeof(time_buf), "%02d:%02d", a.hour, a.minute);
        lv_obj_t *time_lbl = lv_label_create(row);
        lv_label_set_text(time_lbl, time_buf);
        lv_obj_set_style_text_color(time_lbl, a.enabled ? ACCENT : TEXT_GREY, LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(time_lbl, &font_puhui_30_4, LV_STATE_DEFAULT);
        lv_obj_set_pos(time_lbl, 16, 8);

        /* type label */
        lv_obj_t *type_lbl = lv_label_create(row);
        lv_label_set_text(type_lbl, a.repeat_days == 0 ? "单次" : "重复");
        lv_obj_set_style_text_color(type_lbl, TEXT_GREY, LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(type_lbl, &font_puhui_16_4, LV_STATE_DEFAULT);
        lv_obj_set_pos(type_lbl, 120, 16);

        /* toggle button (on/off) */
        int toggle_index = i;  // capture by value
        lv_obj_t *toggle = lv_obj_create(row);
        lv_obj_remove_style_all(toggle);
        lv_obj_set_size(toggle, 40, 28);
        lv_obj_set_style_radius(toggle, 14, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_color(toggle, a.enabled ? GREEN : TEXT_GREY, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_opa(toggle, LV_OPA_COVER, LV_STATE_DEFAULT);
        lv_obj_set_pos(toggle, screen_w_ - 120, 12);
        lv_obj_add_flag(toggle, LV_OBJ_FLAG_CLICKABLE);

        /* store index in user data for callback */
        lv_obj_set_user_data(toggle, reinterpret_cast<void *>(static_cast<intptr_t>(toggle_index)));
        lv_obj_add_event_cb(toggle, [](lv_event_t *e) {
            lv_obj_t *obj = lv_event_get_target_obj(e);
            int idx = static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(obj)));
            auto *self = static_cast<ScreenAlarm *>(lv_event_get_user_data(e));
            auto &alarms = AlarmManager::get_instance().get_alarms();
            if (idx < static_cast<int>(alarms.size())) {
                AlarmManager::get_instance().toggle_alarm(idx, !alarms[idx].enabled);
                self->refresh_list();
            }
        }, LV_EVENT_CLICKED, this);

        /* toggle knob */
        lv_obj_t *knob = lv_obj_create(toggle);
        lv_obj_remove_style_all(knob);
        lv_obj_set_size(knob, 22, 22);
        lv_obj_set_style_radius(knob, 11, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_color(knob, TEXT_WHITE, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_opa(knob, LV_OPA_COVER, LV_STATE_DEFAULT);
        lv_obj_set_pos(knob, a.enabled ? 15 : 3, 3);
        lv_obj_clear_flag(knob, LV_OBJ_FLAG_CLICKABLE);

        /* delete button */
        lv_obj_t *del = lv_obj_create(row);
        lv_obj_remove_style_all(del);
        lv_obj_set_size(del, 36, 36);
        lv_obj_set_style_radius(del, 18, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_color(del, RED, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_opa(del, LV_OPA_60, LV_STATE_DEFAULT);
        lv_obj_set_pos(del, screen_w_ - 70, 8);
        lv_obj_add_flag(del, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(del, reinterpret_cast<void *>(static_cast<intptr_t>(toggle_index)));
        lv_obj_add_event_cb(del, [](lv_event_t *e) {
            lv_obj_t *obj = lv_event_get_target_obj(e);
            int idx = static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(obj)));
            auto *self = static_cast<ScreenAlarm *>(lv_event_get_user_data(e));
            AlarmManager::get_instance().remove_alarm(idx);
            self->refresh_list();
        }, LV_EVENT_CLICKED, this);

        lv_obj_t *del_icon = lv_label_create(del);
        lv_label_set_text(del_icon, LV_SYMBOL_CLOSE);
        lv_obj_set_style_text_color(del_icon, TEXT_WHITE, LV_STATE_DEFAULT);
        lv_obj_center(del_icon);
    }

    /* hide add button if at max */
    lv_obj_t *add_btn = lv_obj_get_child(list_panel_, -1);
    if (add_btn) {
        if (static_cast<int>(alarms.size()) >= AlarmManager::MAX_ALARMS) {
            lv_obj_add_flag(add_btn, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(add_btn, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* ═══════════════════ Ring overlay ═══════════════════ */

void ScreenAlarm::show_ring_overlay()
{
    if (ring_overlay_) return;

    lv_obj_t *scr = lv_screen_active();
    ring_overlay_ = lv_obj_create(scr);
    lv_obj_remove_style_all(ring_overlay_);
    lv_obj_set_size(ring_overlay_, screen_w_, screen_h_);
    lv_obj_set_pos(ring_overlay_, 0, 0);
    lv_obj_set_style_bg_color(ring_overlay_, BG_COLOR, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(ring_overlay_, LV_OPA_90, LV_STATE_DEFAULT);
    lv_obj_clear_flag(ring_overlay_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(ring_overlay_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(ring_overlay_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(ring_overlay_, 20, LV_STATE_DEFAULT);

    /* bell icon */
    lv_obj_t *bell = lv_label_create(ring_overlay_);
    lv_label_set_text(bell, LV_SYMBOL_BELL);
    lv_obj_set_style_text_color(bell, ACCENT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(bell, &lv_font_montserrat_30, LV_STATE_DEFAULT);

    /* ring text */
    lv_obj_t *ring_text = lv_label_create(ring_overlay_);
    lv_label_set_text(ring_text, "闹钟响了");
    lv_obj_set_style_text_color(ring_text, ACCENT, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(ring_text, &font_puhui_30_4, LV_STATE_DEFAULT);

    /* dismiss button */
    create_btn(ring_overlay_, "关闭", 160, 48, BTN_BG, ACCENT, &font_puhui_16_4,
               [](lv_event_t *e) {
                   auto *self = static_cast<ScreenAlarm *>(lv_event_get_user_data(e));
                   AlarmManager::get_instance().dismiss_ring();
                   self->hide_ring_overlay();
               }, this);
}

void ScreenAlarm::hide_ring_overlay()
{
    if (ring_overlay_) {
        lv_obj_delete(ring_overlay_);
        ring_overlay_ = nullptr;
    }
}

void ScreenAlarm::ring_check_cb(lv_timer_t *timer)
{
    auto *self = static_cast<ScreenAlarm *>(lv_timer_get_user_data(timer));
    bool ringing = AlarmManager::get_instance().is_ringing();
    if (ringing && !self->ring_overlay_) {
        self->show_ring_overlay();
    } else if (!ringing && self->ring_overlay_) {
        self->hide_ring_overlay();
    }
}

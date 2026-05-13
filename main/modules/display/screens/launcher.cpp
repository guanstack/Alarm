/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */
#include "esp_lv_adapter.h"
#include "private/utils.hpp"
#include "modules/display/display.hpp"
#include "launcher.hpp"

extern "C" {
LV_FONT_DECLARE(font_puhui_30_4);
LV_FONT_DECLARE(font_puhui_16_4);
LV_IMAGE_DECLARE(wallpaper2);
}

using namespace esp_brookesia;

/* ─── page definitions ─── */
enum class ActionTarget { None, Agent, Settings, Prayer, Alarm };

struct PageDef {
    const char *icon;
    const char *title;
    const char *subtitle;
    const char *action_text;
    ActionTarget target;
};

static const PageDef kPages[] = {
    { LV_SYMBOL_CALL,       "祷告",     "与神对话的时刻",   "开始您的祷告时光，与神深入交流",     ActionTarget::Prayer   },
    { LV_SYMBOL_VOLUME_MAX, "神圣牧师", "聆听神的教导",     "聆听神的声音，接受属灵的指导",       ActionTarget::Agent    },
    { LV_SYMBOL_LIST,       "经文",     "阅读圣经经文",     "每日精选圣经经文，滋养您的灵魂",     ActionTarget::None     },
    { LV_SYMBOL_LOOP,       "时间管理", "规划灵修时光",     "合理安排灵修时间，保持与神的连接",   ActionTarget::Alarm    },
    { LV_SYMBOL_IMAGE,      "背景管理", "自定义屏幕背景",   "自定义屏幕背景，提升视觉体验",       ActionTarget::None     },
    { LV_SYMBOL_SETTINGS,   "设置",     "个性化配置",       "个性化您的灵修体验",                 ActionTarget::Settings },
};

/* ─── colour palette ─── */
static constexpr lv_color_t  BG_COLOR       = LV_COLOR_MAKE(0x06, 0x09, 0x13);
static constexpr lv_color_t  ICON_BG        = LV_COLOR_MAKE(0xE0, 0xE0, 0xE0);
static constexpr lv_color_t  ICON_BORDER    = LV_COLOR_MAKE(0xC0, 0xC0, 0xC0);
static constexpr lv_color_t  TEXT_WHITE     = LV_COLOR_MAKE(0x1A, 0x1A, 0x2E);
static constexpr lv_color_t  TEXT_GREY      = LV_COLOR_MAKE(0x3A, 0x3A, 0x4A);
static constexpr lv_color_t  ACTION_BORDER  = LV_COLOR_MAKE(0x50, 0x50, 0x60);
static constexpr lv_color_t  DOT_ACTIVE     = LV_COLOR_MAKE(0x1A, 0x1A, 0x2E);
static constexpr lv_color_t  DOT_INACTIVE   = LV_COLOR_MAKE(0x60, 0x60, 0x70);

/* ─── lifecycle ─── */

ScreenLauncher::ScreenLauncher()
    : StateBase(BROOKESIA_DESCRIBE_TO_STR(DisplayScreen::Launcher))
{
}

ScreenLauncher::~ScreenLauncher() = default;

bool ScreenLauncher::on_enter(const std::string &from_state, const std::string &action)
{
    BROOKESIA_LOG_TRACE_GUARD_WITH_THIS();
    BROOKESIA_LOGI("Entering '%1%' from '%2%'", get_name(), from_state);

    create_ui();

    lv_display_t *lv_disp = lv_display_get_default();
    BROOKESIA_CHECK_NULL_RETURN(lv_disp, false, "No default display");
    auto ret = esp_lv_adapter_set_dummy_draw(lv_disp, false);
    BROOKESIA_CHECK_ESP_ERR_RETURN(ret, false, "Failed to disable dummy draw");

    return true;
}

bool ScreenLauncher::on_exit(const std::string &to_state, const std::string &action)
{
    BROOKESIA_LOG_TRACE_GUARD_WITH_THIS();
    BROOKESIA_LOGI("Exiting '%1%' to '%2%'", get_name(), to_state);

    destroy_ui();
    return true;
}

/* ─── page navigation ─── */

void ScreenLauncher::on_page_left()
{
    if (current_page_ > 0) {
        show_page(current_page_ - 1);
    }
}

void ScreenLauncher::on_page_right()
{
    if (current_page_ < PAGE_COUNT - 1) {
        show_page(current_page_ + 1);
    }
}

void ScreenLauncher::show_page(int index)
{
    if (index < 0 || index >= PAGE_COUNT) return;
    if (index == current_page_) return;

    /* hide old page, show new page */
    if (pages_[current_page_]) {
        lv_obj_add_flag(pages_[current_page_], LV_OBJ_FLAG_HIDDEN);
    }
    current_page_ = index;
    if (pages_[current_page_]) {
        lv_obj_clear_flag(pages_[current_page_], LV_OBJ_FLAG_HIDDEN);
    }

    update_dots();
}

/* ─── UI creation ─── */

void ScreenLauncher::create_ui()
{
    lv_display_t *lv_disp = lv_display_get_default();
    screen_w_ = lv_display_get_horizontal_resolution(lv_disp);
    screen_h_ = lv_display_get_vertical_resolution(lv_disp);

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, BG_COLOR, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_STATE_DEFAULT);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* wallpaper background */
    lv_obj_t *bg = lv_image_create(scr);
    lv_image_set_src(bg, &wallpaper2);
    lv_obj_set_size(bg, screen_w_, screen_h_);
    lv_obj_set_pos(bg, 0, 0);

    /* create all pages as full-screen overlapping panels */
    for (int i = 0; i < PAGE_COUNT; i++) {
        create_page(i);
        /* only show the first page initially */
        if (i != 0) {
            lv_obj_add_flag(pages_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* page dots */
    int dot_spacing = 18;
    int start_x = screen_w_ / 2 - (PAGE_COUNT - 1) * dot_spacing / 2;
    for (int i = 0; i < PAGE_COUNT; i++) {
        dots_[i] = lv_obj_create(scr);
        lv_obj_remove_style_all(dots_[i]);
        if (i == 0) {
            lv_obj_set_size(dots_[i], 10, 10);
            lv_obj_set_style_radius(dots_[i], 5, LV_STATE_DEFAULT);
            lv_obj_set_style_bg_color(dots_[i], DOT_ACTIVE, LV_STATE_DEFAULT);
            lv_obj_set_style_bg_opa(dots_[i], LV_OPA_100, LV_STATE_DEFAULT);
        } else {
            lv_obj_set_size(dots_[i], 8, 8);
            lv_obj_set_style_radius(dots_[i], 4, LV_STATE_DEFAULT);
            lv_obj_set_style_bg_color(dots_[i], DOT_INACTIVE, LV_STATE_DEFAULT);
            lv_obj_set_style_bg_opa(dots_[i], LV_OPA_30, LV_STATE_DEFAULT);
        }
        lv_obj_set_pos(dots_[i], start_x + i * dot_spacing, screen_h_ - 36);
    }

    current_page_ = 0;
}

void ScreenLauncher::create_page(int index)
{
    const PageDef &def = kPages[index];

    lv_obj_t *scr = lv_screen_active();

    /* each page is a full-screen container directly on the screen */
    lv_obj_t *page = lv_obj_create(scr);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, screen_w_, screen_h_);
    lv_obj_set_pos(page, 0, 0);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, LV_STATE_DEFAULT);
    pages_[index] = page;

    /* ── icon circle ── */
    int icon_sz = 64;
    int icon_x = (screen_w_ - icon_sz) / 2;
    int icon_y = 40 * screen_h_ / 360;
    lv_obj_t *icon = lv_obj_create(page);
    lv_obj_remove_style_all(icon);
    lv_obj_set_size(icon, icon_sz, icon_sz);
    lv_obj_set_pos(icon, icon_x, icon_y);
    lv_obj_set_style_radius(icon, icon_sz / 2, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(icon, ICON_BG, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(icon, LV_OPA_60, LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(icon, 1, LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(icon, ICON_BORDER, LV_STATE_DEFAULT);

    lv_obj_t *icon_label = lv_label_create(icon);
    lv_label_set_text(icon_label, def.icon);
    lv_obj_set_style_text_color(icon_label, TEXT_WHITE, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(icon_label, &lv_font_montserrat_24, LV_STATE_DEFAULT);
    lv_obj_center(icon_label);

    /* ── title ── */
    lv_obj_t *title = lv_label_create(page);
    lv_label_set_text(title, def.title);
    lv_obj_set_style_text_color(title, TEXT_WHITE, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(title, &font_puhui_30_4, LV_STATE_DEFAULT);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -40);

    /* ── subtitle ── */
    lv_obj_t *sub = lv_label_create(page);
    lv_label_set_text(sub, def.subtitle);
    lv_obj_set_style_text_color(sub, TEXT_GREY, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(sub, &font_puhui_16_4, LV_STATE_DEFAULT);
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, 10);

    /* ── left nav button ── */
    if (index > 0) {
        int btn_sz = 50;
        int btn_center_y = screen_h_ / 2 - btn_sz / 2;
        lv_obj_t *lbtn = lv_obj_create(page);
        lv_obj_remove_style_all(lbtn);
        lv_obj_set_size(lbtn, btn_sz, btn_sz);
        lv_obj_set_pos(lbtn, 10, btn_center_y);
        lv_obj_set_style_radius(lbtn, btn_sz / 2, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_color(lbtn, ICON_BG, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_opa(lbtn, LV_OPA_60, LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(lbtn, 1, LV_STATE_DEFAULT);
        lv_obj_set_style_border_color(lbtn, ICON_BORDER, LV_STATE_DEFAULT);
        lv_obj_add_flag(lbtn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(lbtn, [](lv_event_t *e) {
            auto *self = static_cast<ScreenLauncher *>(lv_event_get_user_data(e));
            self->on_page_left();
        }, LV_EVENT_CLICKED, this);

        lv_obj_t *arrow = lv_label_create(lbtn);
        lv_label_set_text(arrow, LV_SYMBOL_LEFT);
        lv_obj_set_style_text_color(arrow, TEXT_WHITE, LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(arrow, LV_FONT_DEFAULT, LV_STATE_DEFAULT);
        lv_obj_center(arrow);
    }

    /* ── right nav button ── */
    if (index < PAGE_COUNT - 1) {
        int btn_sz = 50;
        int btn_center_y = screen_h_ / 2 - btn_sz / 2;
        lv_obj_t *rbtn = lv_obj_create(page);
        lv_obj_remove_style_all(rbtn);
        lv_obj_set_size(rbtn, btn_sz, btn_sz);
        lv_obj_set_pos(rbtn, screen_w_ - 60, btn_center_y);
        lv_obj_set_style_radius(rbtn, btn_sz / 2, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_color(rbtn, ICON_BG, LV_STATE_DEFAULT);
        lv_obj_set_style_bg_opa(rbtn, LV_OPA_60, LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(rbtn, 1, LV_STATE_DEFAULT);
        lv_obj_set_style_border_color(rbtn, ICON_BORDER, LV_STATE_DEFAULT);
        lv_obj_add_flag(rbtn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(rbtn, [](lv_event_t *e) {
            auto *self = static_cast<ScreenLauncher *>(lv_event_get_user_data(e));
            self->on_page_right();
        }, LV_EVENT_CLICKED, this);

        lv_obj_t *arrow = lv_label_create(rbtn);
        lv_label_set_text(arrow, LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_color(arrow, TEXT_WHITE, LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(arrow, LV_FONT_DEFAULT, LV_STATE_DEFAULT);
        lv_obj_center(arrow);
    }

    /* ── action panel (bottom) ── */
    int btn_w = screen_w_ * 300 / 360;
    if (btn_w > screen_w_ - 30) btn_w = screen_w_ - 30;
    int btn_h = 56;
    int btn_x = (screen_w_ - btn_w) / 2;
    int btn_y = screen_h_ * 220 / 360;

    lv_obj_t *act = lv_obj_create(page);
    lv_obj_remove_style_all(act);
    lv_obj_set_size(act, btn_w, btn_h);
    lv_obj_set_pos(act, btn_x, btn_y);
    lv_obj_set_style_radius(act, btn_h / 2, LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(act, LV_OPA_0, LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(act, 1, LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(act, ACTION_BORDER, LV_STATE_DEFAULT);
    lv_obj_set_style_border_opa(act, LV_OPA_40, LV_STATE_DEFAULT);

    if (def.target != ActionTarget::None) {
        lv_obj_add_flag(act, LV_OBJ_FLAG_CLICKABLE);
        switch (def.target) {
        case ActionTarget::Agent:
            lv_obj_add_event_cb(act, [](lv_event_t *) {
                Display::get_instance().trigger_enter_agent();
            }, LV_EVENT_CLICKED, nullptr);
            break;
        case ActionTarget::Settings:
            lv_obj_add_event_cb(act, [](lv_event_t *) {
                Display::get_instance().trigger_enter_settings();
            }, LV_EVENT_CLICKED, nullptr);
            break;
        case ActionTarget::Prayer:
            lv_obj_add_event_cb(act, [](lv_event_t *) {
                Display::get_instance().trigger_enter_prayer();
            }, LV_EVENT_CLICKED, nullptr);
            break;
        case ActionTarget::Alarm:
            lv_obj_add_event_cb(act, [](lv_event_t *) {
                Display::get_instance().trigger_enter_alarm();
            }, LV_EVENT_CLICKED, nullptr);
            break;
        default:
            break;
        }
    }

    lv_obj_t *act_text = lv_label_create(act);
    lv_label_set_text(act_text, def.action_text);
    lv_obj_set_width(act_text, btn_w - 20);
    lv_label_set_long_mode(act_text, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(act_text, LV_TEXT_ALIGN_CENTER, LV_STATE_DEFAULT);
    lv_obj_set_style_text_color(act_text, TEXT_GREY, LV_STATE_DEFAULT);
    lv_obj_set_style_text_font(act_text, &font_puhui_16_4, LV_STATE_DEFAULT);
    lv_obj_center(act_text);
}

void ScreenLauncher::destroy_ui()
{
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (pages_[i]) {
            lv_obj_delete(pages_[i]);
            pages_[i] = nullptr;
        }
        if (dots_[i]) {
            lv_obj_delete(dots_[i]);
            dots_[i] = nullptr;
        }
    }
}

void ScreenLauncher::update_dots()
{
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (!dots_[i]) continue;
        if (i == current_page_) {
            lv_obj_set_size(dots_[i], 10, 10);
            lv_obj_set_style_radius(dots_[i], 5, LV_STATE_DEFAULT);
            lv_obj_set_style_bg_color(dots_[i], DOT_ACTIVE, LV_STATE_DEFAULT);
            lv_obj_set_style_bg_opa(dots_[i], LV_OPA_100, LV_STATE_DEFAULT);
        } else {
            lv_obj_set_size(dots_[i], 8, 8);
            lv_obj_set_style_radius(dots_[i], 4, LV_STATE_DEFAULT);
            lv_obj_set_style_bg_color(dots_[i], DOT_INACTIVE, LV_STATE_DEFAULT);
            lv_obj_set_style_bg_opa(dots_[i], LV_OPA_30, LV_STATE_DEFAULT);
        }
    }
}

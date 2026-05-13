/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */
#include <ctime>
#include "private/utils.hpp"
#include "brookesia/service_helper.hpp"
#include "alarm_manager.hpp"

using namespace esp_brookesia;
using NVSHelper = service::helper::NVS;
using AudioHelper = service::helper::Audio;

static const char *NVS_NAMESPACE = "alarm";
static const char *NVS_KEY = "list";
static const char *ALARM_RING_URL = "file:///sdcard/alarm/ring.mp3";

void AlarmManager::init(std::shared_ptr<lib_utils::TaskScheduler> scheduler)
{
    task_scheduler_ = scheduler;
    load_from_nvs();

    // Check alarms every 30 seconds
    task_scheduler_->post_periodic([this]() -> bool {
        time_t now;
        time(&now);
        struct tm ti;
        localtime_r(&now, &ti);

        // Skip if year < 2024 (time not synced yet)
        if (ti.tm_year + 1900 < 2024) {
            return true;
        }

        int current_minute = ti.tm_hour * 60 + ti.tm_min;
        if (current_minute == last_triggered_minute_) {
            return true;
        }

        for (auto &a : alarms_) {
            if (!a.enabled) continue;
            if (a.hour == ti.tm_hour && a.minute == ti.tm_min) {
                // Convert tm_wday (Sun=0) to our bitmask (Mon=bit0 ... Sun=bit6)
                int weekday = (ti.tm_wday + 6) % 7;
                if (a.repeat_days == 0 || (a.repeat_days & (1 << weekday))) {
                    trigger_ring();
                    last_triggered_minute_ = current_minute;
                    if (a.repeat_days == 0) {
                        a.enabled = false;
                        save_to_nvs();
                    }
                    break;
                }
            }
        }
        return true;
    }, 30 * 1000);

    BROOKESIA_LOGI("AlarmManager initialized with %1% alarms", alarms_.size());
}

bool AlarmManager::add_alarm(uint8_t hour, uint8_t minute, uint8_t repeat_days)
{
    if (static_cast<int>(alarms_.size()) >= MAX_ALARMS) {
        return false;
    }
    AlarmEntry entry;
    entry.hour = hour;
    entry.minute = minute;
    entry.enabled = true;
    entry.repeat_days = repeat_days;
    alarms_.push_back(entry);
    save_to_nvs();
    return true;
}

void AlarmManager::remove_alarm(int index)
{
    if (index < 0 || index >= static_cast<int>(alarms_.size())) return;
    alarms_.erase(alarms_.begin() + index);
    save_to_nvs();
}

void AlarmManager::toggle_alarm(int index, bool enabled)
{
    if (index < 0 || index >= static_cast<int>(alarms_.size())) return;
    alarms_[index].enabled = enabled;
    save_to_nvs();
}

void AlarmManager::dismiss_ring()
{
    stop_ring();
}

void AlarmManager::load_from_nvs()
{
    auto result = NVSHelper::get_key_value<std::vector<AlarmEntry>>(NVS_NAMESPACE, NVS_KEY);
    if (result) {
        alarms_ = result.value();
        BROOKESIA_LOGI("Loaded %1% alarms from NVS", alarms_.size());
    } else {
        BROOKESIA_LOGW("No alarms in NVS, starting empty");
        alarms_.clear();
    }
}

void AlarmManager::save_to_nvs()
{
    auto result = NVSHelper::save_key_value(NVS_NAMESPACE, NVS_KEY, alarms_);
    if (!result) {
        BROOKESIA_LOGE("Failed to save alarms to NVS: %1%", result.error());
    }
}

void AlarmManager::trigger_ring()
{
    if (is_ringing_) return;
    is_ringing_ = true;

    AudioHelper::PlayUrlConfig config{};
    config.interrupt = true;
    config.loop_count = 9999;
    std::vector<std::string> urls = { ALARM_RING_URL };
    AudioHelper::call_function_async(
        AudioHelper::FunctionId::PlayUrls,
        BROOKESIA_DESCRIBE_TO_JSON(urls).as_array(),
        BROOKESIA_DESCRIBE_TO_JSON(config).as_object()
    );

    BROOKESIA_LOGI("Alarm ringing!");
}

void AlarmManager::stop_ring()
{
    if (!is_ringing_) return;
    is_ringing_ = false;

    AudioHelper::call_function_async(
        AudioHelper::FunctionId::PlayControl,
        BROOKESIA_DESCRIBE_TO_STR(AudioHelper::PlayControlAction::Stop)
    );

    BROOKESIA_LOGI("Alarm ring stopped");
}

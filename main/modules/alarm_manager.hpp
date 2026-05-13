/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */
#pragma once

#include <cstdint>
#include <vector>
#include "brookesia/lib_utils/task_scheduler.hpp"
#include "brookesia/lib_utils/describe_helpers.hpp"

struct AlarmEntry {
    uint8_t hour = 0;        // 0-23
    uint8_t minute = 0;      // 0-59
    bool enabled = true;
    uint8_t repeat_days = 0; // bitmask: bit0=Mon ... bit6=Sun, 0x00=once
};

BROOKESIA_DESCRIBE_STRUCT(AlarmEntry, (), (hour, minute, enabled, repeat_days));

class AlarmManager {
public:
    static AlarmManager &get_instance()
    {
        static AlarmManager instance;
        return instance;
    }

    void init(std::shared_ptr<esp_brookesia::lib_utils::TaskScheduler> scheduler);

    const std::vector<AlarmEntry> &get_alarms() const { return alarms_; }
    bool add_alarm(uint8_t hour, uint8_t minute, uint8_t repeat_days);
    void remove_alarm(int index);
    void toggle_alarm(int index, bool enabled);

    void dismiss_ring();
    bool is_ringing() const { return is_ringing_; }

    static constexpr int MAX_ALARMS = 5;

private:
    AlarmManager() = default;
    ~AlarmManager() = default;
    AlarmManager(const AlarmManager &) = delete;
    AlarmManager &operator=(const AlarmManager &) = delete;

    void load_from_nvs();
    void save_to_nvs();
    void trigger_ring();
    void stop_ring();

    std::vector<AlarmEntry> alarms_;
    std::shared_ptr<esp_brookesia::lib_utils::TaskScheduler> task_scheduler_;
    bool is_ringing_ = false;
    int last_triggered_minute_ = -1;
};

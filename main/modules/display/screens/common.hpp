/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */
#pragma once

#include "brookesia/lib_utils/describe_helpers.hpp"

enum class DisplayScreen {
    Launcher,
    Agent,
    Settings,
    Prayer,
    Alarm,
    Max,
};

enum class DisplayAction {
    EnterAgent,
    EnterSettings,
    EnterPrayer,
    EnterAlarm,
    BackToLauncher,
    Max,
};

BROOKESIA_DESCRIBE_ENUM(DisplayScreen, Launcher, Agent, Settings, Prayer, Alarm, Max)
BROOKESIA_DESCRIBE_ENUM(DisplayAction, EnterAgent, EnterSettings, EnterPrayer, EnterAlarm, BackToLauncher, Max)

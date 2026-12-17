/**
 * @file watchdog_manager.h
 * @brief Task watchdog manager, reboots the board if a task gets stuck
 */

#pragma once
#include <esp_task_wdt.h>
#include "config.h"

class WatchdogManager {
public:
  /// @brief Initialize the watchdog with the WDT_TIMEOUT_SEC timeout
  void begin();

  /// @brief Add the current task to the watchdog
  void addCurrentTask();

  /// @brief Feed the watchdog; must be called before the timeout
  void feed();
};

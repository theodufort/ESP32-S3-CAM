/**
 * @file watchdog_manager.cpp
 * @brief Task watchdog manager implementation
 *
 * Note: Arduino-ESP32 2.x (ESP-IDF 4.4) already initializes the Task Watchdog in
 *       app_main() (5 s timeout, watching both cores' idle tasks).
 *       Calling esp_task_wdt_init() again returns ESP_ERR_INVALID_STATE,
 *       so on that version we keep it and just add the streaming task.
 */

#include <Arduino.h>
#include "watchdog_manager.h"
#include "esp_idf_version.h"
#include "esp_log.h"

static const char* WDT_TAG = "WDT";

void WatchdogManager::begin() {
#if ESP_IDF_VERSION_MAJOR >= 5
  // ESP-IDF 5.x (Arduino-ESP32 3.x): safe to reconfigure
  esp_task_wdt_config_t wdt_config = {
    .timeout_ms = WDT_TIMEOUT_SEC * 1000,
    .idle_core_mask = 0,        // Don't watch the idle tasks
    .trigger_panic = true,      // Timeout triggers a panic -> reboot
  };
  esp_task_wdt_deinit();
  esp_task_wdt_init(&wdt_config);
  Serial.printf("[WDT] Watchdog reconfigured, timeout: %d s\n", WDT_TIMEOUT_SEC);
#else
  // ESP-IDF 4.x: the system already started the watchdog (5 s timeout)
  // Try to reconfigure it; keep the system default if that fails
  esp_err_t err = esp_task_wdt_init(WDT_TIMEOUT_SEC, true);
  if (err == ESP_OK) {
    Serial.printf("[WDT] Watchdog reconfigured, timeout: %d s\n", WDT_TIMEOUT_SEC);
  } else {
    Serial.println("[WDT] Using the system default watchdog (5 s timeout)");
  }
#endif
}

void WatchdogManager::addCurrentTask() {
  esp_err_t err = esp_task_wdt_add(NULL);
  if (err == ESP_OK) {
    Serial.println("[WDT] Current task added to the watchdog");
  } else if (err == ESP_ERR_INVALID_STATE) {
    // The task may already be added
    Serial.println("[WDT] Current task is already watched");
  } else {
    ESP_LOGW(WDT_TAG, "Failed to add task to the watchdog: %s", esp_err_to_name(err));
  }
}

void WatchdogManager::feed() {
  esp_task_wdt_reset();
}

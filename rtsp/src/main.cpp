/**
 * @file main.cpp
 * @brief Goouuu ESP32-S3-CAM RTSP video streaming server: entry point
 *
 * RTSP video streaming server for the ESP32-S3 camera board.
 *
 * Modules:
 *   config.h            - global settings (pins, parameters, thresholds)
 *   led_controller      - NeoPixel LED status (with blinking)
 *   watchdog_manager    - task watchdog, catches a stuck streaming task
 *   camera_manager      - camera init (OV3660 hardware JPEG or GC2145 software JPEG),
 *                         frame capture, runtime quality changes
 *   network_quality     - network quality monitor (RSSI + FPS), bitrate recommendation
 *   wifi_connector      - WiFiManager provisioning, disconnect detection, reboot on timeout
 *   rtsp_stream         - RTSP server lifecycle + streaming task
 *   device_info         - device info printout
 *   main.cpp            - wires the modules together
 *
 * Hardware: Goouuu ESP32-S3-CAM (ESP32-S3 + OV3660 or GC2145 + PSRAM)
 */

#include <Arduino.h>
#include <esp_log.h>

#include "config.h"
#include "led_controller.h"
#include "watchdog_manager.h"
#include "camera_manager.h"
#include "network_quality.h"
#include "wifi_connector.h"
#include "rtsp_stream.h"
#include "device_info.h"

// ===========================
// Global module instances
// ===========================
LEDController     led;
WatchdogManager   watchdog;
CameraManager     camera;
NetworkQuality    networkQuality;
WiFiConnector     wifi(led);
RTSPStream        rtsp(camera, networkQuality, watchdog, led);

// Wi-Fi monitor task handle
TaskHandle_t monitorTaskHandle = NULL;

// ===========================
// Wi-Fi disconnect monitor task
// ===========================
void monitorTask(void* pvParameters) {
  Serial.println("[Monitor] Wi-Fi monitor task started");

  while (true) {
    wifi.checkConnection();
    led.update();  // Also drives the LED blinking
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

// ===========================
// Program entry point
// ===========================
void setup() {
  // --- Serial ---
  Serial.begin(115200);
  delay(500);
  esp_log_level_set("*", ESP_LOG_INFO);

  Serial.println("\n");
  Serial.println("╔══════════════════════════════════════╗");
  Serial.println("║   Goouuu-CAM RTSP streaming server   ║");
  Serial.println("║   ESP32-S3 + OV3660 / GC2145         ║");
  Serial.println("╚══════════════════════════════════════╝");

  // --- LED ---
  led.begin();
  led.setState(LEDState::BOOTING);

  // --- Watchdog ---
  watchdog.begin();

  // --- Wi-Fi provisioning ---
  if (!wifi.begin()) {
    led.setState(LEDState::ERROR);
    delay(3000);
    ESP.restart();
  }

  // --- Camera ---
  led.setState(LEDState::BOOTING);
  if (!camera.begin()) {
    Serial.println("[Camera] Init failed! Rebooting in 5 seconds...");
    led.setState(LEDState::ERROR);
    delay(5000);
    ESP.restart();
  }

  // --- Network quality monitor ---
  networkQuality.begin();

  // --- RTSP server ---
  if (!rtsp.begin()) {
    // rtsp.begin() reboots on failure, so this is never reached
    return;
  }

  // --- Start the streaming task ---
  rtsp.startVideoTask();

  // --- Start the Wi-Fi monitor task (low priority) ---
  xTaskCreate(monitorTask, "Monitor", 4096, NULL, 1, &monitorTaskHandle);

  // --- Print device info ---
  printDeviceInfo(rtsp, camera, networkQuality);

  // --- Running normally: LED green ---
  led.setState(LEDState::STREAMING);

  // --- Delete the Arduino loop task to free ~8 KB of RAM ---
  Serial.println("[System] Init complete, deleting the loop task to free memory...");
  delay(100);
  vTaskDelete(NULL);
}

/**
 * @brief Arduino main loop (deleted, never runs)
 *
 * Wi-Fi monitoring is done by monitorTask()
 * Streaming is done by RTSPStream::videoLoop()
 */
void loop() {
  vTaskDelete(NULL);
}

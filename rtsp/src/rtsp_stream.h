/**
 * @file rtsp_stream.h
 * @brief RTSP streaming manager: server lifecycle + streaming task + watchdog + adaptive bitrate
 */

#pragma once
#include <ESP32-RTSPServer.h>
#include "camera_manager.h"
#include "network_quality.h"
#include "watchdog_manager.h"
#include "led_controller.h"
#include "config.h"

class RTSPStream {
public:
  RTSPStream(CameraManager& cam, NetworkQuality& netQ, WatchdogManager& wdt,
             LEDController& led);

  /// @brief Configure and start the RTSP server
  /// @return true on success, false on failure
  bool begin();

  /// @brief Start the FreeRTOS streaming task
  void startVideoTask();

  /// @brief Get the RTSP server (used by device_info)
  RTSPServer& getServer();

private:
  RTSPServer _server;
  CameraManager&    _cam;
  NetworkQuality&   _netQ;
  WatchdogManager&  _wdt;
  LEDController&    _led;

  TaskHandle_t _videoTaskHandle = NULL;

  /// @brief Streaming task main loop
  void videoLoop();

  /// @brief FreeRTOS task entry point (static)
  static void videoTaskEntry(void* pvParameters);
};

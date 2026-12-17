/**
 * @file wifi_connector.h
 * @brief Wi-Fi connection manager: provisioning, disconnect detection, reboot on timeout
 *
 * Note: this polls WiFi.status() instead of using WiFi.onEvent() callbacks.
 * Reason: when WiFiManager is destroyed it calls WiFi.removeEvent(), which edits the
 *         lwIP event handler list; with other callbacks registered at the same time the
 *         TCP/IP thread can crash on a null pointer in igmp_lookfor_group.
 */

#pragma once
#include <WiFi.h>
#include "config.h"
#include "led_controller.h"

class WiFiConnector {
public:
  /// @param led LED controller, for status indication
  explicit WiFiConnector(LEDController& led);

  /// @brief Initialize Wi-Fi through WiFiManager provisioning
  /// @return true when connected, false on failure (reboots internally)
  bool begin();

  /// @brief Whether Wi-Fi is connected
  bool isConnected() const;

  /// @brief Call periodically: poll for disconnects, reboot after the timeout
  void checkConnection();

private:
  LEDController& _led;
  unsigned long _disconnectTime = 0;  // When the link dropped (millis), 0 = connected
  bool _wasConnected = false;
  bool _wasDisconnected = false;      // Whether the link is currently down
};

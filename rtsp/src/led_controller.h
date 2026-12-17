/**
 * @file led_controller.h
 * @brief NeoPixel LED status controller
 */

#pragma once
#include <Adafruit_NeoPixel.h>
#include "config.h"

/**
 * @brief LED states, each with its own color
 */
enum class LEDState {
  OFF,               // Off
  BOOTING,           // Booting (blue)
  WIFI_CONNECTING,   // Wi-Fi provisioning (blinking blue)
  WIFI_CONNECTED,    // Wi-Fi connected (green)
  WIFI_DISCONNECTED, // Wi-Fi lost (blinking orange)
  STREAMING,         // Streaming (bright green)
  ERROR,             // Error (blinking red)
};

class LEDController {
public:
  void begin();
  void setState(LEDState state);
  void setColor(uint8_t r, uint8_t g, uint8_t b);
  /** @brief Call periodically to drive the blinking */
  void update();

private:
  Adafruit_NeoPixel _pixels;
  LEDState _state = LEDState::OFF;
  bool _blinkOn = false;
  uint32_t _lastBlinkTime = 0;
  static constexpr uint32_t BLINK_INTERVAL_MS = 500;
};

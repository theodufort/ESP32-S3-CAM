/**
 * @file led_controller.cpp
 * @brief NeoPixel LED status controller implementation
 */

#include <Arduino.h>
#include "led_controller.h"

void LEDController::begin() {
  _pixels = Adafruit_NeoPixel(PIX_NUM, PIN_PIXS, NEO_GRB + NEO_KHZ800);
  _pixels.begin();
  _pixels.setBrightness(LED_BRIGHTNESS);
  _pixels.clear();
  _pixels.show();
  Serial.println("[LED] NeoPixel initialized");
}

void LEDController::setColor(uint8_t r, uint8_t g, uint8_t b) {
  _pixels.setPixelColor(0, _pixels.Color(r, g, b));
  _pixels.show();
}

void LEDController::setState(LEDState state) {
  _state = state;
  // Set the color right away; update() handles blinking
  switch (state) {
    case LEDState::OFF:              setColor(0, 0, 0); break;
    case LEDState::BOOTING:          setColor(0, 0, 64); break;
    case LEDState::WIFI_CONNECTING:  setColor(0, 0, 64); break;
    case LEDState::WIFI_CONNECTED:   setColor(0, 64, 0); break;
    case LEDState::WIFI_DISCONNECTED:setColor(64, 16, 0); break;
    case LEDState::STREAMING:        setColor(0, 128, 0); break;
    case LEDState::ERROR:            setColor(64, 0, 0); break;
  }
}

void LEDController::update() {
  uint32_t now = millis();
  if (now - _lastBlinkTime < BLINK_INTERVAL_MS) return;
  _lastBlinkTime = now;

  // Only some states blink
  switch (_state) {
    case LEDState::WIFI_CONNECTING:
      _blinkOn = !_blinkOn;
      setColor(0, 0, _blinkOn ? 64 : 0);
      break;
    case LEDState::WIFI_DISCONNECTED:
      _blinkOn = !_blinkOn;
      setColor(_blinkOn ? 64 : 0, _blinkOn ? 16 : 0, 0);
      break;
    case LEDState::ERROR:
      _blinkOn = !_blinkOn;
      setColor(_blinkOn ? 64 : 0, 0, 0);
      break;
    default:
      break;  // Steady states need nothing
  }
}

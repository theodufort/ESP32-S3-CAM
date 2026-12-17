/**
 * @file wifi_connector.cpp
 * @brief Wi-Fi connection manager implementation
 *
 * Important: WiFiManager must be a local variable in begin(), not a class member.
 * Reason: during autoConnect() WiFiManager registers Wi-Fi event callbacks and creates
 *         a WebServer (port 80). If the object is never destroyed those resources are not
 *         cleaned up and conflict with the RTSP server's network stack (lwIP/IGMP).
 *
 * Important: no WiFi.onEvent() callbacks; checkConnection() polls instead.
 *            WiFi.removeEvent() during WiFiManager's destructor can crash lwIP.
 */

#include <Arduino.h>
#include <WiFiManager.h>
#include "wifi_connector.h"

WiFiConnector::WiFiConnector(LEDController& led) : _led(led) {}

bool WiFiConnector::begin() {
  Serial.println("\n========== Wi-Fi provisioning ==========");
  _led.setState(LEDState::WIFI_CONNECTING);

  // AP name: Goouuu-Cam-XXXX (last 4 hex digits of the MAC)
  uint64_t mac = ESP.getEfuseMac();
  char apName[32];
  snprintf(apName, sizeof(apName), "%s-%04X", WIFI_AP_BASE,
           (uint16_t)(mac & 0xFFFF));

  // WiFiManager is a local on purpose: it is destroyed after autoConnect returns,
  // which cleans up its event callbacks and WebServer
  WiFiManager wm;
  wm.setConfigPortalTimeout(WIFI_PORTAL_TIMEOUT);
  wm.setMinimumSignalQuality(15);

  Serial.printf("[WiFi] AP name: %s (open network, no password)\n", apName);
  Serial.println("[WiFi] Connecting to Wi-Fi...");

  bool res = wm.autoConnect(apName);

  // wm is destroyed here -> WiFi.removeEvent(wm_event_id) runs -> WebServer cleaned up

  if (!res) {
    Serial.println("[WiFi] Provisioning failed! Rebooting after timeout...");
    _led.setState(LEDState::ERROR);
    delay(3000);
    ESP.restart();
    return false;
  }

  _wasConnected = true;

  Serial.println("[WiFi] Wi-Fi connected!");
  Serial.printf("[WiFi] SSID: %s\n", WiFi.SSID().c_str());
  Serial.printf("[WiFi] IP address: %s\n", WiFi.localIP().toString().c_str());
  Serial.printf("[WiFi] Signal strength: %d dBm\n", WiFi.RSSI());

  _led.setState(LEDState::WIFI_CONNECTED);
  return true;
}

bool WiFiConnector::isConnected() const {
  return WiFi.status() == WL_CONNECTED;
}

void WiFiConnector::checkConnection() {
  static unsigned long lastCheck = 0;
  unsigned long now = millis();

  // Check every WIFI_MONITOR_INTERVAL seconds
  if (now - lastCheck < (unsigned long)WIFI_MONITOR_INTERVAL * 1000) return;
  lastCheck = now;

  if (isConnected()) {
    // Connection restored
    if (_wasDisconnected) {
      Serial.println("[WiFi] Reconnected!");
      _wasDisconnected = false;
      _led.setState(LEDState::STREAMING);
    }
    return;
  }

  // Not connected
  if (!_wasConnected) return;  // Don't check before the first provisioning

  if (!_wasDisconnected) {
    // Just dropped
    _wasDisconnected = true;
    _disconnectTime = now;
    Serial.println("[WiFi] Connection lost! Waiting for auto-reconnect...");
    _led.setState(LEDState::WIFI_DISCONNECTED);
    return;
  }

  // Disconnected for a while
  unsigned long elapsed = (now - _disconnectTime) / 1000;
  Serial.printf("[WiFi] Disconnected for %lu s (reboots at %d s)\n",
                elapsed, WIFI_RECONNECT_TIMEOUT);

  if (elapsed >= WIFI_RECONNECT_TIMEOUT) {
    Serial.println("[WiFi] Disconnect timeout, rebooting...");
    _led.setState(LEDState::ERROR);
    delay(1000);
    ESP.restart();
  }
}

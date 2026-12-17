/**
 * @file network_quality.cpp
 * @brief Network quality monitor and adaptive bitrate implementation
 */

#include <Arduino.h>
#include "network_quality.h"

void NetworkQuality::begin() {
  _rssi = WiFi.RSSI();
  _recommendedQuality = CAMERA_JPEG_QUALITY;
  _lastUpdate = millis();
  Serial.println("[NetQuality] Network quality monitor started");
}

void NetworkQuality::update(uint32_t currentFps) {
  uint32_t now = millis();
  if (now - _lastUpdate < ADAPTIVE_QUALITY_INTERVAL_MS) return;
  _lastUpdate = now;

  _rssi = WiFi.RSSI();
  int newQuality = computeQuality(_rssi, currentFps);

  // Only log when the recommended quality changes
  if (newQuality != _recommendedQuality) {
    Serial.printf("[NetQuality] RSSI=%d dBm, FPS=%u, quality %d->%d\n",
                  _rssi, currentFps, _recommendedQuality, newQuality);
  }
  _recommendedQuality = newQuality;
}

int NetworkQuality::computeQuality(int rssi, uint32_t fps) const {
  int target;

  // Step 1: base quality from RSSI
  if (rssi >= RSSI_EXCELLENT) {
    target = QUALITY_MIN;           // Excellent signal: best quality
  } else if (rssi >= RSSI_GOOD) {
    target = CAMERA_JPEG_QUALITY;   // Good signal: default quality
  } else if (rssi >= RSSI_FAIR) {
    target = 15;                    // Fair signal: lower quality a bit
  } else {
    target = QUALITY_MAX;           // Poor signal: lowest quality
  }

  // Step 2: if FPS is too low (network congested), lower it further
  if (fps > 0 && fps < FPS_LOW_THRESHOLD) {
    target += QUALITY_STEP;
    if (target > QUALITY_MAX) target = QUALITY_MAX;
  }

  return target;
}

int NetworkQuality::getRecommendedQuality() const {
  return _recommendedQuality;
}

int NetworkQuality::getRSSI() const {
  return _rssi;
}

bool NetworkQuality::isPoor() const {
  return _rssi < RSSI_FAIR;
}

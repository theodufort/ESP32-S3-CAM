/**
 * @file network_quality.h
 * @brief Network quality monitor and adaptive bitrate
 *
 * Adjusts the camera's JPEG quality from the Wi-Fi signal strength (RSSI) and
 * the actual RTSP frame rate (rtpFps), lowering the bitrate on weak links to keep video smooth.
 */

#pragma once
#include <WiFi.h>
#include "config.h"

class NetworkQuality {
public:
  /// @brief Start monitoring network quality
  void begin();

  /// @brief Call periodically: sample RSSI + FPS and compute the recommended quality
  /// @param currentFps Current actual RTSP frame rate (from RTSPServer.rtpFps)
  void update(uint32_t currentFps);

  /// @brief Recommended JPEG quality (0-63, lower is better)
  int getRecommendedQuality() const;

  /// @brief Current RSSI (dBm)
  int getRSSI() const;

  /// @brief Whether the network is poor (RSSI < RSSI_FAIR)
  bool isPoor() const;

private:
  int _rssi = 0;
  int _recommendedQuality = CAMERA_JPEG_QUALITY;
  uint32_t _lastUpdate = 0;

  /// @brief Compute the target quality from RSSI and FPS
  int computeQuality(int rssi, uint32_t fps) const;
};

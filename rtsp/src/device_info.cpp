/**
 * @file device_info.cpp
 * @brief Device info printout implementation
 */

#include <Arduino.h>
#include "device_info.h"

// Format a byte count as a readable string
static String fmtSize(size_t bytes) {
  const char* sizes[] = {"B", "KB", "MB", "GB"};
  int order = 0;
  while (bytes >= 1024 && order < 3) {
    order++;
    bytes /= 1024;
  }
  return String(bytes) + " " + sizes[order];
}

void printDeviceInfo(RTSPStream& rtsp, CameraManager& cam,
                     NetworkQuality& netQ) {
  RTSPServer& srv = rtsp.getServer();

  Serial.println("\n========== Device info ==========");

  // Chip
  Serial.println("--- Chip ---");
  Serial.printf("  Chip MAC: %012llX\n", ESP.getEfuseMac());
  Serial.printf("  Flash size: %s\n", fmtSize(ESP.getFlashChipSize()).c_str());
  if (psramFound()) {
    Serial.printf("  PSRAM size: %s\n", fmtSize(ESP.getPsramSize()).c_str());
  } else {
    Serial.println("  PSRAM: not found");
  }

  // Firmware
  Serial.println("\n--- Firmware ---");
  Serial.printf("  Firmware size: %s\n", fmtSize(ESP.getSketchSize()).c_str());
  Serial.printf("  Free space: %s\n", fmtSize(ESP.getFreeSketchSpace()).c_str());

  // Network
  Serial.println("\n--- Network ---");
  Serial.printf("  Wi-Fi SSID: %s\n", WiFi.SSID().c_str());
  Serial.printf("  IP address: %s\n", WiFi.localIP().toString().c_str());
  Serial.printf("  MAC address: %s\n", WiFi.macAddress().c_str());
  Serial.printf("  Signal strength: %d dBm\n", WiFi.RSSI());

  // Camera
  Serial.println("\n--- Camera ---");
  int w, h;
  cam.getResolution(w, h);
  Serial.printf("  Resolution: %dx%d\n", w, h);
  Serial.printf("  Pixel format: %s (%s JPEG)\n", cam.getPixelFormatStr(),
                cam.isJpegSupported() ? "hardware" : "software");
  Serial.printf("  JPEG quality: %d\n", cam.getQuality());

  // RTSP server
  Serial.println("\n--- RTSP server ---");
  Serial.printf("  RTSP port: %d\n", srv.rtspPort);
  Serial.printf("  Transport: %d\n", srv.transport);
  Serial.printf("  Max clients: %d\n", srv.maxRTSPClients);
  Serial.printf("  Current frame rate: %u fps\n", srv.rtpFps);

  // RTSP playback address
  Serial.println("\n========================================");
  Serial.printf("  >>> RTSP address: rtsp://%s:%d <<<\n",
                WiFi.localIP().toString().c_str(), srv.rtspPort);
  Serial.println("  Open this address in VLC or another player to watch");
  Serial.println("========================================\n");

  // System
  Serial.printf("  Active tasks: %u\n", uxTaskGetNumberOfTasks() - 1);
  Serial.printf("  Free heap: %s\n", fmtSize(ESP.getFreeHeap()).c_str());
}

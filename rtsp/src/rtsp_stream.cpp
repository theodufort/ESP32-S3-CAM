/**
 * @file rtsp_stream.cpp
 * @brief RTSP streaming manager implementation
 *
 * Two modes:
 * 1. Hardware JPEG sensors (OV3660): stream the JPEG frames directly
 * 2. Sensors without JPEG (GC2145, etc.): capture RGB565 frames, encode to JPEG in software, then stream
 */

#include <Arduino.h>
#include <stdexcept>
#include "rtsp_stream.h"

RTSPStream::RTSPStream(CameraManager& cam, NetworkQuality& netQ,
                       WatchdogManager& wdt, LEDController& led)
    : _cam(cam), _netQ(netQ), _wdt(wdt), _led(led) {}

bool RTSPStream::begin() {
  Serial.println("\n========== RTSP server start ==========");

  // No authentication
  _server.setCredentials("", "");
  _server.maxRTSPClients = RTSP_MAX_CLIENTS;

  // VIDEO_ONLY transport, so a subtitles stream does not interfere
  if (_server.init(RTSPServer::VIDEO_ONLY)) {
    Serial.println("[RTSP] RTSP server started!");
    Serial.printf("[RTSP] Address: rtsp://%s:554/\n",
                  WiFi.localIP().toString().c_str());
    return true;
  }

  Serial.println("[RTSP] RTSP server failed to start! Rebooting in 5 seconds...");
  _led.setState(LEDState::ERROR);
  delay(5000);
  ESP.restart();
  return false;
}

void RTSPStream::startVideoTask() {
  xTaskCreate(videoTaskEntry, "Video", VIDEO_TASK_STACK, this,
              VIDEO_TASK_PRIORITY, &_videoTaskHandle);
  Serial.println("[RTSP] Streaming task created");
}

RTSPServer& RTSPStream::getServer() {
  return _server;
}

// ============================
// Streaming task
// ============================

void RTSPStream::videoTaskEntry(void* pvParameters) {
  auto* self = static_cast<RTSPStream*>(pvParameters);
  self->videoLoop();
}

void RTSPStream::videoLoop() {
  Serial.println("[RTSP] Streaming task started");

  // Put the streaming task under watchdog supervision
  _wdt.addCurrentTask();

  const bool hwJpeg = _cam.isJpegSupported();
  Serial.printf("[RTSP] Streaming mode: %s\n", hwJpeg ? "hardware JPEG" : "software JPEG encoding");

  // Frame-rate control
  const TickType_t frameInterval = (TARGET_FPS > 0)
      ? pdMS_TO_TICKS(1000 / TARGET_FPS)
      : 0;
  TickType_t lastWakeTime = xTaskGetTickCount();

  // Statistics
  uint32_t fbFailCount = 0;
  uint32_t encFailCount = 0;
  uint32_t frameCount = 0;
  uint32_t lastStatsTime = millis();
  uint32_t idleCount = 0;  // Idle count (no client connected)

  // Consecutive send failures (guards against the client-disconnect race)
  uint32_t sendFailCount = 0;
  const uint32_t MAX_SEND_FAIL = 5;  // 5 failures in a row reset the server

  while (true) {
    // --- Stream ---
    if (_server.readyToSendFrame()) {
      camera_fb_t* fb = _cam.getFrame();
      if (fb) {
        bool sendOk = false;

        // try-catch guard: when a client disconnects the library may touch freed session memory
        // (known ESP32-RTSPServer race: the RTSP task deletes the session while the video task is still sending)
        try {
          if (hwJpeg) {
            _server.sendRTSPFrame(fb->buf, fb->len, _cam.getQuality(),
                                  fb->width, fb->height);
          } else {
            // Software JPEG encoding: RGB565 -> JPEG
            uint8_t* jpegBuf = nullptr;
            size_t jpegLen = 0;
            if (_cam.encodeJpeg(fb, &jpegBuf, &jpegLen)) {
              if (jpegBuf && jpegLen > 0) {
                _server.sendRTSPFrame(jpegBuf, jpegLen, _cam.getQuality(),
                                      fb->width, fb->height);
                free(jpegBuf);
                encFailCount = 0;
              } else {
                Serial.println("[RTSP] Software encoder returned no data!");
              }
            } else {
              encFailCount++;
              if (encFailCount % 10 == 1) {
                Serial.printf("[RTSP] Software encoding failed (%u in a row), heap=%u, PSRAM=%u\n",
                              encFailCount, ESP.getFreeHeap(), ESP.getFreePsram());
              }
            }
          }
          sendOk = true;
        } catch (const std::exception& e) {
          Serial.printf("[RTSP] Send exception (client probably disconnected): %s\n", e.what());
        } catch (...) {
          Serial.println("[RTSP] Send exception: unknown error (client probably disconnected)");
        }

        _cam.returnFrame(fb);

        if (sendOk) {
          fbFailCount = 0;
          sendFailCount = 0;
          frameCount++;
        } else {
          sendFailCount++;
          if (sendFailCount >= MAX_SEND_FAIL) {
            Serial.printf("[RTSP] %u send failures in a row, resetting the RTSP server...\n", sendFailCount);
            _server.deinit();
            delay(100);
            if (_server.init(RTSPServer::VIDEO_ONLY)) {
              Serial.println("[RTSP] Server reset, waiting for new clients");
            } else {
              Serial.println("[RTSP] Server reset failed! Rebooting in 10 seconds...");
              _led.setState(LEDState::ERROR);
              delay(10000);
              ESP.restart();
            }
            sendFailCount = 0;
            frameCount = 0;
            lastStatsTime = millis();
            continue;
          }
        }
      } else {
        fbFailCount++;
        if (fbFailCount % 30 == 1) {
          Serial.printf("[Camera] Failed to get a frame (%u in a row)\n", fbFailCount);
        }
      }
    } else {
      // No client connected or not playing: use a longer delay to save CPU
      idleCount++;
      _wdt.feed();
      vTaskDelay(pdMS_TO_TICKS(IDLE_DELAY_MS));
      // Skip the frame-rate control below; we already waited
      uint32_t now2 = millis();
      if (now2 - lastStatsTime >= 10000) {
        Serial.printf("[RTSP] Heartbeat: waiting for a client... (idle %u) heap=%u PSRAM=%u\n",
                      idleCount, ESP.getFreeHeap(), ESP.getFreePsram());
        idleCount = 0;
        lastStatsTime = now2;
      }
      _netQ.update(_server.rtpFps);
      continue;
    }

    // --- Adaptive bitrate ---
    _netQ.update(_server.rtpFps);
    _cam.setQuality(_netQ.getRecommendedQuality());

    // --- Periodic statistics ---
    uint32_t now = millis();
    if (now - lastStatsTime >= 10000) {  // Every 10 seconds
      if (frameCount > 0) {
        Serial.printf("[RTSP] Stats: %u frames, FPS=%u, quality=%d, heap=%u\n",
                      frameCount, _server.rtpFps, _cam.getQuality(), ESP.getFreeHeap());
      }
      frameCount = 0;
      idleCount = 0;
      lastStatsTime = now;
    }

    // --- Feed the watchdog ---
    _wdt.feed();

    // --- Frame-rate control ---
    if (frameInterval > 0) {
      vTaskDelayUntil(&lastWakeTime, frameInterval);
    } else {
      vTaskDelay(pdMS_TO_TICKS(1));
    }
  }
}

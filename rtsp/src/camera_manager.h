/**
 * @file camera_manager.h
 * @brief Camera manager: initialization, frame capture, software JPEG encoding
 */

#pragma once
#include "esp_camera.h"
#include "img_converters.h"
#include "config.h"

class CameraManager {
public:
  /// @brief Initialize the camera, detecting the sensor and whether it can produce JPEG
  /// @return true on success, false on failure
  bool begin();

  /// @brief Get one frame (JPEG or raw)
  /// @return camera_fb_t pointer; must be released with returnFrame()
  camera_fb_t* getFrame();

  /// @brief Release a frame buffer
  void returnFrame(camera_fb_t* fb);

  /// @brief Encode a raw frame to JPEG (software encoder)
  /// @param fb Raw frame buffer
  /// @param out Output JPEG data pointer (caller must free())
  /// @param outLen Output JPEG data length
  /// @return true on success
  bool encodeJpeg(camera_fb_t* fb, uint8_t** out, size_t* outLen);

  /// @brief Get the sensor handle
  sensor_t* getSensor();

  /// @brief Set the JPEG quality at runtime (0-63, lower is better)
  void setQuality(int quality);

  /// @brief Get the current JPEG quality
  int getQuality() const;

  /// @brief Get the current resolution
  void getResolution(int& width, int& height) const;

  /// @brief Whether the sensor encodes JPEG in hardware
  bool isJpegSupported() const;

  /// @brief Pixel format as a string
  const char* getPixelFormatStr() const;

private:
  int _quality = CAMERA_JPEG_QUALITY;
  int _width = 0;
  int _height = 0;
  bool _jpegSupported = false;        // Hardware JPEG
  pixformat_t _pixelFormat = PIXFORMAT_JPEG;

  /// @brief Fill in the pins and settings shared by every mode
  void setCommonConfig(camera_config_t& config);
};

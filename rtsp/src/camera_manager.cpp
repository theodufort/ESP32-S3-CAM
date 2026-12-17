/**
 * @file camera_manager.cpp
 * @brief Camera manager: initialization, frame capture, software JPEG encoding
 *
 * The Goouuu ESP32-S3-CAM ships with either an OV3660 (hardware JPEG) or a
 * GC2145 (no JPEG). begin() tries hardware JPEG first; the esp32-camera driver
 * rejects JPEG on sensors that cannot produce it, so a GC2145 fails that attempt
 * and is brought up again in RGB565/YUV422, with JPEG encoded in software.
 */

#include <Arduino.h>
#include "camera_manager.h"

void CameraManager::setCommonConfig(camera_config_t& config) {
  memset(&config, 0, sizeof(config));

  // Pins
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer   = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;

  // Capture settings
  config.jpeg_quality  = CAMERA_JPEG_QUALITY;
  config.fb_count      = CAMERA_FB_COUNT;
  config.grab_mode     = CAMERA_GRAB_WHEN_EMPTY;

  if (psramFound()) {
    config.fb_location = CAMERA_FB_IN_PSRAM;
  } else {
    config.fb_location = CAMERA_FB_IN_DRAM;
    config.fb_count    = 2;
  }
}

bool CameraManager::begin() {
  Serial.println("\n========== Camera init ==========");

  if (psramFound()) {
    Serial.printf("[Camera] PSRAM found (%d MB)\n", ESP.getPsramSize() / 1024 / 1024);
  } else {
    Serial.println("[Camera] No PSRAM found, using a reduced configuration");
  }

  camera_config_t config;

  // 1. Hardware JPEG (OV3660 and other JPEG-capable sensors)
  setCommonConfig(config);
  config.xclk_freq_hz = CAMERA_JPEG_XCLK_FREQ;
  config.frame_size   = CAMERA_JPEG_FRAME_SIZE;
  config.pixel_format = PIXFORMAT_JPEG;

  esp_err_t err = esp_camera_init(&config);
  if (err == ESP_OK) {
    _jpegSupported = true;
  } else {
    // 2. No hardware JPEG (GC2145): raw format chosen by CAMERA_PIXEL_FORMAT in config.h
    Serial.printf("[Camera] JPEG init failed (0x%x), retrying in raw mode for a GC2145...\n", err);
    _jpegSupported = false;
    setCommonConfig(config);
    config.xclk_freq_hz = CAMERA_XCLK_FREQ;
    config.frame_size   = CAMERA_FRAME_SIZE;
#if CAMERA_PIXEL_FORMAT == 1
    config.pixel_format = PIXFORMAT_YUV422;
#else
    config.pixel_format = PIXFORMAT_RGB565;
#endif

    // Try the preferred raw format, then fall back to the other one
    err = esp_camera_init(&config);
    if (err != ESP_OK) {
      Serial.printf("[Camera] Init failed (0x%x), trying the other pixel format...\n", err);
      config.pixel_format = (config.pixel_format == PIXFORMAT_YUV422)
                            ? PIXFORMAT_RGB565 : PIXFORMAT_YUV422;
      err = esp_camera_init(&config);
      if (err != ESP_OK) {
        Serial.printf("[Camera] Fallback also failed (0x%x), check the hardware connection\n", err);
        return false;
      }
    }
  }
  _pixelFormat = config.pixel_format;
  _quality = CAMERA_JPEG_QUALITY;

  // Record the resolution
  _width  = resolution[config.frame_size].width;
  _height = resolution[config.frame_size].height;

  sensor_t* s = esp_camera_sensor_get();
  Serial.println("[Camera] Camera initialized!");
  if (s) {
    Serial.printf("[Camera] Sensor PID: 0x%04X\n", s->id.PID);
    s->set_vflip(s, 1);  // Vertical flip (depends on how the camera is mounted)
    if (s->id.PID == OV3660_PID) {
      // The OV3660 starts out dark and oversaturated (same tweak as Espressif's CameraWebServer)
      s->set_brightness(s, 1);
      s->set_saturation(s, -2);
    }
  }
  Serial.printf("[Camera] Pixel format: %s, resolution: %dx%d\n",
                getPixelFormatStr(), _width, _height);
  Serial.printf("[Camera] JPEG: %s, quality: %d, frame buffers: %d\n",
                _jpegSupported ? "hardware" : "software",
                config.jpeg_quality, config.fb_count);

  return true;
}

camera_fb_t* CameraManager::getFrame() {
  return esp_camera_fb_get();
}

void CameraManager::returnFrame(camera_fb_t* fb) {
  esp_camera_fb_return(fb);
}

bool CameraManager::encodeJpeg(camera_fb_t* fb, uint8_t** out, size_t* outLen) {
  // frame2jpg() quality is 1-100 (higher is better, the opposite of hardware JPEG's 0-63)
  int swQuality = map(_quality, QUALITY_MIN, QUALITY_MAX,
                      SW_JPEG_QUALITY_MAX, SW_JPEG_QUALITY_MIN);

  // The GC2145 actually outputs 320x216 at QVGA; pad with black to 320x240
  if (fb->width == 320 && fb->height != 240) {
    const size_t bpp = 2;  // RGB565 and YUV422 are both 2 bytes per pixel
    const size_t targetLen = 320 * 240 * bpp;

    uint8_t* paddedBuf = (uint8_t*)malloc(targetLen);
    if (!paddedBuf) {
      return frame2jpg(fb, swQuality, out, outLen);
    }

    // RGB565 black = 0x0000; YUV422 black = Y:0 U:128 V:128
    memset(paddedBuf, 0, targetLen);
    if (fb->format == PIXFORMAT_YUV422) {
      memset(paddedBuf + 1, 128, targetLen / 2);
    }

    // Copy the original frame to the top
    size_t lineBytes = fb->width * bpp;
    for (size_t y = 0; y < fb->height; y++) {
      memcpy(paddedBuf + y * lineBytes, fb->buf + y * lineBytes, lineBytes);
    }

    camera_fb_t paddedFb = {
      .buf = paddedBuf, .len = targetLen,
      .width = 320, .height = 240,
      .format = fb->format, .timestamp = fb->timestamp
    };
    bool result = frame2jpg(&paddedFb, swQuality, out, outLen);
    free(paddedBuf);
    return result;
  }

  return frame2jpg(fb, swQuality, out, outLen);
}

sensor_t* CameraManager::getSensor() {
  return esp_camera_sensor_get();
}

void CameraManager::setQuality(int quality) {
  // Clamp to the valid range
  if (quality < QUALITY_MIN) quality = QUALITY_MIN;
  if (quality > QUALITY_MAX) quality = QUALITY_MAX;

  if (quality == _quality) return;

  // Hardware JPEG mode: set it on the sensor
  if (_jpegSupported) {
    sensor_t* s = esp_camera_sensor_get();
    if (s) {
      s->set_quality(s, quality);
    }
  }
  // Software JPEG mode: just store it for the encoder
  _quality = quality;
  Serial.printf("[Camera] Quality -> %d (%s)\n", quality,
                _jpegSupported ? "hardware" : "software");
}

int CameraManager::getQuality() const {
  return _quality;
}

void CameraManager::getResolution(int& width, int& height) const {
  width = _width;
  height = _height;
}

bool CameraManager::isJpegSupported() const {
  return _jpegSupported;
}

const char* CameraManager::getPixelFormatStr() const {
  switch (_pixelFormat) {
    case PIXFORMAT_JPEG:     return "JPEG";
    case PIXFORMAT_RGB565:   return "RGB565";
    case PIXFORMAT_YUV422:   return "YUV422";
    case PIXFORMAT_GRAYSCALE:return "GRAYSCALE";
    default:                 return "UNKNOWN";
  }
}

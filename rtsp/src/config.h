/**
 * @file config.h
 * @brief Global settings: pins, camera, network and watchdog parameters
 *
 * Every hardware and software parameter lives here; no other file needs editing to tune them.
 */

#pragma once

// ===========================
// Camera pins (Goouuu ESP32-S3-CAM)
// ===========================
#define PWDN_GPIO_NUM   -1
#define RESET_GPIO_NUM  -1
#define XCLK_GPIO_NUM   15
#define SIOD_GPIO_NUM   4
#define SIOC_GPIO_NUM   5

#define Y2_GPIO_NUM     11
#define Y3_GPIO_NUM     9
#define Y4_GPIO_NUM     8
#define Y5_GPIO_NUM     10
#define Y6_GPIO_NUM     12
#define Y7_GPIO_NUM     18
#define Y8_GPIO_NUM     17
#define Y9_GPIO_NUM     16

#define VSYNC_GPIO_NUM  6
#define HREF_GPIO_NUM   7
#define PCLK_GPIO_NUM   13

// ===========================
// NeoPixel LED
// ===========================
#define PIN_PIXS         48   // GPIO48
#define PIX_NUM          1
#define LED_BRIGHTNESS   80    // 0-255

// ===========================
// Wi-Fi provisioning
// ===========================
#define WIFI_AP_BASE        "Goouuu-Cam"
#define WIFI_PORTAL_TIMEOUT 180   // Setup AP timeout (seconds)
#define WIFI_RECONNECT_TIMEOUT 30 // Reboot after this long disconnected (seconds)
#define WIFI_MONITOR_INTERVAL 5   // Disconnect check interval (seconds)

// ===========================
// Camera parameters
// ===========================
// The camera is first tried in hardware JPEG mode (OV3660 and other JPEG sensors).
// Sensors without JPEG (GC2145) fall back to a raw format encoded to JPEG in software.

// Hardware JPEG mode
#define CAMERA_JPEG_FRAME_SIZE  FRAMESIZE_VGA   // 640x480
#define CAMERA_JPEG_XCLK_FREQ   20000000        // 20 MHz

// Software JPEG mode (GC2145)
// Raw pixel format: 0 = RGB565 (default), 1 = YUV422 (encodes ~40% faster)
// YUV422 needs no color-space conversion, but some players may need extra handling
#define CAMERA_PIXEL_FORMAT  0

// Resolution (QVGA recommended for software JPEG; hardware JPEG can go higher)
// Options: FRAMESIZE_QVGA(320x240) FRAMESIZE_VGA(640x480) FRAMESIZE_SVGA(800x600)
//          FRAMESIZE_HD(1280x720)  FRAMESIZE_UXGA(1600x1200)
#define CAMERA_FRAME_SIZE    FRAMESIZE_QVGA

// XCLK frequency (the GC2145 is stable at 14 MHz; 16 MHz can corrupt the image)
#define CAMERA_XCLK_FREQ     14000000

#define CAMERA_JPEG_QUALITY  8     // 0-63, lower is better
#define CAMERA_FB_COUNT      3     // Frame buffers (more = more capture/encode overlap)

// Software JPEG quality mapping (1-100, higher is better but slower)
// 25-35 is recommended for live QVGA; higher values badly hurt the frame rate
#define SW_JPEG_QUALITY_MAX  30    // Software quality at the best signal
#define SW_JPEG_QUALITY_MIN  15    // Software quality at the worst signal

// ===========================
// Streaming parameters
// ===========================
#define TARGET_FPS           0     // Target frame rate, 0 = unlimited
#define RTSP_MAX_CLIENTS     5
#define VIDEO_TASK_STACK     8192
#define VIDEO_TASK_PRIORITY  9
#define IDLE_DELAY_MS        100   // Delay when no client is connected (saves CPU)

// ===========================
// Watchdog
// ===========================
#define WDT_TIMEOUT_SEC      10    // Watchdog timeout (seconds)

// ===========================
// Adaptive bitrate
// ===========================
#define ADAPTIVE_QUALITY_INTERVAL_MS  5000  // Quality check interval (ms)
#define QUALITY_MIN          8     // JPEG quality on the best network (high quality)
#define QUALITY_MAX          31    // JPEG quality on the worst network (low quality)
#define QUALITY_STEP         2     // Step per adjustment

// RSSI thresholds (dBm)
#define RSSI_EXCELLENT      -55
#define RSSI_GOOD           -65
#define RSSI_FAIR           -75
// Below RSSI_FAIR counts as poor

// FPS alarm level (below this the network is considered congested)
#define FPS_LOW_THRESHOLD   5

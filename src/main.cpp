/**
 * @file main.cpp
 * @brief ESP32-S3 camera web server entry point
 *
 * Responsibilities:
 * 1. Initialize the NeoPixel RGB LED for status indication
 * 2. Initialize the GC2145 camera (RGB565, QVGA)
 * 3. Provision Wi-Fi through WiFiManager
 * 4. Start the camera web server
 * 5. Register the mDNS service (reachable as esp32cam.local)
 *
 * LED status:
 * - Red: Wi-Fi provisioning / error
 * - Green: Wi-Fi connected
 * - Off: running normally
 */

#include <Adafruit_NeoPixel.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <string.h>
#include <stdlib.h>
#include <ESPmDNS.h>

#include "camera_pins.h"
#include "esp_camera.h"
#include "camera_httpd.h"  // gc2145_patch_sensor()

// ── Hardware constants ───────────────────────────────────────────────────────

#define PIN_PIXS 48   // NeoPixel LED data pin (ESP32-S3 on-board RGB LED)
#define PIX_NUM 1     // Number of LEDs (single RGB LED)

// ── Global objects ───────────────────────────────────────────────────────────

Adafruit_NeoPixel pixels(PIX_NUM, PIN_PIXS, NEO_GRB + NEO_KHZ800);  // RGB LED driver
WiFiManager wm;                                                       // Wi-Fi provisioning manager

// ── External function declarations ───────────────────────────────────────────

void startCameraServer();  // Start the camera web server (defined in httpd_server.cpp)

// ── LED helpers ──────────────────────────────────────────────────────────────

/**
 * @brief Set the RGB LED color
 * @param c Color value (RGB, e.g. 0xFF0000 for red)
 */
static void showPixelColor(uint32_t c) {
  pixels.setPixelColor(0, c);
  pixels.show();
}

// ── Wi-Fi provisioning ───────────────────────────────────────────────────────

/**
 * @brief Run the Wi-Fi provisioning flow
 *
 * Uses WiFiManager:
 * 1. LED turns red while in provisioning mode
 * 2. Opens the configuration portal (180 s timeout)
 * 3. LED turns green once connected
 * 4. Reboots the device if nothing is configured before the timeout
 */
static void startWifiConfig() {
  showPixelColor(0xFF0000);  // Red: entering Wi-Fi provisioning mode
  wm.setConfigPortalTimeout(180);  // Portal timeout: 180 seconds
  wm.setConfigPortalTimeoutCallback([]() { ESP.restart(); });  // Reboot on timeout
  auto res = wm.autoConnect("ESP32-CAM");  // Try the saved network first; custom AP name
  if (!res) {
    ESP.restart();  // Reboot if the connection failed
  }
  showPixelColor(0x00FF00);  // Green: Wi-Fi connected
  Serial.println(WiFi.localIP().toString().c_str());  // Print the IP address
}

// ── Camera initialization ────────────────────────────────────────────────────

/**
 * @brief Initialize the GC2145 camera
 *
 * Camera settings:
 * - Pixel format: RGB565 (the GC2145 has no hardware JPEG)
 * - Resolution: QVGA (320x240)
 * - Clock: 14 MHz (stable operating frequency for the GC2145)
 * - Frame buffers: 2 (in PSRAM)
 * - Grab mode: CAMERA_GRAB_LATEST (always take the newest frame)
 */
static void initCamera() {
  camera_config_t config;
  // LEDC channel configuration (generates the camera clock)
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;

  // Camera data pins (8-bit parallel bus)
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;

  // Camera control pins
  config.pin_xclk = XCLK_GPIO_NUM;    // External clock
  config.pin_pclk = PCLK_GPIO_NUM;    // Pixel clock
  config.pin_vsync = VSYNC_GPIO_NUM;  // Vertical sync
  config.pin_href = HREF_GPIO_NUM;    // Horizontal reference
  config.pin_sccb_sda = SIOD_GPIO_NUM;  // SCCB data line
  config.pin_sccb_scl = SIOC_GPIO_NUM;  // SCCB clock line
  config.pin_pwdn = PWDN_GPIO_NUM;    // Power control
  config.pin_reset = RESET_GPIO_NUM;  // Reset control

  // Camera feature settings
  config.xclk_freq_hz = 14000000;      // External clock: 14 MHz (stable for the GC2145)
  config.frame_size = FRAMESIZE_QVGA;  // Resolution: QVGA (320x240)
  config.pixel_format = PIXFORMAT_RGB565;  // Pixel format: RGB565 (no hardware JPEG on the GC2145)
  config.grab_mode = CAMERA_GRAB_LATEST;   // Grab mode: newest frame
  config.fb_location = CAMERA_FB_IN_PSRAM; // Frame buffer location: PSRAM
  config.jpeg_quality = 12;                // JPEG quality (only used for the JPEG format)
  config.fb_count = 2;                     // Number of frame buffers: 2

  // Initialize the camera
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("Camera init failed, error code: 0x%x\n", err);
    showPixelColor(0xFF0000);  // Red: init error
    delay(1000);  // Let the serial output flush
    ESP.restart();  // Reboot (same behavior as the demo project)
  }

  // Apply the GC2145 register-level patch (replaces the driver's set_dummy functions)
  // Must run after esp_camera_init() and before any other sensor operation
  gc2145_patch_sensor();

  // Get the sensor and apply hardware defaults
  sensor_t* s = esp_camera_sensor_get();
  if (s) {
    s->set_vflip(s, 1);       // Vertical flip (depends on how the camera is mounted)
    // Brightness and saturation default to 0; ws_load_saved_settings() loads the user's values from NVS
  } else {
    Serial.println("Failed to get the camera sensor");
  }
}

// ── LED initialization ───────────────────────────────────────────────────────

/**
 * @brief Initialize the NeoPixel RGB LED
 *
 * Starts the LED, sets the default brightness, then turns it off.
 */
static void initPixels() {
  pixels.begin();           // Start the LED
  pixels.setBrightness(8);  // Brightness (0-255)
  showPixelColor(0x0);      // Turn the LED off
}

// ── Program entry points ─────────────────────────────────────────────────────

/**
 * @brief Arduino setup (runs once at boot)
 *
 * Init sequence:
 * 1. Serial (115200 baud)
 * 2. RGB LED
 * 3. Camera
 * 4. Wi-Fi provisioning
 * 5. Camera web server
 * 6. mDNS (esp32cam.local)
 */
void setup() {
  Serial.begin(115200);  // Serial port
  initPixels();          // RGB LED
  initCamera();          // Camera
  startWifiConfig();     // Wi-Fi provisioning
  startCameraServer();   // Web server (also registers mDNS)

  Serial.print("Camera ready! Open 'http://");
  Serial.print(WiFi.localIP());
  Serial.println("' or 'http://esp32cam.local' to connect");
}

/**
 * @brief Arduino loop (main loop)
 *
 * Does nothing; the HTTP servers handle everything.
 * The delay keeps the watchdog happy.
 */
void loop() { delay(10000); }

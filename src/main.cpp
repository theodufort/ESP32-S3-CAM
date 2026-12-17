/**
 * @file main.cpp
 * @brief ESP32-S3 camera web server entry point
 *
 * Responsibilities:
 * 1. Initialize the NeoPixel RGB LED for status indication
 * 2. Initialize the camera (OV3660 in JPEG mode, or GC2145 in RGB565)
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
 * @brief Initialize the camera (OV3660 or GC2145)
 *
 * camera_setup() (camera_setup.cpp) picks the mode from the sensor:
 * - OV3660: hardware JPEG, VGA (640x480), 20 MHz clock
 * - GC2145: RGB565 + software JPEG, QVGA (320x240), 14 MHz clock
 * Both use 2 frame buffers in PSRAM and always grab the newest frame.
 */
static void initCamera() {
  esp_err_t err = camera_setup();
  if (err != ESP_OK) {
    Serial.printf("Camera init failed, error code: 0x%x\n", err);
    showPixelColor(0xFF0000);  // Red: init error
    delay(1000);  // Let the serial output flush
    ESP.restart();  // Reboot (same behavior as the demo project)
  }

  // Apply the GC2145 register-level patch (replaces the driver's set_dummy functions)
  // Does nothing on other sensors. Must run before any other sensor operation
  gc2145_patch_sensor();

  // Get the sensor and apply hardware defaults
  sensor_t* s = esp_camera_sensor_get();
  if (s) {
    s->set_vflip(s, 1);       // Vertical flip (depends on how the camera is mounted)
    if (s->id.PID == OV3660_PID) {
      // The OV3660 starts out dark and oversaturated (same tweak as Espressif's CameraWebServer)
      s->set_brightness(s, 1);
      s->set_saturation(s, -2);
    }
    // ws_load_saved_settings() then applies any values the user saved in NVS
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

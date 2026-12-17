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
 * - Amber: Wi-Fi link lost, reconnecting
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
// Strongest access point with the saved network name, found by scanSavedNetwork()
static uint8_t best_bssid[6];
static int best_channel = 0;  // 0 = not found

/**
 * @brief Scan for the saved network, log every access point with its name, and
 *        remember the strongest one
 *
 * A weak or missing signal is the usual reason the board fails to join or
 * drops off, so print what the radio actually sees (RSSI, channel).
 */
static void scanSavedNetwork() {
  WiFi.mode(WIFI_STA);
  best_channel = 0;
  String ssid = wm.getWiFiSSID();
  if (ssid.length() == 0) return;  // Nothing saved yet: the portal will open
  int n = WiFi.scanNetworks();
  int best = -1;
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) != ssid) continue;
    // A mesh or extender shows up as several access points with the same name
    Serial.printf("Wi-Fi scan: AP %s at %d dBm on channel %d\n",
                  WiFi.BSSIDstr(i).c_str(), WiFi.RSSI(i), WiFi.channel(i));
    if (best < 0 || WiFi.RSSI(i) > WiFi.RSSI(best)) best = i;
  }
  if (best >= 0) {
    Serial.printf("Wi-Fi scan: '%s' at %d dBm on channel %d (%d networks visible)\n",
                  ssid.c_str(), WiFi.RSSI(best), WiFi.channel(best), n);
    memcpy(best_bssid, WiFi.BSSID(best), 6);
    best_channel = WiFi.channel(best);
  } else {
    Serial.printf("Wi-Fi scan: saved network '%s' NOT visible (%d other networks)\n", ssid.c_str(), n);
  }
  WiFi.scanDelete();
}

/**
 * @brief Log Wi-Fi drops and reconnects with the reason code
 *
 * Common reasons: NO_AP_FOUND (out of range / AP off), BEACON_TIMEOUT (signal
 * lost), 4WAY_HANDSHAKE_TIMEOUT or AUTH_FAIL (weak signal or wrong password).
 */
static void onWifiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  switch (event) {
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED: {
      wifi_err_reason_t reason = (wifi_err_reason_t)info.wifi_sta_disconnected.reason;
      Serial.printf("Wi-Fi disconnected: reason %d (%s), last RSSI %d dBm\n",
                    reason, WiFi.disconnectReasonName(reason), info.wifi_sta_disconnected.rssi);
      break;
    }
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      Serial.printf("Wi-Fi connected: IP %s, AP %s, RSSI %d dBm, channel %d\n",
                    WiFi.localIP().toString().c_str(), WiFi.BSSIDstr().c_str(), WiFi.RSSI(), WiFi.channel());
      break;
    default:
      break;
  }
}

static void startWifiConfig() {
  showPixelColor(0xFF0000);  // Red: entering Wi-Fi provisioning mode
  scanSavedNetwork();
  // Lower TX power: at full power (~20 dBm) this board often fails to join when it
  // sits close to the router (no reply, AUTH_FAIL), then falls back to the setup
  // portal. 15 dBm joins reliably and is plenty indoors.
  WiFi.setTxPower(WIFI_POWER_15dBm);
  // Scan every channel and join the strongest access point with the saved name.
  // The default fast scan joins the first one it finds, which with a mesh or an
  // extender can be a distant node (-60 dBm instead of -20), cutting throughput.
  WiFi.onEvent(onWifiEvent);
  // Join the strongest access point with the saved name, by its address. Without
  // this the driver picks one itself, and with a mesh or an extender that can be
  // a distant node (-65 dBm instead of -20), which cuts the stream rate by 3x.
  bool connected = false;
  if (best_channel) {
    for (int attempt = 1; attempt <= 3 && !connected; attempt++) {
      WiFi.begin(wm.getWiFiSSID().c_str(), wm.getWiFiPass().c_str(), best_channel, best_bssid);
      connected = WiFi.waitForConnectResult(10000) == WL_CONNECTED;
      if (!connected) {
        Serial.printf("Wi-Fi: attempt %d to join the strongest AP failed\n", attempt);
        WiFi.disconnect();
        delay(500);
      }
    }
  }
  // Several short attempts instead of one 60 s wait before opening the portal
  wm.setConnectTimeout(15);
  wm.setConnectRetries(4);
  wm.setConfigPortalTimeout(180);  // Portal timeout: 180 seconds
  wm.setConfigPortalTimeoutCallback([]() { ESP.restart(); });  // Reboot on timeout
  // Otherwise let WiFiManager try (any AP with the saved name), then open the portal
  bool res = connected || wm.autoConnect("ESP32-CAM");  // Custom AP name for the portal
  if (!res) {
    ESP.restart();  // Reboot if the connection failed
  }
  // No modem power saving: it delays/drops packets and makes streaming unstable
  // (Espressif's CameraWebServer example does the same)
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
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
 * The HTTP servers do the real work. The loop watches the Wi-Fi link:
 * - LED amber while disconnected, green again once reconnected
 * - Signal strength logged once a minute, to spot a weak link
 * - Reboot after 10 minutes offline (auto-reconnect normally recovers sooner)
 */
void loop() {
  static uint32_t lastRssiLog = 0;
  static uint32_t offlineSince = 0;
  static bool wasConnected = true;
  const uint32_t now = millis();
  const bool connected = WiFi.status() == WL_CONNECTED;

  if (connected != wasConnected) {
    showPixelColor(connected ? 0x00FF00 : 0xFF8000);  // Green: online, amber: offline
    offlineSince = connected ? 0 : now;
    wasConnected = connected;
  }
  if (connected && now - lastRssiLog >= 60000) {
    Serial.printf("Wi-Fi RSSI %d dBm\n", WiFi.RSSI());
    lastRssiLog = now;
  }
  if (!connected && offlineSince && now - offlineSince >= 10UL * 60 * 1000) {
    Serial.println("Wi-Fi offline for 10 minutes, rebooting");
    delay(100);
    ESP.restart();
  }
  delay(1000);
}

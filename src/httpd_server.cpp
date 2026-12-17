/**
 * @file httpd_server.cpp
 * @brief HTTP server start-up and route registration
 *
 * Responsibilities:
 * 1. Serve the index page (index.html)
 * 2. Device reboot endpoint
 * 3. Wi-Fi info endpoint
 * 4. Initialize the frame-rate filter
 * 5. Start the control server on port 80 and register all routes
 * 6. Start the streaming server on port 81
 * 7. Register the WebSocket endpoint and start the periodic status push
 */

#include "camera_httpd.h"
#include "esp_log.h"
#include <WiFi.h>
#include <ESPmDNS.h>

static const char *TAG = "httpd_server";

// ── Index handler ────────────────────────────────────────────────────────────

/**
 * @brief Index page handler
 *
 * Returns the index.html file embedded in the firmware
 * (via PlatformIO's board_build.embed_files).
 *
 * @param req HTTP request handle
 * @return ESP_OK on success
 */
esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    size_t html_len = index_html_end - index_html_start;
    ESP_LOGI(TAG, "Serving index page (%u bytes)", html_len);
    return httpd_resp_send(req, (const char *)index_html_start, html_len);
}

// ── Reboot handler ───────────────────────────────────────────────────────────

/**
 * @brief Device reboot handler
 *
 * Waits 500 ms after the request, then reboots the device.
 * Used for remote reboot.
 *
 * @param req HTTP request handle
 * @return ESP_OK (never actually returns, the device reboots)
 */
static esp_err_t restart_handler(httpd_req_t *req)
{
    ESP_LOGW(TAG, "Reboot requested");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_send(req, NULL, 0);
    delay(500);  // Let the response go out
    ESP.restart();
    return ESP_OK;  // Never reached
}

// ── Wi-Fi info handler ───────────────────────────────────────────────────────

/**
 * @brief Wi-Fi info handler
 *
 * Returns the current Wi-Fi connection as JSON:
 * - ssid: network name
 * - ip: device IP address
 * - rssi: signal strength (dBm)
 * - quality: signal quality (0-100)
 * - mac: device MAC address
 *
 * @param req HTTP request handle
 * @return ESP_OK on success
 */
static esp_err_t wifi_handler(httpd_req_t *req)
{
    static char json[256];
    int rssi = WiFi.RSSI();
    // Signal quality as a percentage
    int quality = (rssi <= -100) ? 0 : (rssi >= -50) ? 100 : 2 * (rssi + 100);
    snprintf(json, sizeof(json),
             "{\"ssid\":\"%s\",\"ip\":\"%s\",\"rssi\":%d,\"quality\":%d,\"mac\":\"%s\"}",
             WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(),
             rssi, quality, WiFi.macAddress().c_str());
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, json, strlen(json));
}

// ── Server start-up ──────────────────────────────────────────────────────────

/**
 * @brief Start the camera web server
 *
 * Starts two HTTP servers:
 * 1. Control server (port 80): web page, API, WebSocket
 * 2. Streaming server (port 81): MJPEG stream
 *
 * Routes:
 * - / : index page
 * - /control : set a camera parameter
 * - /status : camera status
 * - /capture : JPEG capture (port 81)
 * - /xclk : external clock frequency
 * - /reg : register write
 * - /greg : register read
 * - /pll : PLL configuration
 * - /resolution : window configuration
 * - /restart : reboot
 * - /wifi : Wi-Fi info
 * - /fps : live stream frame rate
 * - /ws : WebSocket
 * - /stream : MJPEG stream (port 81)
 */
void startCameraServer() {
    Serial.println("Starting camera web server...");
    // Initialize the frame-rate filter (20 samples)
    ra_filter_init(&ra_filter, 20);

    // ── Control server (port 80) ────────────────────────────────────────────
    // Handles only lightweight requests (page, API, WebSocket), never camera frames

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 16;       // Max number of handlers
    config.stack_size = 8192;           // 8 KB stack
    config.max_open_sockets = 7;        // Max concurrent connections
    config.backlog_conn = 8;            // Connection backlog
    config.lru_purge_enable = true;     // Drop the oldest connection when full

    // Route table (control server: lightweight requests)
    static const httpd_uri_t uris[] = {
        { .uri = "/",          .method = HTTP_GET, .handler = index_handler,   .user_ctx = NULL },
        { .uri = "/control",   .method = HTTP_GET, .handler = cmd_handler,     .user_ctx = NULL },
        { .uri = "/status",    .method = HTTP_GET, .handler = status_handler,  .user_ctx = NULL },
        { .uri = "/xclk",      .method = HTTP_GET, .handler = xclk_handler,    .user_ctx = NULL },
        { .uri = "/reg",       .method = HTTP_GET, .handler = reg_handler,     .user_ctx = NULL },
        { .uri = "/greg",      .method = HTTP_GET, .handler = greg_handler,    .user_ctx = NULL },
        { .uri = "/pll",       .method = HTTP_GET, .handler = pll_handler,     .user_ctx = NULL },
        { .uri = "/resolution",.method = HTTP_GET, .handler = win_handler,     .user_ctx = NULL },
        { .uri = "/restart",   .method = HTTP_GET, .handler = restart_handler, .user_ctx = NULL },
        { .uri = "/wifi",      .method = HTTP_GET, .handler = wifi_handler,    .user_ctx = NULL },
        { .uri = "/fps",       .method = HTTP_GET, .handler = fps_handler,     .user_ctx = NULL },
    };

    // WebSocket endpoint
    static const httpd_uri_t ws_uri = {
        .uri = "/ws",
        .method = HTTP_GET,
        .handler = ws_handler,
        .user_ctx = NULL,
        .is_websocket = true  // Mark as a WebSocket endpoint
    };

    ESP_LOGI(TAG, "Starting web server, port: %d, ctrl_port: %d", config.server_port, config.ctrl_port);
    esp_err_t ret = httpd_start(&camera_httpd, &config);
    if (ret == ESP_OK) {
        // Register all HTTP routes
        for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
            httpd_register_uri_handler(camera_httpd, &uris[i]);
        }
        // Register the WebSocket handler
        httpd_register_uri_handler(camera_httpd, &ws_uri);
        ESP_LOGI(TAG, "WebSocket endpoint registered: /ws");

        // Start the periodic status push to WebSocket clients
        ws_start_status_push(camera_httpd);
    } else {
        ESP_LOGE(TAG, "Failed to start the control server: %d", ret);
    }

    // ── Streaming server (port 81) ──────────────────────────────────────────
    // Handles every request that touches camera frames (may block)
    // A separate server keeps capture/stream from blocking the control panel
    start_stream_server();

    // Load camera settings saved in NVS (must run after start_stream_server,
    // because framesize/pixformat changes trigger reinit_camera, which rebuilds the streaming server)
    ws_load_saved_settings();

    // Register the mDNS host name so esp32cam.local works
    // Uses the Arduino MDNS API (handles ESP32-S3 internal init correctly), with retries
    for (int i = 0; i < 5; i++) {
        if (MDNS.begin("esp32cam")) {
            MDNS.addService("http", "tcp", 80);
            ESP_LOGI(TAG, "mDNS registered: esp32cam.local (attempt %d/5)", i + 1);
            break;
        }
        ESP_LOGW(TAG, "mDNS registration failed (attempt %d/5), retrying...", i + 1);
        delay(500);
    }
}

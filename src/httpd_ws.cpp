/**
 * @file httpd_ws.cpp
 * @brief WebSocket two-way communication
 * 
 * Full WebSocket support:
 * 1. Client connection tracking (up to 4 concurrent clients)
 * 2. Message protocol parsing (4 commands)
 * 3. Text frames to one client, and broadcast to all clients
 * 4. Periodic status push (latest status every 10 seconds)
 * 
 * WebSocket message protocol:
 * - client -> server: {"cmd":"set","var":"brightness","val":1}
 * - client -> server: {"cmd":"get_status"}
 * - client -> server: {"cmd":"get_wifi"}
 * - client -> server: {"cmd":"restart"}
 * - server -> client: {"type":"status","data":{...}}
 * - server -> client: {"type":"wifi",...}
 * - server -> client: {"type":"ack","var":"brightness","val":1,"ok":true}
 * - server -> client: {"type":"update","status":{...},"wifi":{...}}
 */

#include "camera_httpd.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <WiFi.h>
#include "freertos/portmacro.h"
#include <Preferences.h>

static const char *TAG = "httpd_ws";

// ── Settings storage ────────────────────────────────────────────────────────
static Preferences preferences;  // Saves settings to NVS

// ── Client connection tracking ──────────────────────────────────────────────

#define WS_MAX_CLIENTS 4  // Max concurrent clients

static int ws_fds[WS_MAX_CLIENTS];  // Client file descriptors
static int ws_count = 0;            // Number of connected clients
static portMUX_TYPE ws_mux = portMUX_INITIALIZER_UNLOCKED;  // Spinlock guarding concurrent access

/**
 * @brief Add a WebSocket client
 * @param fd Client file descriptor
 */
static void ws_add_client(int fd)
{
    portENTER_CRITICAL(&ws_mux);
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (ws_fds[i] == -1) {
            ws_fds[i] = fd;
            ws_count++;
            ESP_LOGI(TAG, "Client connected (fd=%d, total=%d)", fd, ws_count);
            portEXIT_CRITICAL(&ws_mux);
            return;
        }
    }
    portEXIT_CRITICAL(&ws_mux);
    ESP_LOGW(TAG, "Client table full, rejecting fd=%d", fd);
}

/**
 * @brief Remove a WebSocket client
 * @param fd Client file descriptor
 */
static void ws_remove_client(int fd)
{
    portENTER_CRITICAL(&ws_mux);
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (ws_fds[i] == fd) {
            ws_fds[i] = -1;
            ws_count--;
            ESP_LOGI(TAG, "Client disconnected (fd=%d, total=%d)", fd, ws_count);
            portEXIT_CRITICAL(&ws_mux);
            return;
        }
    }
    portEXIT_CRITICAL(&ws_mux);
}

// ── Helper: send a text frame ───────────────────────────────────────────────

/**
 * @brief Send a text frame to one client
 * @param req HTTP request handle
 * @param text Text content
 * @return ESP_OK on success, ESP_FAIL on failure
 */
static esp_err_t ws_send_text(httpd_req_t *req, const char *text)
{
    httpd_ws_frame_t ws_pkt;
    memset(&ws_pkt, 0, sizeof(ws_pkt));
    ws_pkt.payload = (uint8_t *)text;
    ws_pkt.len = strlen(text);
    ws_pkt.type = HTTPD_WS_TYPE_TEXT;
    return httpd_ws_send_frame(req, &ws_pkt);
}

// ── Helper: broadcast a text frame ──────────────────────────────────────────

/**
 * @brief Broadcast a text frame to every connected client
 * 
 * Sends asynchronously to avoid blocking.
 * Clients that fail to receive are removed automatically.
 * 
 * @param hd HTTP server handle
 * @param text Text content
 */
static void ws_broadcast_text(httpd_handle_t hd, const char *text)
{
    // Build the WebSocket frame
    httpd_ws_frame_t ws_pkt;
    memset(&ws_pkt, 0, sizeof(ws_pkt));
    ws_pkt.payload = (uint8_t *)text;
    ws_pkt.len = strlen(text);
    ws_pkt.type = HTTPD_WS_TYPE_TEXT;

    // Copy the client list so the lock isn't held for long
    int fds_copy[WS_MAX_CLIENTS];
    int count_copy = 0;

    portENTER_CRITICAL(&ws_mux);
    if (ws_count == 0) {
        portEXIT_CRITICAL(&ws_mux);
        return;
    }
    for (int i = 0; i < WS_MAX_CLIENTS; i++) {
        if (ws_fds[i] != -1) {
            fds_copy[count_copy++] = ws_fds[i];
        }
    }
    portEXIT_CRITICAL(&ws_mux);

    // Send to every client
    for (int i = 0; i < count_copy; i++) {
        esp_err_t ret = httpd_ws_send_frame_async(hd, fds_copy[i], &ws_pkt);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "Send to fd=%d failed: %d, removing client", fds_copy[i], ret);
            // Remove the failed client from the table
            portENTER_CRITICAL(&ws_mux);
            for (int j = 0; j < WS_MAX_CLIENTS; j++) {
                if (ws_fds[j] == fds_copy[i]) {
                    ws_fds[j] = -1;
                    ws_count--;
                    break;
                }
            }
            portEXIT_CRITICAL(&ws_mux);
        }
    }
}

// ── Helper: build the Wi-Fi JSON ────────────────────────────────────────────

/**
 * @brief Build the Wi-Fi info JSON string
 * 
 * Fields:
 * - ssid: network name
 * - ip: device IP address
 * - rssi: signal strength (dBm)
 * - quality: signal quality (0-100)
 * - mac: device MAC address
 * 
 * @param buf Output buffer
 * @param max_len Maximum buffer length
 * @return JSON string length
 */
static int build_wifi_json(char *buf, size_t max_len)
{
    int rssi = WiFi.RSSI();
    // Signal quality as a percentage
    int quality = (rssi <= -100) ? 0 : (rssi >= -50) ? 100 : 2 * (rssi + 100);
    return snprintf(buf, max_len,
                    "\"ssid\":\"%s\",\"ip\":\"%s\",\"rssi\":%d,\"quality\":%d,\"mac\":\"%s\"",
                    WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(),
                    rssi, quality, WiFi.macAddress().c_str());
}

// ── Command dispatcher ──────────────────────────────────────────────────────

/**
 * @brief Handle a WebSocket message
 * 
 * Parses the client's JSON message and acts on its command.
 * Supported commands:
 * - set: set a camera parameter
 * - get_status: get the camera status
 * - get_wifi: get Wi-Fi info
 * - restart: reboot the device
 * 
 * @param req HTTP request handle
 * @param msg JSON message string
 */
static void ws_handle_message(httpd_req_t *req, const char *msg)
{
    ESP_LOGI(TAG, "Message received: %s", msg);

    // Find the cmd field
    const char *cmd_ptr = strstr(msg, "\"cmd\"");
    if (!cmd_ptr) {
        ESP_LOGW(TAG, "No cmd field found");
        return;
    }

    // ── set: set a camera parameter ──────────────────────────────────
    if (strstr(cmd_ptr, "\"set\"")) {
        const char *var_ptr = strstr(msg, "\"var\"");
        const char *val_ptr = strstr(msg, "\"val\"");
        if (!var_ptr || !val_ptr) {
            ESP_LOGW(TAG, "No var or val field found");
            return;
        }

        // Extract the parameter name
        char var_name[32] = {0};
        int val = 0;

        // Parse var: the string value after "var":
        const char *colon = strchr(var_ptr, ':');
        if (colon) {
            colon++;  // Skip the colon
            while (*colon == ' ') colon++;  // Skip spaces
            if (*colon == '"') {
                colon++;  // Skip the opening quote
                const char *end_quote = strchr(colon, '"');
                if (end_quote && (end_quote - colon) < (int)sizeof(var_name)) {
                    strncpy(var_name, colon, end_quote - colon);
                    var_name[end_quote - colon] = '\0';
                }
            }
        }

        // Parse val: the number after "val":
        const char *n_start = strchr(val_ptr, ':');
        if (n_start) {
            n_start++;  // Skip the colon
            while (*n_start == ' ') n_start++;  // Skip spaces
            val = atoi(n_start);
        }

        if (var_name[0]) {
            ESP_LOGI(TAG, "Parsed: var=%s, val=%d", var_name, val);
            
            // Read the sensor's current values (debug)
            sensor_t *s = esp_camera_sensor_get();
            if (s) {
                ESP_LOGI(TAG, "Before: brightness=%d, contrast=%d, saturation=%d",
                         s->status.brightness, s->status.contrast, s->status.saturation);
            }
            
            // Apply the setting
            int res = apply_sensor_setting(var_name, val);
            ESP_LOGI(TAG, "Result: %s = %d -> res=%d", var_name, val, res);

            // A re-init (framesize, pixformat, profile) frees the old sensor struct
            s = esp_camera_sensor_get();

            // Save to NVS only on success (so failed settings aren't persisted)
            if (res >= 0) {
                preferences.begin("camera", false);
                if (strcmp(var_name, "profile") == 0 && s) {
                    // Save what the profile set, so the next boot comes back to it
                    preferences.putInt("framesize", s->status.framesize);
                    preferences.putInt("pixformat", s->pixformat);
                    preferences.putInt("quality", s->status.quality);
                } else {
                    preferences.putInt(var_name, val);
                }
                preferences.end();
                ESP_LOGI(TAG, "Setting saved to NVS: %s = %d", var_name, val);
            } else {
                ESP_LOGW(TAG, "Setting failed, not saved to NVS: %s = %d", var_name, val);
            }

            // Read the sensor's values after the change (debug)
            if (s) {
                ESP_LOGI(TAG, "After: brightness=%d, contrast=%d, saturation=%d",
                         s->status.brightness, s->status.contrast, s->status.saturation);
            }

            // Send the acknowledgement
            char ack[96];
            snprintf(ack, sizeof(ack), "{\"type\":\"ack\",\"var\":\"%s\",\"val\":%d,\"ok\":%s}",
                     var_name, val, res >= 0 ? "true" : "false");
            ws_send_text(req, ack);
            ESP_LOGI(TAG, "Sent ack: %s", ack);
        } else {
            ESP_LOGW(TAG, "Could not parse the parameter name");
        }
    }
    // ── get_status: get the camera status ─────────────────────────────
    else if (strstr(cmd_ptr, "\"get_status\"")) {
        char *buf = (char *)malloc(1536);
        if (!buf) return;
        int len = build_status_json(buf, 1536);
        if (len > 0) {
            // Build the status response
            char *ws_msg = (char *)malloc(1600);
            if (ws_msg) {
                snprintf(ws_msg, 1600, "{\"type\":\"status\",\"data\":{%.*s}}", len - 2, buf + 1);
                ws_send_text(req, ws_msg);
                free(ws_msg);
            }
        }
        free(buf);
    }
    // ── get_wifi: get Wi-Fi info ──────────────────────────────────────
    else if (strstr(cmd_ptr, "\"get_wifi\"")) {
        char *wifi_buf = (char *)malloc(256);
        if (!wifi_buf) return;
        int wlen = build_wifi_json(wifi_buf, 256);
        if (wlen > 0) {
            // Build the Wi-Fi response
            char *ws_msg = (char *)malloc(512);
            if (ws_msg) {
                snprintf(ws_msg, 512, "{\"type\":\"wifi\",%.*s}", wlen, wifi_buf);
                ws_send_text(req, ws_msg);
                free(ws_msg);
            }
        }
        free(wifi_buf);
    }
    // ── get_system: get system info ───────────────────────────────────
    else if (strstr(cmd_ptr, "\"get_system\"")) {
        char *sys_buf = (char *)malloc(512);
        if (!sys_buf) return;

        // Gather system info
        uint32_t free_heap = ESP.getFreeHeap();
        uint32_t total_heap = ESP.getHeapSize();
        uint32_t free_psram = ESP.getFreePsram();
        uint32_t total_psram = ESP.getPsramSize();
        uint32_t sketch_used = ESP.getSketchSize();
        uint32_t sketch_free = ESP.getFreeSketchSpace();
        uint32_t uptime_sec = millis() / 1000;

        // Format the uptime
        int hours = uptime_sec / 3600;
        int minutes = (uptime_sec % 3600) / 60;
        int seconds = uptime_sec % 60;

        int sys_len = snprintf(sys_buf, 512,
            "{\"type\":\"system\","
            "\"freeHeap\":%u,\"totalHeap\":%u,\"heapUsage\":%d,"
            "\"freePsram\":%u,\"totalPsram\":%u,"
            "\"sketchUsed\":%u,\"sketchFree\":%u,"
            "\"uptime\":\"%02d:%02d:%02d\",\"uptimeSec\":%u}",
            free_heap, total_heap, (total_heap > 0) ? (100 - (free_heap * 100 / total_heap)) : 0,
            free_psram, total_psram,
            sketch_used, sketch_free,
            hours, minutes, seconds, uptime_sec);

        if (sys_len > 0 && sys_len < 512) {
            ws_send_text(req, sys_buf);
        }
        free(sys_buf);
    }
    // ── restart: reboot the device ────────────────────────────────────
    else if (strstr(cmd_ptr, "\"restart\"")) {
        ESP_LOGW(TAG, "Reboot requested over WebSocket");
        ws_send_text(req, "{\"type\":\"restarting\"}");
        delay(500);  // Let the response go out
        ESP.restart();
    }
}

// ── WebSocket handler ───────────────────────────────────────────────────────

/**
 * @brief WebSocket connection handler
 * 
 * Handles the WebSocket handshake and incoming messages.
 * Records the client on handshake; parses and runs commands on messages.
 * 
 * @param req HTTP request handle
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t ws_handler(httpd_req_t *req)
{
    // Handshake: record the new client
    if (req->method == HTTP_GET) {
        ws_add_client(httpd_req_to_sockfd(req));
        return ESP_OK;
    }

    // Receive the frame header
    httpd_ws_frame_t ws_pkt;
    memset(&ws_pkt, 0, sizeof(ws_pkt));
    ws_pkt.type = HTTPD_WS_TYPE_TEXT;

    esp_err_t ret = httpd_ws_recv_frame(req, &ws_pkt, 0);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to receive frame header: %d", ret);
        ws_remove_client(httpd_req_to_sockfd(req));
        return ret;
    }

    if (ws_pkt.len == 0) return ESP_OK;

    // Read the frame payload
    char *buf = (char *)malloc(ws_pkt.len + 1);
    if (!buf) return ESP_ERR_NO_MEM;

    ws_pkt.payload = (uint8_t *)buf;
    ret = httpd_ws_recv_frame(req, &ws_pkt, ws_pkt.len);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to receive frame payload: %d", ret);
        free(buf);
        ws_remove_client(httpd_req_to_sockfd(req));
        return ret;
    }
    buf[ws_pkt.len] = '\0';

    ESP_LOGD(TAG, "Message received: %s", buf);
    // Handle the message
    ws_handle_message(req, buf);

    free(buf);
    return ESP_OK;
}

// ── Status broadcast ────────────────────────────────────────────────────────

/**
 * @brief Broadcast the camera status to every client
 * 
 * Builds a JSON with camera status and Wi-Fi info and broadcasts it to every connected client.
 * Used by the periodic push and for on-demand updates.
 * 
 * @param hd HTTP server handle
 */
void ws_broadcast_status(httpd_handle_t hd)
{
    // Skip if no clients are connected
    portENTER_CRITICAL(&ws_mux);
    int count = ws_count;
    portEXIT_CRITICAL(&ws_mux);
    if (count == 0) return;

    // Allocate on the heap to avoid stack overflow
    // Same size as the get_status reply: the status JSON is ~950 bytes
    char *status_buf = (char *)malloc(1536);
    if (!status_buf) return;

    int slen = build_status_json(status_buf, 1536);
    if (slen == 0) {
        free(status_buf);
        return;
    }

    // Build the Wi-Fi info
    char *wifi_buf = (char *)malloc(256);
    if (!wifi_buf) {
        free(status_buf);
        return;
    }
    int wlen = build_wifi_json(wifi_buf, 256);

    // Combine status and Wi-Fi info
    char *msg = (char *)malloc(2048);
    if (!msg) {
        free(status_buf);
        free(wifi_buf);
        return;
    }
    int mlen = snprintf(msg, 2048,
                        "{\"type\":\"update\",\"status\":{%.*s},\"wifi\":{%.*s}}",
                        slen - 2, status_buf + 1, wlen, wifi_buf);

    if (mlen > 0 && mlen < 2048) {
        ws_broadcast_text(hd, msg);
    }

    // Free all heap allocations
    free(status_buf);
    free(wifi_buf);
    free(msg);
}

// ── Settings loading ────────────────────────────────────────────────────────

/**
 * @brief Load saved camera settings
 * 
 * Reads previously saved settings from NVS and applies them to the sensor.
 * Must be called after start_stream_server(), because framesize/pixformat 
 * changes trigger reinit_camera(), which rebuilds the streaming server.
 */
void ws_load_saved_settings()
{
    preferences.begin("camera", true);  // Read-only mode

    // Settings to load
    const char *settings[] = {
        "framesize", "pixformat",
        "brightness", "contrast", "saturation", "quality",
        "awb", "agc", "aec", "hmirror", "vflip",
        "wb_mode", "special_effect", "ae_level"
    };

    sensor_t *s = esp_camera_sensor_get();
    if (!s) {
        preferences.end();
        return;
    }

    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
        if (preferences.isKey(settings[i])) {
            int val = preferences.getInt(settings[i], 0);
            apply_sensor_setting(settings[i], val);
            ESP_LOGI(TAG, "Loaded setting: %s = %d", settings[i], val);
        }
    }

    preferences.end();
}

// ── Periodic status push ────────────────────────────────────────────────────

static esp_timer_handle_t status_timer = NULL;  // Timer handle
static httpd_handle_t timer_hd = NULL;          // Server handle

/**
 * @brief Timer callback
 * 
 * Runs every 10 seconds and broadcasts the latest status to every connected client.
 */
static void status_timer_callback(void *arg)
{
    (void)arg;
    if (timer_hd) {
        ws_broadcast_status(timer_hd);
    }
}

/**
 * @brief Start the periodic status push
 * 
 * Creates a timer that pushes the latest status to every WebSocket client every 10 seconds.
 * Also initializes the client table.
 * 
 * @param hd HTTP server handle
 */
void ws_start_status_push(httpd_handle_t hd)
{
    timer_hd = hd;

    // Initialize the client table (-1 marks a free slot)
    for (int i = 0; i < WS_MAX_CLIENTS; i++) ws_fds[i] = -1;

    // Loading saved settings moved to startCameraServer(), after start_stream_server()

    // Create the timer
    esp_timer_create_args_t timer_args = {
        .callback = status_timer_callback,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "ws_status_push"
    };

    esp_err_t ret = esp_timer_create(&timer_args, &status_timer);
    if (ret == ESP_OK) {
        // Start the timer (10 s period, in microseconds)
        esp_timer_start_periodic(status_timer, 10000000);
        ESP_LOGI(TAG, "Status push timer started (10 s period)");
    } else {
        ESP_LOGE(TAG, "Failed to create timer: %d", ret);
    }
}

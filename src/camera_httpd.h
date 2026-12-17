/**
 * @file camera_httpd.h
 * @brief Main header for the camera HTTP server
 *
 * Central declarations for the project:
 * - HTTP server handles
 * - Embedded HTML resource references
 * - MJPEG stream constants
 * - Shared data structures
 * - Forward declarations for every HTTP handler module
 */

#ifndef CAMERA_HTTPD_H
#define CAMERA_HTTPD_H

#include "esp_http_server.h"
#include "esp_camera.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <string.h>
#include <stdlib.h>

// ── HTTP server handles ──────────────────────────────────────────────────────
// Control server (port 80) and streaming server (port 81)

extern httpd_handle_t stream_httpd;   // MJPEG streaming server handle
extern httpd_handle_t camera_httpd;   // Camera control server handle

// Camera re-entry guard (keeps stream/capture off the camera while it is re-initialized)
extern volatile bool camera_reinit_active;

// ── Camera setup (camera_setup.cpp) ──────────────────────────────────────────
// Active camera configuration, reused when the camera is re-initialized
extern camera_config_t cam_cfg;
// Held while the camera is torn down and rebuilt; take it before touching the
// sensor from a task other than the port-80 server (e.g. the status push timer)
extern SemaphoreHandle_t camera_lock;
// Init the camera: hardware JPEG first (OV3660), RGB565 fallback (GC2145)
esp_err_t camera_setup();

// ── Embedded HTML file ───────────────────────────────────────────────────────
// Embedded into the firmware through PlatformIO's board_build.embed_files

extern const uint8_t index_html_start[] asm("_binary_src_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_src_index_html_end");

// ── MJPEG stream constants ───────────────────────────────────────────────────
// Boundary and format of the multipart HTTP response

#define PART_BOUNDARY "123456789000000000000987654321"
#define STREAM_CONTENT_TYPE "multipart/x-mixed-replace;boundary=" PART_BOUNDARY
#define STREAM_BOUNDARY "\r\n--" PART_BOUNDARY "\r\n"
#define STREAM_PART "Content-Type: image/jpeg\r\nContent-Length: %u\r\nX-Timestamp: %d.%06d\r\n\r\n"

// ── Shared data structures ───────────────────────────────────────────────────

// JPEG chunked-encoding context (for streaming JPEG conversion)
typedef struct {
    httpd_req_t *req;   // HTTP request handle
    size_t len;         // Bytes sent so far
} jpg_chunking_t;

// Running-average filter (for the average frame rate)
typedef struct {
    size_t size;        // Sample window size
    size_t index;       // Current write position
    size_t count;       // Samples collected so far
    int sum;            // Current sum
    int *values;        // Sample array
} ra_filter_t;

// ── Common utilities (httpd_common.cpp) ──────────────────────────────────────
// Low-level helpers shared by all HTTP handlers

extern ra_filter_t ra_filter;  // Global frame-rate filter

ra_filter_t *ra_filter_init(ra_filter_t *filter, size_t sample_size);  // Initialize the filter
int ra_filter_run(ra_filter_t *filter, int value);                     // Run the filter
void ra_filter_reset(ra_filter_t *filter);                             // Clear the samples
esp_err_t parse_get(httpd_req_t *req, char **obuf);                    // Parse a GET query
int parse_get_var(char *buf, const char *key, int def);                // Read a GET parameter value
size_t jpg_encode_stream(void *arg, size_t index, const void *data, size_t len);  // JPEG encode callback

// ── HTTP handler declarations ────────────────────────────────────────────────

// Index page and server start-up (httpd_server.cpp)
esp_err_t index_handler(httpd_req_t *req);   // Serve the index HTML
void startCameraServer();                    // Start the camera web server
bool start_stream_server();                  // Start the streaming server (port 81); returns success

// WebSocket (httpd_ws.cpp)
esp_err_t ws_handler(httpd_req_t *req);      // WebSocket connection handler
void ws_broadcast_status(httpd_handle_t hd); // Broadcast status to all clients
void ws_start_status_push(httpd_handle_t hd); // Start the periodic status push
void ws_load_saved_settings();               // Load settings saved in NVS

// Image capture (httpd_capture.cpp)
esp_err_t capture_handler(httpd_req_t *req); // JPEG capture
esp_err_t bmp_handler(httpd_req_t *req);     // BMP capture

// MJPEG streaming (httpd_stream.cpp)
esp_err_t stream_handler(httpd_req_t *req);  // MJPEG video stream
esp_err_t fps_handler(httpd_req_t *req);     // Live stream frame rate (port 80)

// Camera control (httpd_control.cpp)
esp_err_t cmd_handler(httpd_req_t *req);     // Set a camera parameter
esp_err_t status_handler(httpd_req_t *req);  // Query camera status
int build_status_json(char *buf, size_t max_len);  // Build the status JSON
int apply_sensor_setting(const char *var, int val); // Apply a sensor setting
void gc2145_patch_sensor();                        // GC2145 register-level patch (replaces set_dummy)

// Debug features (httpd_debug.cpp)
esp_err_t xclk_handler(httpd_req_t *req);    // Set the external clock frequency
esp_err_t reg_handler(httpd_req_t *req);     // Write a register
esp_err_t greg_handler(httpd_req_t *req);    // Read a register
esp_err_t pll_handler(httpd_req_t *req);     // PLL configuration
esp_err_t win_handler(httpd_req_t *req);     // Camera window configuration

#endif // CAMERA_HTTPD_H

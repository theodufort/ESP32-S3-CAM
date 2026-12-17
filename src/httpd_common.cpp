/**
 * @file httpd_common.cpp
 * @brief Shared HTTP server utilities
 *
 * Low-level helpers used by every HTTP handler:
 * 1. Global HTTP server handles
 * 2. Running-average filter (average frame rate)
 * 3. GET query-string parsing
 * 4. JPEG chunked-encoding callback
 */

#include "camera_httpd.h"
#include "esp_log.h"

static const char *TAG = "httpd_common";

// ── Global server handles ────────────────────────────────────────────────────
// Control server (port 80) and streaming server (port 81)

httpd_handle_t stream_httpd = NULL;   // MJPEG streaming server handle
httpd_handle_t camera_httpd = NULL;   // Camera control server handle

// ── Running-average filter (frame rate) ──────────────────────────────────────

ra_filter_t ra_filter;  // Global frame-rate filter instance

/**
 * @brief Initialize a running-average filter
 * @param filter Filter pointer
 * @param sample_size Sample window size
 * @return The filter pointer on success, NULL on failure
 */
ra_filter_t *ra_filter_init(ra_filter_t *filter, size_t sample_size)
{
    memset(filter, 0, sizeof(ra_filter_t));
    filter->values = (int *)malloc(sample_size * sizeof(int));
    if (!filter->values) return NULL;
    memset(filter->values, 0, sample_size * sizeof(int));
    filter->size = sample_size;
    return filter;
}

/**
 * @brief Run the running-average filter
 * @param filter Filter pointer
 * @param value New sample
 * @return Filtered average
 */
int ra_filter_run(ra_filter_t *filter, int value)
{
    if (!filter->values) return value;
    // Drop the oldest value, add the new one
    filter->sum -= filter->values[filter->index];
    filter->values[filter->index] = value;
    filter->sum += filter->values[filter->index];
    // Advance the index (ring buffer)
    filter->index = (filter->index + 1) % filter->size;
    // Update the number of samples collected
    if (filter->count < filter->size) filter->count++;
    return filter->sum / filter->count;
}

/**
 * @brief Clear the filter's samples (start a fresh average)
 * @param filter Filter pointer
 */
void ra_filter_reset(ra_filter_t *filter)
{
    if (!filter->values) return;
    memset(filter->values, 0, filter->size * sizeof(int));
    filter->index = 0;
    filter->count = 0;
    filter->sum = 0;
}

// ── GET request parsing ──────────────────────────────────────────────────────

/**
 * @brief Read the query string of an HTTP GET request
 * @param req HTTP request handle
 * @param obuf Output buffer pointer (caller must free it)
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t parse_get(httpd_req_t *req, char **obuf)
{
    // Get the query string length
    size_t buf_len = httpd_req_get_url_query_len(req) + 1;
    if (buf_len <= 1) {
        httpd_resp_send_404(req);  // No query parameters: 404
        return ESP_FAIL;
    }

    // Allocate and read the query string
    char *buf = (char *)malloc(buf_len);
    if (!buf) {
        httpd_resp_send_500(req);  // Allocation failed: 500
        return ESP_FAIL;
    }

    if (httpd_req_get_url_query_str(req, buf, buf_len) != ESP_OK) {
        free(buf);
        httpd_resp_send_404(req);  // Read failed: 404
        return ESP_FAIL;
    }

    *obuf = buf;
    return ESP_OK;
}

/**
 * @brief Get the integer value of a key from a query string
 * @param buf Query string
 * @param key Key name
 * @param def Default value (returned when the key is missing)
 * @return Parsed integer, or the default on failure
 */
int parse_get_var(char *buf, const char *key, int def)
{
    char val[16];
    if (httpd_query_key_value(buf, key, val, sizeof(val)) != ESP_OK) return def;
    return atoi(val);
}

// ── Streaming server start-up (port 81) ──────────────────────────────────────
// Shared by startCameraServer and reinit_camera to avoid duplicating config/routes

/**
 * @brief Start the streaming server
 *
 * Starts a separate HTTP server on port 81 and registers /stream, /capture and /bmp.
 * Used by startCameraServer (first start) and reinit_camera (restart after re-init).
 *
 * @return true on success, false on failure
 */
bool start_stream_server()
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 81;
    config.ctrl_port   = 32769;
    config.max_uri_handlers = 4;
    config.max_open_sockets = 4;
    config.backlog_conn = 4;
    config.lru_purge_enable = true;
    config.stack_size = 8192;

    if (httpd_start(&stream_httpd, &config) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start the streaming server");
        return false;
    }

    static const httpd_uri_t stream_uris[] = {
        { .uri = "/stream",  .method = HTTP_GET, .handler = stream_handler,  .user_ctx = NULL },
        { .uri = "/capture", .method = HTTP_GET, .handler = capture_handler, .user_ctx = NULL },
        { .uri = "/bmp",     .method = HTTP_GET, .handler = bmp_handler,     .user_ctx = NULL },
    };
    for (size_t i = 0; i < sizeof(stream_uris) / sizeof(stream_uris[0]); i++) {
        httpd_register_uri_handler(stream_httpd, &stream_uris[i]);
    }
    return true;
}

// ── JPEG chunked-encoding callback ───────────────────────────────────────────

/**
 * @brief JPEG chunked-encoding callback
 *
 * Streams output while a camera frame is converted to JPEG.
 * Each call sends one chunk to the HTTP client.
 *
 * @param arg jpg_chunking_t pointer
 * @param index Chunk index (0 for the first chunk)
 * @param data Chunk data
 * @param len Chunk length
 * @return Data length on success, 0 on failure
 */
size_t jpg_encode_stream(void *arg, size_t index, const void *data, size_t len)
{
    jpg_chunking_t *j = (jpg_chunking_t *)arg;
    if (!index) j->len = 0;  // First chunk: reset the length counter
    // Send the chunk to the client
    if (httpd_resp_send_chunk(j->req, (const char *)data, len) != ESP_OK) return 0;
    j->len += len;  // Add to the bytes sent
    return len;
}

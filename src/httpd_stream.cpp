/**
 * @file httpd_stream.cpp
 * @brief MJPEG live video stream
 *
 * Implements the MJPEG streaming handler.
 *
 * How it works:
 * 1. Sends JPEG frames continuously as multipart/x-mixed-replace
 * 2. Each frame carries its timestamp and frame-interval info
 * 3. A running-average filter computes the live frame rate
 * 4. Frames are converted automatically when the native format is not JPEG
 *
 * Stream protocol:
 * - Content-Type: multipart/x-mixed-replace;boundary=<boundary>
 * - Each frame: --<boundary>\r\nContent-Type: image/jpeg\r\n...\r\n<jpeg_data>
 */

#include "camera_httpd.h"
#include "esp_timer.h"
#include "img_converters.h"
#include "esp_log.h"

static const char *TAG = "httpd_stream";

// ── Live stream statistics (read by fps_handler) ─────────────────────────────
// Browsers fire <img> load only for the first MJPEG frame, so the page can't
// count frames itself; it polls /fps on port 80 instead.
static volatile int64_t s_last_frame_us = 0;    // When the last frame was sent (0 = no stream)
static volatile int s_avg_frame_ms = 0;         // Running-average frame interval (ms)
static volatile uint32_t s_last_frame_bytes = 0;  // Size of the last JPEG frame

// ── MJPEG stream handler ─────────────────────────────────────────────────────

/**
 * @brief MJPEG live video stream handler
 *
 * Loops forever, grabbing camera frames and sending them to the client
 * as multipart/x-mixed-replace for a continuous stream.
 *
 * @param req HTTP request handle
 * @return ESP_OK when the stream ends normally, ESP_FAIL on error
 */
esp_err_t stream_handler(httpd_req_t *req)
{
    camera_fb_t *fb = NULL;
    struct timeval timestamp;
    esp_err_t res = ESP_OK;
    size_t jpg_buf_len = 0;
    uint8_t *jpg_buf = NULL;
    char part_buf[128];

    // Per-connection frame time (a shared static variable broke FPS with several clients)
    int64_t last_frame = esp_timer_get_time();
    ra_filter_reset(&ra_filter);  // Don't average in frame times from an earlier stream

    // Response type: MJPEG stream
    res = httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
    if (res != ESP_OK) return res;

    // Response headers
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    // Main loop: grab and send frames
    while (true) {
        // Camera is being re-initialized: end this stream.
        // reinit_camera() calls httpd_stop() on this server, which waits for this
        // task to exit. Waiting here for the flag to clear instead deadlocked both
        // servers (the control UI hung until reboot). The page restarts the stream
        // once the change is acknowledged.
        if (camera_reinit_active) {
            ESP_LOGI(TAG, "Camera re-initializing, ending stream");
            res = ESP_FAIL;
            break;
        }

        // Get a camera frame buffer
        fb = esp_camera_fb_get();
        if (!fb) {
            ESP_LOGE(TAG, "Camera capture failed, skipping frame");
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;  // Skip the bad frame, keep the stream alive
        }

        // Record the timestamp
        timestamp.tv_sec  = fb->timestamp.tv_sec;
        timestamp.tv_usec = fb->timestamp.tv_usec;

        // Convert when the native format is not JPEG
        if (fb->format != PIXFORMAT_JPEG) {
            bool converted = frame2jpg(fb, 80, &jpg_buf, &jpg_buf_len);
            esp_camera_fb_return(fb);  // Release the raw frame buffer
            fb = NULL;
            if (!converted) {
                ESP_LOGE(TAG, "JPEG compression failed, skipping frame");
                if (jpg_buf) {
                    free(jpg_buf);
                    jpg_buf = NULL;
                }
                continue;  // Skip the bad frame, keep the stream alive
            }
        } else {
            // Already JPEG: use it directly
            jpg_buf_len = fb->len;
            jpg_buf = fb->buf;
        }

        // Send the frame boundary
        res = httpd_resp_send_chunk(req, STREAM_BOUNDARY, strlen(STREAM_BOUNDARY));
        // Send the part header (content type, length, timestamp)
        if (res == ESP_OK) {
            size_t hlen = snprintf(part_buf, sizeof(part_buf), STREAM_PART,
                                   jpg_buf_len, timestamp.tv_sec, timestamp.tv_usec);
            res = httpd_resp_send_chunk(req, part_buf, hlen);
        }
        // Send the JPEG data
        if (res == ESP_OK)
            res = httpd_resp_send_chunk(req, (const char *)jpg_buf, jpg_buf_len);

        // Release resources
        if (fb) {
            esp_camera_fb_return(fb);
            fb = NULL;
            jpg_buf = NULL;
        } else if (jpg_buf) {
            free(jpg_buf);
            jpg_buf = NULL;
        }

        // Only end the stream when sending fails (client disconnected, etc.)
        if (res != ESP_OK) {
            ESP_LOGE(TAG, "Failed to send frame, ending stream");
            break;
        }

        // Frame-rate statistics
        int64_t fr_end = esp_timer_get_time();
        int frame_time = (int)((fr_end - last_frame) / 1000);  // This frame's interval (ms)
        int avg_frame_time = ra_filter_run(&ra_filter, frame_time);  // Average interval
        last_frame = fr_end;
        s_avg_frame_ms = avg_frame_time;
        s_last_frame_bytes = (uint32_t)jpg_buf_len;
        s_last_frame_us = fr_end;

        // Frame-rate log at DEBUG level so per-frame output doesn't hurt performance
        float fps = (frame_time > 0) ? (1000.0f / frame_time) : 0.0f;
        float avg_fps = (avg_frame_time > 0) ? (1000.0f / avg_frame_time) : 0.0f;
        ESP_LOGD(TAG, "MJPG: %uB %ums (%.1ffps), avg: %ums (%.1ffps)",
                 (uint32_t)jpg_buf_len,
                 (uint32_t)frame_time, fps,
                 (uint32_t)avg_frame_time, avg_fps);
    }

    s_last_frame_us = 0;  // Stream ended
    return res;
}

// ── Stream FPS endpoint (port 80) ────────────────────────────────────────────

/**
 * @brief Report the live stream frame rate
 *
 * Returns {"fps":21.7,"frame_bytes":10110,"streaming":true}. fps is 0 when no
 * frame went out in the last 2 seconds (stream stopped or stalled).
 *
 * @param req HTTP request handle
 * @return ESP_OK on success
 */
esp_err_t fps_handler(httpd_req_t *req)
{
    const int64_t last = s_last_frame_us;
    const int avg_ms = s_avg_frame_ms;
    const bool live = last != 0 && (esp_timer_get_time() - last) < 2000000;
    const float fps = (live && avg_ms > 0) ? 1000.0f / avg_ms : 0.0f;

    char json[96];
    int len = snprintf(json, sizeof(json), "{\"fps\":%.1f,\"frame_bytes\":%u,\"streaming\":%s}",
                       fps, live ? (unsigned)s_last_frame_bytes : 0u, live ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, len);
}

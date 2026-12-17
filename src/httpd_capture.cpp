/**
 * @file httpd_capture.cpp
 * @brief Image capture handlers
 *
 * Two HTTP handlers:
 * 1. capture_handler - capture one frame and return it as JPEG
 * 2. bmp_handler - capture one frame and return it as BMP
 *
 * Frames are converted automatically when the camera's native format is not JPEG.
 * Every response carries a CORS header and a timestamp.
 */

#include "camera_httpd.h"
#include "img_converters.h"
#include "fb_gfx.h"
#include "esp_log.h"

static const char *TAG = "httpd_capture";

// ── Helper: common response headers ──────────────────────────────────────────

/**
 * @brief Set the common HTTP response headers for an image capture
 *
 * Sets:
 * - Content-Type
 * - Content-Disposition: inline
 * - Access-Control-Allow-Origin: CORS
 * - X-Timestamp: capture timestamp
 *
 * httpd_resp_set_hdr() keeps a pointer to each value instead of copying it,
 * and the headers are only written when the response is sent. The values must
 * therefore live in the caller's frame (capture_hdr_buf_t) until then; stack
 * buffers local to this helper would be gone, sending garbage headers.
 *
 * @param req HTTP request handle
 * @param hb Header value storage owned by the calling handler
 * @param content_type Content type (e.g. "image/jpeg")
 * @param filename File name
 * @param fb Camera frame buffer (source of the timestamp)
 */
typedef struct {
    char disposition[64];
    char ts[32];
} capture_hdr_buf_t;

static void set_capture_headers(httpd_req_t *req, capture_hdr_buf_t *hb,
                                const char *content_type, const char *filename,
                                camera_fb_t *fb)
{
    httpd_resp_set_type(req, content_type);

    // Content disposition (display inline)
    snprintf(hb->disposition, sizeof(hb->disposition), "inline; filename=%s", filename);
    httpd_resp_set_hdr(req, "Content-Disposition", hb->disposition);

    // CORS header
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    // Timestamp header
    if (fb) {
        snprintf(hb->ts, sizeof(hb->ts), "%ld.%06ld",
                 (long)fb->timestamp.tv_sec, (long)fb->timestamp.tv_usec);
        httpd_resp_set_hdr(req, "X-Timestamp", hb->ts);
    }
}

// ── JPEG capture handler ─────────────────────────────────────────────────────

/**
 * @brief JPEG capture handler
 *
 * Captures the current frame and returns it as a JPEG.
 * Calls frame2jpg_cb to convert when the native format is not JPEG.
 *
 * @param req HTTP request handle
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t capture_handler(httpd_req_t *req)
{
    // Camera is being re-initialized: return an error
    if (camera_reinit_active) {
        return httpd_resp_send_500(req);
    }

    // Get a camera frame buffer
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        ESP_LOGE(TAG, "Camera capture failed");
        return httpd_resp_send_500(req);
    }

    // Response headers (values must outlive the send, see set_capture_headers)
    capture_hdr_buf_t hb;
    set_capture_headers(req, &hb, "image/jpeg", "capture.jpg", fb);

    esp_err_t res;
    if (fb->format == PIXFORMAT_JPEG) {
        // Already JPEG: send as-is
        res = httpd_resp_send(req, (const char *)fb->buf, fb->len);
    } else {
        // Convert to JPEG
        jpg_chunking_t jchunk = {req, 0};
        res = frame2jpg_cb(fb, 80, jpg_encode_stream, &jchunk) ? ESP_OK : ESP_FAIL;
        httpd_resp_send_chunk(req, NULL, 0);  // End the chunked transfer
    }
    esp_camera_fb_return(fb);  // Release the frame buffer
    return res;
}

// ── BMP capture handler ──────────────────────────────────────────────────────

/**
 * @brief BMP capture handler
 *
 * Captures the current frame and returns it as a BMP,
 * converted with frame2bmp.
 *
 * @param req HTTP request handle
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t bmp_handler(httpd_req_t *req)
{
    // Camera is being re-initialized: return an error
    if (camera_reinit_active) {
        return httpd_resp_send_500(req);
    }

    // Get a camera frame buffer
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        ESP_LOGE(TAG, "Camera capture failed");
        return httpd_resp_send_500(req);
    }

    // Response headers (values must outlive the send, see set_capture_headers)
    capture_hdr_buf_t hb;
    set_capture_headers(req, &hb, "image/x-windows-bmp", "capture.bmp", fb);

    // Convert to BMP
    uint8_t *buf = NULL;
    size_t buf_len = 0;
    bool converted = frame2bmp(fb, &buf, &buf_len);
    esp_camera_fb_return(fb);  // Release the frame buffer

    if (!converted) {
        ESP_LOGE(TAG, "BMP conversion failed");
        return httpd_resp_send_500(req);
    }

    // Send the BMP data
    esp_err_t res = httpd_resp_send(req, (const char *)buf, buf_len);
    free(buf);  // Free the converted buffer
    return res;
}

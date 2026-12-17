/**
 * @file httpd_debug.cpp
 * @brief Debug / advanced features
 * 
 * Five debug HTTP handlers:
 * 1. xclk_handler - change the camera external clock frequency at runtime
 * 2. reg_handler - write a camera sensor register directly
 * 3. greg_handler - read a camera sensor register directly
 * 4. pll_handler - configure the camera PLL
 * 5. win_handler - configure the camera crop window
 * 
 * These endpoints are for debugging and advanced configuration; normal use does not need them.
 */

#include "camera_httpd.h"
#include "driver/ledc.h"
#include "esp_log.h"

static const char *TAG = "httpd_debug";

// ── Helper: get the sensor object ───────────────────────────────────────────

/**
 * @brief Get the camera sensor object
 * 
 * Sends a 500 response automatically if there is no sensor.
 * Removes repeated null-check code.
 * 
 * @param req HTTP request handle
 * @return Sensor pointer, NULL on failure
 */
static inline sensor_t *get_sensor_or_500(httpd_req_t *req)
{
    sensor_t *s = esp_camera_sensor_get();
    if (!s) httpd_resp_send_500(req);
    return s;
}

// ── External clock handler ──────────────────────────────────────────────────

/**
 * @brief External clock frequency handler
 * 
 * Changes the camera external clock (XCLK) at runtime.
 * Request format: /xclk?xclk=<frequency MHz>
 * 
 * @param req HTTP request handle
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t xclk_handler(httpd_req_t *req)
{
    char *buf = NULL;
    char xclk_str[32];

    // Parse the request parameters
    if (parse_get(req, &buf) != ESP_OK) return ESP_FAIL;
    if (httpd_query_key_value(buf, "xclk", xclk_str, sizeof(xclk_str)) != ESP_OK) {
        free(buf);
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }
    free(buf);

    int xclk = atoi(xclk_str);
    ESP_LOGI(TAG, "Set XCLK: %d MHz", xclk);

    // Get the sensor object
    sensor_t *s = get_sensor_or_500(req);
    if (!s) return ESP_FAIL;

    // Set the clock frequency
    int res = s->set_xclk(s, LEDC_TIMER_0, xclk);
    if (res) return httpd_resp_send_500(req);

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
}

// ── Register write handler ──────────────────────────────────────────────────

/**
 * @brief Register write handler
 * 
 * Writes a camera sensor register directly.
 * Request format: /reg?reg=<address>&mask=<mask>&val=<value>
 * 
 * Note: debug only; a wrong register write can put the camera in a bad state.
 * 
 * @param req HTTP request handle
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t reg_handler(httpd_req_t *req)
{
    char *buf = NULL;
    char reg_str[32], mask_str[32], val_str[32];

    // Parse the request parameters
    if (parse_get(req, &buf) != ESP_OK) return ESP_FAIL;
    if (httpd_query_key_value(buf, "reg", reg_str, sizeof(reg_str)) != ESP_OK ||
        httpd_query_key_value(buf, "mask", mask_str, sizeof(mask_str)) != ESP_OK ||
        httpd_query_key_value(buf, "val", val_str, sizeof(val_str)) != ESP_OK) {
        free(buf);
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }
    free(buf);

    // Convert the parameters
    int reg  = atoi(reg_str);
    int mask = atoi(mask_str);
    int val  = atoi(val_str);
    ESP_LOGI(TAG, "Write register: 0x%02x, mask: 0x%02x, value: 0x%02x", reg, mask, val);

    // Get the sensor object
    sensor_t *s = get_sensor_or_500(req);
    if (!s) return ESP_FAIL;

    // Write the register
    int res = s->set_reg(s, reg, mask, val);
    if (res) return httpd_resp_send_500(req);

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
}

// ── Register read handler ───────────────────────────────────────────────────

/**
 * @brief Register read handler
 * 
 * Reads a camera sensor register directly.
 * Request format: /greg?reg=<address>&mask=<mask>
 * 
 * @param req HTTP request handle
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t greg_handler(httpd_req_t *req)
{
    char *buf = NULL;
    char reg_str[32], mask_str[32];

    // Parse the request parameters
    if (parse_get(req, &buf) != ESP_OK) return ESP_FAIL;
    if (httpd_query_key_value(buf, "reg", reg_str, sizeof(reg_str)) != ESP_OK ||
        httpd_query_key_value(buf, "mask", mask_str, sizeof(mask_str)) != ESP_OK) {
        free(buf);
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }
    free(buf);

    // Convert the parameters
    int reg  = atoi(reg_str);
    int mask = atoi(mask_str);

    // Get the sensor object
    sensor_t *s = get_sensor_or_500(req);
    if (!s) return ESP_FAIL;

    // Read the register
    int res = s->get_reg(s, reg, mask);
    if (res < 0) return httpd_resp_send_500(req);
    ESP_LOGI(TAG, "Read register: 0x%02x, mask: 0x%02x, value: 0x%02x", reg, mask, res);

    // Return the result
    char buffer[20];
    itoa(res, buffer, 10);
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, buffer, strlen(buffer));
}

// ── PLL configuration handler ───────────────────────────────────────────────

/**
 * @brief PLL configuration handler
 * 
 * Configures the camera PLL.
 * Request format: /pll?bypass=<>&mul=<>&sys=<>&root=<>&pre=<>&seld5=<>&pclken=<>&pclk=<>
 * 
 * @param req HTTP request handle
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t pll_handler(httpd_req_t *req)
{
    char *buf = NULL;
    if (parse_get(req, &buf) != ESP_OK) return ESP_FAIL;

    // Parse the PLL parameters
    int bypass = parse_get_var(buf, "bypass", 0);
    int mul    = parse_get_var(buf, "mul",    0);
    int sys    = parse_get_var(buf, "sys",    0);
    int root   = parse_get_var(buf, "root",   0);
    int pre    = parse_get_var(buf, "pre",    0);
    int seld5  = parse_get_var(buf, "seld5",  0);
    int pclken = parse_get_var(buf, "pclken", 0);
    int pclk   = parse_get_var(buf, "pclk",   0);
    free(buf);

    ESP_LOGI(TAG, "Set PLL: bypass:%d mul:%d sys:%d root:%d pre:%d seld5:%d pclken:%d pclk:%d",
             bypass, mul, sys, root, pre, seld5, pclken, pclk);

    // Get the sensor object
    sensor_t *s = get_sensor_or_500(req);
    if (!s) return ESP_FAIL;

    // Apply the PLL parameters
    int res = s->set_pll(s, bypass, mul, sys, root, pre, seld5, pclken, pclk);
    if (res) return httpd_resp_send_500(req);

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
}

// ── Window configuration handler ────────────────────────────────────────────

/**
 * @brief Window configuration handler
 * 
 * Configures the camera crop window.
 * Request format: /resolution?sx=<>&sy=<>&ex=<>&ey=<>&offx=<>&offy=<>&tx=<>&ty=<>&ox=<>&oy=<>&scale=<>&binning=<>
 * 
 * @param req HTTP request handle
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t win_handler(httpd_req_t *req)
{
    char *buf = NULL;
    if (parse_get(req, &buf) != ESP_OK) return ESP_FAIL;

    // Parse the window parameters
    int startX    = parse_get_var(buf, "sx", 0);       // Start X
    int startY    = parse_get_var(buf, "sy", 0);       // Start Y
    int endX      = parse_get_var(buf, "ex", 0);       // End X
    int endY      = parse_get_var(buf, "ey", 0);       // End Y
    int offsetX   = parse_get_var(buf, "offx", 0);     // X offset
    int offsetY   = parse_get_var(buf, "offy", 0);     // Y offset
    int totalX    = parse_get_var(buf, "tx", 0);       // Total X pixels
    int totalY    = parse_get_var(buf, "ty", 0);       // Total Y pixels
    int outputX   = parse_get_var(buf, "ox", 0);       // Output X resolution
    int outputY   = parse_get_var(buf, "oy", 0);       // Output Y resolution
    bool scale    = parse_get_var(buf, "scale", 0) == 1;    // Scale mode
    bool binning  = parse_get_var(buf, "binning", 0) == 1;  // Binning mode
    free(buf);

    ESP_LOGI(TAG, "Set window: start:%d,%d end:%d,%d offset:%d,%d total:%d,%d output:%d,%d scale:%u binning:%u",
             startX, startY, endX, endY, offsetX, offsetY, totalX, totalY, outputX, outputY, scale, binning);

    // Get the sensor object
    sensor_t *s = get_sensor_or_500(req);
    if (!s) return ESP_FAIL;

    // Apply the window parameters
    int res = s->set_res_raw(s, startX, startY, endX, endY, offsetX, offsetY, totalX, totalY, outputX, outputY, scale, binning);
    if (res) return httpd_resp_send_500(req);

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
}

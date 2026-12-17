/**
 * @file camera_setup.cpp
 * @brief Camera initialization shared by boot and re-initialization
 *
 * The Goouuu ESP32-S3-CAM ships with either an OV3660 (hardware JPEG, 3 MP)
 * or a GC2145 (no JPEG, 2 MP). Both use the same pins.
 *
 * camera_setup() tries hardware JPEG first. The esp32-camera driver rejects
 * JPEG on sensors that cannot produce it, so a GC2145 fails that attempt and
 * is brought up again in RGB565 at 14 MHz, the settings it needs.
 *
 * The working configuration is kept in cam_cfg so reinit_camera() can reuse it
 * when the resolution or pixel format changes.
 */

#include "camera_httpd.h"
#include "camera_pins.h"
#include "esp_log.h"

static const char *TAG = "camera_setup";

camera_config_t cam_cfg;
SemaphoreHandle_t camera_lock = NULL;

static void set_common_config(camera_config_t *c)
{
    memset(c, 0, sizeof(*c));
    c->ledc_channel = LEDC_CHANNEL_0;
    c->ledc_timer   = LEDC_TIMER_0;
    c->pin_d0 = Y2_GPIO_NUM;  c->pin_d1 = Y3_GPIO_NUM;
    c->pin_d2 = Y4_GPIO_NUM;  c->pin_d3 = Y5_GPIO_NUM;
    c->pin_d4 = Y6_GPIO_NUM;  c->pin_d5 = Y7_GPIO_NUM;
    c->pin_d6 = Y8_GPIO_NUM;  c->pin_d7 = Y9_GPIO_NUM;
    c->pin_xclk     = XCLK_GPIO_NUM;
    c->pin_pclk     = PCLK_GPIO_NUM;
    c->pin_vsync    = VSYNC_GPIO_NUM;
    c->pin_href     = HREF_GPIO_NUM;
    c->pin_sccb_sda = SIOD_GPIO_NUM;
    c->pin_sccb_scl = SIOC_GPIO_NUM;
    c->pin_pwdn     = PWDN_GPIO_NUM;
    c->pin_reset    = RESET_GPIO_NUM;
    c->grab_mode    = CAMERA_GRAB_LATEST;  // Always take the newest frame
    c->fb_location  = CAMERA_FB_IN_PSRAM;
    c->jpeg_quality = 12;
    c->fb_count     = 2;
}

esp_err_t camera_setup()
{
    if (!camera_lock) camera_lock = xSemaphoreCreateMutex();  // Once; reused by reinit_camera()

    // The driver's capture task (cam_task) has a small stack, and printing a log
    // line from it ("FB-SIZE: 103680 != 115200", "EV-VSYNC-OVF", seen with RGB565
    // on the OV3660) overflows it and panics the board. Those messages only
    // report dropped frames, so silence that tag.
    esp_log_level_set("cam_hal", ESP_LOG_NONE);

    // 1. Hardware JPEG (OV3660 and other JPEG-capable sensors): 20 MHz, VGA
    set_common_config(&cam_cfg);
    cam_cfg.xclk_freq_hz = 20000000;
    cam_cfg.pixel_format = PIXFORMAT_JPEG;
    cam_cfg.frame_size   = FRAMESIZE_VGA;

    esp_err_t err = esp_camera_init(&cam_cfg);
    if (err == ESP_OK) {
        sensor_t *s = esp_camera_sensor_get();
        ESP_LOGI(TAG, "Camera ready in JPEG mode (PID 0x%x)", s ? s->id.PID : 0);
        return ESP_OK;
    }

    // 2. No hardware JPEG (GC2145): RGB565 at 14 MHz, QVGA, JPEG encoded in software
    ESP_LOGW(TAG, "JPEG init failed (0x%x), retrying in RGB565 for a GC2145", err);
    set_common_config(&cam_cfg);
    cam_cfg.xclk_freq_hz = 14000000;
    cam_cfg.pixel_format = PIXFORMAT_RGB565;
    cam_cfg.frame_size   = FRAMESIZE_QVGA;

    err = esp_camera_init(&cam_cfg);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Camera ready in RGB565 mode");
    }
    return err;
}

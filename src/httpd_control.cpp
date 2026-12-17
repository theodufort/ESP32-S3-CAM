/**
 * @file httpd_control.cpp
 * @brief Camera control and status queries
 * 
 * This file provides:
 * 1. Table-driven command dispatch (24 camera parameters)
 * 2. apply_sensor_setting(), shared by HTTP and WebSocket
 * 3. cmd_handler - set a camera parameter over HTTP
 * 4. build_status_json() - build the camera status JSON
 * 5. status_handler - query status over HTTP
 * 6. GC2145 register-level image tuning patch (brightness/contrast/saturation/effects/AWB/AEC/AGC/quality)
 */

#include "camera_httpd.h"
#include "camera_pins.h"
#include "esp_log.h"

static const char *TAG = "httpd_control";

// ── GC2145 register-level control ───────────────────────────────────────────
// The esp32-camera GC2145 driver stubs most image controls with set_dummy (returns -1);
// this code implements them by writing GC2145 SCCB registers directly.
// 
// The GC2145 uses paged registers: register 0xFE selects the page (0x00-0x03)
// Key registers:
//   Page 0: 0x82 (ISP auto-function enable), 0x83 (effects), 0xb0 (global gain), 0xb6 (AEC enable)
//   Page 2: 0xd1 (brightness), 0xd2 (contrast), 0xd3 (saturation)

#define GC2145_PID_VAL 0x2145

// Helper: select the GC2145 register page
static inline int gc2145_set_page(sensor_t *s, uint8_t page) {
    return s->set_reg(s, 0xFE, 0xFF, page);
}

// GC2145 brightness (-2 to 2)
// Page 2, Register 0xd1, default 0x30
static int gc2145_set_brightness(sensor_t *s, int level) {
    if (level < -2 || level > 2) return -1;
    static const uint8_t vals[] = {0x10, 0x20, 0x30, 0x40, 0x50};
    gc2145_set_page(s, 0x02);
    int ret = s->set_reg(s, 0xd1, 0xFF, vals[level + 2]);
    if (ret >= 0) s->status.brightness = level;
    return ret;
}

// GC2145 contrast (-2 to 2)
// Page 2, Register 0xd2, default 0x30
static int gc2145_set_contrast(sensor_t *s, int level) {
    if (level < -2 || level > 2) return -1;
    static const uint8_t vals[] = {0x10, 0x20, 0x30, 0x40, 0x50};
    gc2145_set_page(s, 0x02);
    int ret = s->set_reg(s, 0xd2, 0xFF, vals[level + 2]);
    if (ret >= 0) s->status.contrast = level;
    return ret;
}

// GC2145 saturation (-2 to 2)
// Page 2, Register 0xd3, default 0x45
static int gc2145_set_saturation(sensor_t *s, int level) {
    if (level < -2 || level > 2) return -1;
    static const uint8_t vals[] = {0x20, 0x32, 0x45, 0x58, 0x6A};
    gc2145_set_page(s, 0x02);
    int ret = s->set_reg(s, 0xd3, 0xFF, vals[level + 2]);
    if (ret >= 0) s->status.saturation = level;
    return ret;
}

// GC2145 special effect (0-6)
// Page 0, Register 0x83
static int gc2145_set_special_effect(sensor_t *s, int effect) {
    if (effect < 0 || effect > 6) return -1;
    gc2145_set_page(s, 0x00);
    int ret = s->set_reg(s, 0x83, 0xFF, effect);
    if (ret >= 0) s->status.special_effect = effect;
    return ret;
}

// GC2145 auto white balance on/off (0 or 1)
// Page 0, Register 0x82, Bit 1 (AWB_en)
static int gc2145_set_awb(sensor_t *s, int enable) {
    gc2145_set_page(s, 0x00);
    int ret = s->set_reg(s, 0x82, 0x02, enable ? 0x02 : 0x00);
    if (ret >= 0) s->status.awb = enable ? 1 : 0;
    return ret;
}

// GC2145 auto exposure on/off (0 or 1)
// Page 0, Register 0xb6, Bit 0 (AEC_en)
// Note: on the GC2145, AGC and AEC share one control bit
static int gc2145_set_aec(sensor_t *s, int enable) {
    gc2145_set_page(s, 0x00);
    int ret = s->set_reg(s, 0xb6, 0x01, enable ? 0x01 : 0x00);
    if (ret >= 0) {
        s->status.aec = enable ? 1 : 0;
        // AGC is tied to AEC on the GC2145; keep the states in sync
        s->status.agc = s->status.aec;
    }
    return ret;
}

// GC2145 auto gain on/off (0 or 1)
// On the GC2145, AGC and AEC share one control bit (0xb6 bit 0)
// This sets the AEC bit and syncs both states
static int gc2145_set_agc(sensor_t *s, int enable) {
    gc2145_set_page(s, 0x00);
    int ret = s->set_reg(s, 0xb6, 0x01, enable ? 0x01 : 0x00);
    if (ret >= 0) {
        s->status.agc = enable ? 1 : 0;
        s->status.aec = s->status.agc;  // Sync the AEC state
    }
    return ret;
}

// GC2145 JPEG quality (4-63, lower is better)
// This is a software JPEG encoder setting, not a sensor register
// The GC2145 outputs RGB565, which frame2jpg() encodes to JPEG in software
static int gc2145_set_quality(sensor_t *s, int quality) {
    if (quality < 4 || quality > 63) return -1;
    s->status.quality = quality;
    return 0;
}

// GC2145 white balance mode (0-4)
// Simplified: 0 = auto (AWB on), 1-4 = manual (AWB off)
// GC2145 AWB presets need large register tables, so only auto/manual is implemented
static int gc2145_set_wb_mode(sensor_t *s, int mode) {
    if (mode < 0 || mode > 4) return -1;
    gc2145_set_page(s, 0x00);
    if (mode == 0) {
        // Auto mode: enable AWB
        s->set_reg(s, 0x82, 0x02, 0x02);
        s->status.awb = 1;
    } else {
        // Manual mode: disable AWB
        s->set_reg(s, 0x82, 0x02, 0x00);
        s->status.awb = 0;
    }
    s->status.wb_mode = mode;
    return 0;
}

/**
 * @brief Patch the GC2145 sensor: replace set_dummy with register-level implementations
 * 
 * The esp32-camera GC2145 driver sets brightness, contrast, saturation, etc. to set_dummy.
 * This replaces those stubs with register-level versions and fixes the wrong defaults from init_status.
 * 
 * Call after esp_camera_init().
 */
void gc2145_patch_sensor() {
    sensor_t *s = esp_camera_sensor_get();
    if (!s || s->id.PID != GC2145_PID_VAL) return;

    ESP_LOGI(TAG, "Applying GC2145 register-level patch...");

    // Point the set_dummy function pointers at the register-level versions
    s->set_brightness    = gc2145_set_brightness;
    s->set_contrast      = gc2145_set_contrast;
    s->set_saturation    = gc2145_set_saturation;
    s->set_quality       = gc2145_set_quality;
    s->set_special_effect = gc2145_set_special_effect;
    s->set_whitebal      = gc2145_set_awb;
    s->set_exposure_ctrl = gc2145_set_aec;
    s->set_gain_ctrl     = gc2145_set_agc;
    s->set_wb_mode       = gc2145_set_wb_mode;

    // Fix the wrong defaults from init_status
    // The driver's init_status hard-codes awb/aec/agc to 0, but the hardware defaults them to on
    gc2145_set_page(s, 0x00);
    int reg82 = s->get_reg(s, 0x82, 0xFF);
    int regb6 = s->get_reg(s, 0xb6, 0xFF);
    s->status.awb = (reg82 & 0x02) ? 1 : 0;
    s->status.aec = (regb6 & 0x01) ? 1 : 0;
    s->status.agc = s->status.aec;  // AGC is tied to AEC
    s->status.quality = 12;  // Matches camera_config.jpeg_quality

    ESP_LOGI(TAG, "GC2145 patch applied: awb=%d, aec=%d, agc=%d",
             s->status.awb, s->status.aec, s->status.agc);
}

// Forward declaration
int apply_sensor_setting(const char *var, int val);

// ── Camera re-entry guard ───────────────────────────────────────────────────
// Streaming must stop while the camera is re-initialized to avoid DMA/queue conflicts
volatile bool camera_reinit_active = false;

// ── Camera re-initialization ────────────────────────────────────────────────
// Changing resolution or pixel format requires re-initializing the camera so DMA/frame buffers are reallocated

// The config comes from camera_setup() (camera_setup.cpp): JPEG at 20 MHz for
// an OV3660, RGB565 at 14 MHz for a GC2145.

/**
 * @brief Re-initialize the camera (to change resolution or pixel format)
 *
 * Flow: stop streaming → wait for frame operations → save settings → deinit → init → restore settings → restart streaming
 *
 * @param new_fs New frame size (-1 = unchanged)
 * @param new_pf New pixel format (-1 = unchanged)
 * @return 0 on success, -1 on failure
 */
static int reinit_camera(int new_fs, int new_pf)
{
    // Hold the camera lock for the whole teardown/rebuild so other tasks (the
    // WebSocket status push runs on the esp_timer task) never read a sensor
    // that is being deinitialized.
    xSemaphoreTake(camera_lock, portMAX_DELAY);

    // Remember the working format, for recovery if the new one fails
    const framesize_t prev_fs = cam_cfg.frame_size;
    const pixformat_t prev_pf = cam_cfg.pixel_format;

    // Save the current sensor parameters
    sensor_t *old_s = esp_camera_sensor_get();
    int saved[12];
    const char *keys[] = {
        "brightness", "contrast", "saturation", "quality",
        "awb", "agc", "aec", "hmirror", "vflip",
        "wb_mode", "special_effect", "ae_level"
    };
    if (old_s) {
        saved[0]  = old_s->status.brightness;
        saved[1]  = old_s->status.contrast;
        saved[2]  = old_s->status.saturation;
        saved[3]  = old_s->status.quality;
        saved[4]  = old_s->status.awb;
        saved[5]  = old_s->status.agc;
        saved[6]  = old_s->status.aec;
        saved[7]  = old_s->status.hmirror;
        saved[8]  = old_s->status.vflip;
        saved[9]  = old_s->status.wb_mode;
        saved[10] = old_s->status.special_effect;
        saved[11] = old_s->status.ae_level;
    }

    // Update the config
    if (new_fs >= 0) cam_cfg.frame_size   = (framesize_t)new_fs;
    if (new_pf >= 0) cam_cfg.pixel_format = (pixformat_t)new_pf;

    // 1. Set the flag first to block new frame requests
    camera_reinit_active = true;
    ESP_LOGI(TAG, "Stopping the streaming server...");

    // 2. Stop the streaming server (any open stream ends its loop when it sees the flag)
    if (stream_httpd) {
        httpd_stop(stream_httpd);
        stream_httpd = NULL;
    }

    // 3. Wait for in-flight frame operations to finish
    vTaskDelay(pdMS_TO_TICKS(300));

    // 4. Re-initialize the camera
    ESP_LOGI(TAG, "Re-initializing camera (fs=%d, pf=%d)...", cam_cfg.frame_size, cam_cfg.pixel_format);
    int result = 0;
    esp_camera_deinit();
    esp_err_t err = esp_camera_init(&cam_cfg);
    if (err != ESP_OK) {
        // Usually the frame buffers don't fit in PSRAM (e.g. RGB565 at high resolution)
        ESP_LOGE(TAG, "Camera re-init failed: 0x%x, rolling back", err);
        result = -1;  // The requested change did not apply: report failure (and don't save it)
        cam_cfg.frame_size   = prev_fs;
        cam_cfg.pixel_format = prev_pf;
        esp_camera_deinit();
        err = esp_camera_init(&cam_cfg);
        if (err != ESP_OK) {
            // Last resort: full detection with the boot defaults (camera_setup())
            ESP_LOGE(TAG, "Rollback failed: 0x%x, re-running camera detection", err);
            esp_camera_deinit();
            err = camera_setup();
            if (err != ESP_OK) {
                // No camera at all: reboot rather than leave the UI with nothing to serve
                ESP_LOGE(TAG, "Camera unrecoverable: 0x%x, rebooting", err);
                vTaskDelay(pdMS_TO_TICKS(100));
                esp_restart();
            }
            old_s = NULL;  // Different mode: keep the boot defaults rather than restoring
        }
    }

    // 5. Apply the GC2145 register-level patch (replace set_dummy with real implementations)
    gc2145_patch_sensor();

    // 6. Restore the sensor parameters
    sensor_t *new_s = esp_camera_sensor_get();
    if (new_s && old_s) {
        for (int i = 0; i < 12; i++) {
            apply_sensor_setting(keys[i], saved[i]);
        }
    }

    // 7. Restart the streaming server (port 81, serves stream/capture), whatever happened above
    camera_reinit_active = false;
    ESP_LOGI(TAG, "Restarting the streaming server...");
    start_stream_server();

    xSemaphoreGive(camera_lock);
    ESP_LOGI(TAG, "Camera %s (fs=%d, pf=%d)", result == 0 ? "re-initialized" : "rolled back",
             cam_cfg.frame_size, cam_cfg.pixel_format);
    return result;
}

// ── Command lookup table ────────────────────────────────────────────────────
// A function-pointer table instead of a 20+ branch if-else chain, for maintainability

// Frame size (re-initializes the camera)
static int cmd_set_framesize(sensor_t *s, int val) {
    (void)s;
    return reinit_camera(val, -1);
}

// Pixel format (re-initializes the camera)
static int cmd_set_pixformat(sensor_t *s, int val) {
    (void)s;
    return reinit_camera(-1, val);
}

// Image quality (0-63, lower is better)
static int cmd_set_quality(sensor_t *s, int val)     { return s->set_quality(s, val); }

// ── Profiles ────────────────────────────────────────────────────────────────
// One-step presets trading frame rate against detail. Measured on the OV3660
// over a good Wi-Fi link, indoors: 320x240 ~25 fps, 640x480 ~16 fps,
// 1280x720 ~10 fps (less in dim light, where exposure gets longer).
// Resolution drives the frame rate; the JPEG quality setting barely matters
// below 800x600. Sensors with hardware JPEG always use JPEG (RGB565 is
// encoded in software and is 3-5x slower at the same size).
typedef struct {
    framesize_t fs_jpeg;  // Sensors with hardware JPEG (OV3660, ...)
    int         quality;  // JPEG quality, lower is better
    framesize_t fs_raw;   // GC2145 (RGB565, software JPEG)
} cam_profile_t;

static const cam_profile_t profiles[] = {
    { FRAMESIZE_QVGA, 12, FRAMESIZE_HQVGA },  // 0: Speed
    { FRAMESIZE_VGA,  12, FRAMESIZE_QVGA  },  // 1: Balanced (boot default)
    { FRAMESIZE_HD,   10, FRAMESIZE_VGA   },  // 2: Quality
};
#define PROFILE_COUNT (int)(sizeof(profiles) / sizeof(profiles[0]))

// The profile the current settings match, or -1 (Custom)
static int current_profile(sensor_t *s)
{
    const bool jpeg = s->id.PID != GC2145_PID_VAL;
    for (int i = 0; i < PROFILE_COUNT; i++) {
        const cam_profile_t *p = &profiles[i];
        if (jpeg) {
            if (s->pixformat == PIXFORMAT_JPEG && s->status.framesize == p->fs_jpeg &&
                s->status.quality == p->quality) return i;
        } else if (s->status.framesize == p->fs_raw) {
            return i;
        }
    }
    return -1;
}

// Apply a profile: one camera re-init for size and format, then quality
static int cmd_set_profile(sensor_t *s, int val)
{
    if (val < 0 || val >= PROFILE_COUNT) return -1;
    const cam_profile_t *p = &profiles[val];
    const bool jpeg = s->id.PID != GC2145_PID_VAL;
    const int fs = jpeg ? p->fs_jpeg : p->fs_raw;
    const int pf = jpeg ? PIXFORMAT_JPEG : cam_cfg.pixel_format;
    if (fs != cam_cfg.frame_size || pf != cam_cfg.pixel_format) {
        if (reinit_camera(fs, pf) != 0) return -1;
    }
    sensor_t *ns = esp_camera_sensor_get();  // s is stale after a re-init
    if (!ns) return -1;
    if (jpeg) ns->set_quality(ns, p->quality);
    ESP_LOGI(TAG, "Profile %d applied (fs=%d, pf=%d, quality=%d)", val, fs, pf, p->quality);
    return 0;
}

// Contrast (-2 to 2)
static int cmd_set_contrast(sensor_t *s, int val)    { return s->set_contrast(s, val); }

// Brightness (-2 to 2)
static int cmd_set_brightness(sensor_t *s, int val)  { return s->set_brightness(s, val); }

// Saturation (-2 to 2)
static int cmd_set_saturation(sensor_t *s, int val)  { return s->set_saturation(s, val); }

// Gain ceiling
static int cmd_set_gainceiling(sensor_t *s, int val) { return s->set_gainceiling(s, (gainceiling_t)val); }

// Color bar test pattern (0 or 1)
static int cmd_set_colorbar(sensor_t *s, int val)    { return s->set_colorbar(s, val); }

// Auto white balance (0 or 1)
static int cmd_set_awb(sensor_t *s, int val)         { return s->set_whitebal(s, val); }

// Auto gain control (0 or 1)
static int cmd_set_agc(sensor_t *s, int val)         { return s->set_gain_ctrl(s, val); }

// Auto exposure control (0 or 1)
static int cmd_set_aec(sensor_t *s, int val)         { return s->set_exposure_ctrl(s, val); }

// Horizontal mirror (0 or 1)
static int cmd_set_hmirror(sensor_t *s, int val)     { return s->set_hmirror(s, val); }

// Vertical flip (0 or 1)
static int cmd_set_vflip(sensor_t *s, int val)       { return s->set_vflip(s, val); }

// AWB gain (0 or 1)
static int cmd_set_awb_gain(sensor_t *s, int val)    { return s->set_awb_gain(s, val); }

// Manual gain value (0-30)
static int cmd_set_agc_gain(sensor_t *s, int val)    { return s->set_agc_gain(s, val); }

// Manual exposure value (0-1200)
static int cmd_set_aec_value(sensor_t *s, int val)   { return s->set_aec_value(s, val); }

// AEC2 algorithm (0 or 1)
static int cmd_set_aec2(sensor_t *s, int val)        { return s->set_aec2(s, val); }

// Downsize / DCW (0 or 1)
static int cmd_set_dcw(sensor_t *s, int val)         { return s->set_dcw(s, val); }

// Black pixel correction (0 or 1)
static int cmd_set_bpc(sensor_t *s, int val)         { return s->set_bpc(s, val); }

// White pixel correction (0 or 1)
static int cmd_set_wpc(sensor_t *s, int val)         { return s->set_wpc(s, val); }

// Raw gamma (0 or 1)
static int cmd_set_raw_gma(sensor_t *s, int val)     { return s->set_raw_gma(s, val); }

// Lens correction (0 or 1)
static int cmd_set_lenc(sensor_t *s, int val)        { return s->set_lenc(s, val); }

// Special effect (0-6)
static int cmd_set_special_effect(sensor_t *s, int val) { return s->set_special_effect(s, val); }

// White balance mode (0-4)
static int cmd_set_wb_mode(sensor_t *s, int val)     { return s->set_wb_mode(s, val); }

// Exposure level (-2 to 2)
static int cmd_set_ae_level(sensor_t *s, int val)    { return s->set_ae_level(s, val); }

// Command table entry
typedef struct {
    const char *name;                        // Parameter name
    int (*handler)(sensor_t *s, int val);    // Handler function
} cmd_entry_t;

// Command lookup table (25 camera parameters)
static const cmd_entry_t cmd_table[] = {
    { "framesize",      cmd_set_framesize      },  // Frame size
    { "pixformat",      cmd_set_pixformat      },  // Pixel format
    { "quality",        cmd_set_quality        },  // Image quality
    { "profile",        cmd_set_profile        },  // Speed / Balanced / Quality preset
    { "contrast",       cmd_set_contrast       },  // Contrast
    { "brightness",     cmd_set_brightness     },  // Brightness
    { "saturation",     cmd_set_saturation     },  // Saturation
    { "gainceiling",    cmd_set_gainceiling    },  // Gain ceiling
    { "colorbar",       cmd_set_colorbar       },  // Color bar test
    { "awb",            cmd_set_awb            },  // Auto white balance
    { "agc",            cmd_set_agc            },  // Auto gain control
    { "aec",            cmd_set_aec            },  // Auto exposure control
    { "hmirror",        cmd_set_hmirror        },  // Horizontal mirror
    { "vflip",          cmd_set_vflip          },  // Vertical flip
    { "awb_gain",       cmd_set_awb_gain       },  // AWB gain
    { "agc_gain",       cmd_set_agc_gain       },  // Gain value
    { "aec_value",      cmd_set_aec_value      },  // Exposure value
    { "aec2",           cmd_set_aec2           },  // AEC2 algorithm
    { "dcw",            cmd_set_dcw            },  // Downsize (DCW)
    { "bpc",            cmd_set_bpc            },  // Black pixel correction
    { "wpc",            cmd_set_wpc            },  // White pixel correction
    { "raw_gma",        cmd_set_raw_gma        },  // Raw gamma
    { "lenc",           cmd_set_lenc           },  // Lens correction
    { "special_effect", cmd_set_special_effect },  // Special effect
    { "wb_mode",        cmd_set_wb_mode        },  // White balance mode
    { "ae_level",       cmd_set_ae_level       },  // Exposure level
};

// ── Shared command dispatcher ───────────────────────────────────────────────
// Shared by the HTTP and WebSocket handlers

/**
 * @brief Apply a camera sensor setting
 * 
 * Looks up the parameter name in the command table and calls its handler.
 * Called by both the HTTP and WebSocket handlers.
 * 
 * @param var Parameter name
 * @param val Parameter value
 * @return 0 on success, -1 on failure
 */
int apply_sensor_setting(const char *var, int val)
{
    sensor_t *s = esp_camera_sensor_get();
    if (!s) return -1;

    // Find the matching entry in the command table
    const size_t table_size = sizeof(cmd_table) / sizeof(cmd_table[0]);
    for (size_t i = 0; i < table_size; i++) {
        if (strcmp(var, cmd_table[i].name) == 0) {
            return cmd_table[i].handler(s, val);
        }
    }
    ESP_LOGW(TAG, "Unknown setting: %s", var);
    return -1;
}

// ── HTTP camera parameter handler ───────────────────────────────────────────

/**
 * @brief HTTP camera parameter handler
 * 
 * Handles GET requests of the form /control?var=<name>&val=<value>
 * 
 * @param req HTTP request handle
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t cmd_handler(httpd_req_t *req)
{
    char *buf = NULL;
    char variable[32];
    char value[32];

    // Parse the GET parameters
    if (parse_get(req, &buf) != ESP_OK) return ESP_FAIL;
    if (httpd_query_key_value(buf, "var", variable, sizeof(variable)) != ESP_OK ||
        httpd_query_key_value(buf, "val", value, sizeof(value)) != ESP_OK) {
        free(buf);
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }
    free(buf);

    int val = atoi(value);
    ESP_LOGI(TAG, "%s = %d", variable, val);

    // Apply the setting
    int res = apply_sensor_setting(variable, val);
    if (res < 0) return httpd_resp_send_500(req);

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
}

// ── Status JSON builder ─────────────────────────────────────────────────────
// Shared by the HTTP and WebSocket handlers

/**
 * @brief Append a register value to the JSON buffer
 * @param p JSON buffer pointer
 * @param remaining Space left in the buffer
 * @param s Sensor object
 * @param reg Register address
 * @param mask Mask
 * @return Characters written, 0 on failure
 */
static int append_reg(char *p, size_t remaining, sensor_t *s, uint16_t reg, uint32_t mask)
{
    if (remaining < 32) return 0;  // Keep a minimum margin
    return snprintf(p, remaining, "\"0x%x\":%u,", reg, s->get_reg(s, reg, mask));
}

/**
 * @brief Build the camera status JSON
 * 
 * Builds a complete JSON with every camera parameter and sensor register info.
 * Called by both the HTTP and WebSocket handlers.
 * 
 * @param buf Output buffer
 * @param max_len Maximum buffer length
 * @return JSON string length, 0 on failure
 */
static int build_status_json_locked(char *buf, size_t max_len)
{
    sensor_t *s = esp_camera_sensor_get();
    if (!s) { buf[0] = '\0'; return 0; }

    char *p = buf;
    char *end = buf + max_len - 2;  // Room for }\0
    *p++ = '{';

    // Sensor-specific registers (skipped for small buffers to save space)
    if (max_len > 512) {
        if (s->id.PID == OV5640_PID || s->id.PID == OV3660_PID) {
            // OV5640/OV3660 sensor registers
            for (int reg = 0x3400; reg < 0x3406 && p < end; reg += 2) {
                size_t remaining = end - p;
                p += append_reg(p, remaining, s, reg, 0xFFF);
            }
            if (p < end) { size_t remaining = end - p; p += append_reg(p, remaining, s, 0x3406, 0xFF); }
            if (p < end) { size_t remaining = end - p; p += append_reg(p, remaining, s, 0x3500, 0xFFFF0); }
            if (p < end) { size_t remaining = end - p; p += append_reg(p, remaining, s, 0x3503, 0xFF); }
            if (p < end) { size_t remaining = end - p; p += append_reg(p, remaining, s, 0x350a, 0x3FF); }
            if (p < end) { size_t remaining = end - p; p += append_reg(p, remaining, s, 0x350c, 0xFFFF); }
            for (int reg = 0x5480; reg <= 0x5490 && p < end; reg++) {
                size_t remaining = end - p;
                p += append_reg(p, remaining, s, reg, 0xFF);
            }
            for (int reg = 0x5380; reg <= 0x538b && p < end; reg++) {
                size_t remaining = end - p;
                p += append_reg(p, remaining, s, reg, 0xFF);
            }
            for (int reg = 0x5580; reg < 0x558a && p < end; reg++) {
                size_t remaining = end - p;
                p += append_reg(p, remaining, s, reg, 0xFF);
            }
            if (p < end) { size_t remaining = end - p; p += append_reg(p, remaining, s, 0x558a, 0x1FF); }
        } else if (s->id.PID == OV2640_PID) {
            // OV2640 sensor registers
            if (p < end) { size_t remaining = end - p; p += append_reg(p, remaining, s, 0xd3, 0xFF); }
            if (p < end) { size_t remaining = end - p; p += append_reg(p, remaining, s, 0x111, 0xFF); }
            if (p < end) { size_t remaining = end - p; p += append_reg(p, remaining, s, 0x132, 0xFF); }
        }
    }

    // Common camera parameters
    if (p < end) p += snprintf(p, end - p, "\"PID\":%u,",              s->id.PID);        // Sensor PID
    if (p < end) p += snprintf(p, end - p, "\"xclk\":%u,",             s->xclk_freq_hz / 1000000);  // Clock frequency (MHz)
    if (p < end) p += snprintf(p, end - p, "\"pixformat\":%u,",        s->pixformat);     // Pixel format
    if (p < end) p += snprintf(p, end - p, "\"framesize\":%u,",        s->status.framesize);  // Frame size
    if (p < end) p += snprintf(p, end - p, "\"quality\":%u,",          s->status.quality);    // Image quality
    if (p < end) p += snprintf(p, end - p, "\"profile\":%d,",          current_profile(s));   // Matching profile, -1 = Custom
    if (p < end) p += snprintf(p, end - p, "\"brightness\":%d,",       s->status.brightness); // Brightness
    if (p < end) p += snprintf(p, end - p, "\"contrast\":%d,",         s->status.contrast);   // Contrast
    if (p < end) p += snprintf(p, end - p, "\"saturation\":%d,",       s->status.saturation); // Saturation
    if (p < end) p += snprintf(p, end - p, "\"sharpness\":%d,",        s->status.sharpness);  // Sharpness
    if (p < end) p += snprintf(p, end - p, "\"special_effect\":%u,",   s->status.special_effect);  // Special effect
    if (p < end) p += snprintf(p, end - p, "\"wb_mode\":%u,",          s->status.wb_mode);    // White balance mode
    if (p < end) p += snprintf(p, end - p, "\"awb\":%u,",              s->status.awb);        // Auto white balance
    if (p < end) p += snprintf(p, end - p, "\"awb_gain\":%u,",         s->status.awb_gain);   // AWB gain
    if (p < end) p += snprintf(p, end - p, "\"aec\":%u,",              s->status.aec);        // Auto exposure control
    if (p < end) p += snprintf(p, end - p, "\"aec2\":%u,",             s->status.aec2);       // AEC2 algorithm
    if (p < end) p += snprintf(p, end - p, "\"ae_level\":%d,",         s->status.ae_level);   // Exposure level
    if (p < end) p += snprintf(p, end - p, "\"aec_value\":%u,",        s->status.aec_value);  // Exposure value
    if (p < end) p += snprintf(p, end - p, "\"agc\":%u,",              s->status.agc);        // Auto gain control
    if (p < end) p += snprintf(p, end - p, "\"agc_gain\":%u,",         s->status.agc_gain);   // Gain value
    if (p < end) p += snprintf(p, end - p, "\"gainceiling\":%u,",      s->status.gainceiling); // Gain ceiling
    if (p < end) p += snprintf(p, end - p, "\"bpc\":%u,",              s->status.bpc);        // Black pixel correction
    if (p < end) p += snprintf(p, end - p, "\"wpc\":%u,",              s->status.wpc);        // White pixel correction
    if (p < end) p += snprintf(p, end - p, "\"raw_gma\":%u,",          s->status.raw_gma);    // Raw gamma
    if (p < end) p += snprintf(p, end - p, "\"lenc\":%u,",             s->status.lenc);       // Lens correction
    if (p < end) p += snprintf(p, end - p, "\"hmirror\":%u,",          s->status.hmirror);    // Horizontal mirror
    if (p < end) p += snprintf(p, end - p, "\"vflip\":%u,",            s->status.vflip);      // Vertical flip
    if (p < end) p += snprintf(p, end - p, "\"dcw\":%u,",              s->status.dcw);        // Downsize (DCW)
    if (p < end) p += snprintf(p, end - p, "\"colorbar\":%u",          s->status.colorbar);   // Color bar test

    // snprintf returns the length it wanted, so p can run past end. Writing the
    // closing brace there overflowed the caller's buffer (the status push used
    // 512 bytes for ~930 bytes of JSON); report "no status" instead.
    if (p >= end) {
        ESP_LOGW(TAG, "Status JSON needs more than %u bytes", (unsigned)max_len);
        buf[0] = '\0';
        return 0;
    }
    *p++ = '}';
    *p = '\0';
    return (int)(p - buf);
}

/**
 * @brief Build the status JSON while holding the camera lock
 *
 * The WebSocket status push calls this from the esp_timer task. If the camera
 * is being re-initialized, skip (return 0) instead of reading a sensor that is
 * being torn down; the next push picks up the new state.
 */
int build_status_json(char *buf, size_t max_len)
{
    if (!camera_lock || xSemaphoreTake(camera_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        buf[0] = '\0';
        return 0;
    }
    int len = build_status_json_locked(buf, max_len);
    xSemaphoreGive(camera_lock);
    return len;
}

// ── HTTP status handler ─────────────────────────────────────────────────────

/**
 * @brief HTTP status handler
 * 
 * Returns the camera status as JSON, with every parameter and sensor info.
 * 
 * @param req HTTP request handle
 * @return ESP_OK on success, ESP_FAIL on failure
 */
esp_err_t status_handler(httpd_req_t *req)
{
    static char json_response[1536];
    int len = build_status_json(json_response, sizeof(json_response));
    if (len == 0) return httpd_resp_send_500(req);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, json_response, len);
}

/**
 * @file camera_pins.h
 * @brief GPIO pin definitions for the ESP32-S3 and the GC2145 camera module
 *
 * Defines every hardware connection between the camera module and the
 * Goouuu-CAM board. Applies to the ESP32-S3 + GC2145 module pin mapping.
 */

// Camera power control pins (unused, set to -1)
#define PWDN_GPIO_NUM -1   // Camera power-down control (active low)
#define RESET_GPIO_NUM -1  // Camera reset control (active low)

// Camera clock and control pins
#define XCLK_GPIO_NUM 15   // Camera external clock input (14 MHz)
#define SIOD_GPIO_NUM 4    // SCCB data line (I2C SDA)
#define SIOC_GPIO_NUM 5    // SCCB clock line (I2C SCL)

// Camera 8-bit parallel data bus (D0-D7)
#define Y2_GPIO_NUM 11     // Data bit D0
#define Y3_GPIO_NUM 9      // Data bit D1
#define Y4_GPIO_NUM 8      // Data bit D2
#define Y5_GPIO_NUM 10     // Data bit D3
#define Y6_GPIO_NUM 12     // Data bit D4
#define Y7_GPIO_NUM 18     // Data bit D5
#define Y8_GPIO_NUM 17     // Data bit D6
#define Y9_GPIO_NUM 16     // Data bit D7

// Camera sync signal pins
#define VSYNC_GPIO_NUM 6   // Vertical sync (start of frame)
#define HREF_GPIO_NUM 7    // Horizontal reference (line valid)
#define PCLK_GPIO_NUM 13   // Pixel clock (data sampling clock)

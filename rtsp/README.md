# ESP32-S3-CAM RTSP server

Alternative firmware for the same Goouuu ESP32-S3-CAM board: streams the camera over RTSP to VLC, ffmpeg, an NVR or Home Assistant, instead of serving a web page. It is a separate PlatformIO project; flashing it replaces the web server firmware, and flashing the web server again puts that back.

Ported from [zhuhai-esp/ESP32-S3-Goouuu-Cam / Goouuu-CAM-RTSP](https://github.com/zhuhai-esp/ESP32-S3-Goouuu-Cam/tree/main/Goouuu-CAM-RTSP) (MIT License), translated to English. Upstream only does software JPEG for a GC2145; this port tries hardware JPEG first, so an OV3660 streams VGA JPEG straight from the sensor and a GC2145 still falls back to RGB565 + software JPEG at QVGA.

## Features

- RTSP video (MJPEG over RTP) on port 554, up to 5 clients, no authentication
- Hardware JPEG on the OV3660 (VGA, 20 MHz XCLK); software JPEG on the GC2145 (QVGA, 14 MHz)
- Adaptive quality: JPEG quality follows Wi-Fi RSSI and the measured frame rate, checked every 5 s
- WiFiManager provisioning, reboots after 30 s without Wi-Fi
- Task watchdog on the streaming task (10 s)
- Recovers from the library's client-disconnect race by resetting the RTSP server after 5 failed sends

## Build and flash

From this folder:

```bash
cd rtsp
pio run                     # build
pio run --target upload     # flash (use the TTL USB-C port)
pio device monitor          # serial log, 115200 baud
```

## First use

1. On first boot the LED blinks **blue** and the board opens an open setup network named `Goouuu-Cam-XXXX` (last 4 hex digits of the MAC; 180 s timeout, then reboot). This is a different name from the web server's `ESP32-CAM`.
2. Join it and pick your home network. Credentials saved by either firmware are reused, since both store them in the same place.
3. The serial log prints the stream address:

```
  >>> RTSP address: rtsp://10.0.0.20:554 <<<
```

4. Open that address in VLC (Media > Open Network Stream), or for example:

```bash
ffplay rtsp://10.0.0.20:554/
```

There is no mDNS in this firmware, so use the IP (reserving it in your router keeps it stable).

## Status LED

| Color | Meaning |
|-------|---------|
| Blue | Booting |
| Blinking blue | Wi-Fi setup portal open |
| Green | Connected, then streaming (brighter) |
| Blinking orange | Wi-Fi lost, reconnecting; reboots after 30 s |
| Blinking red | Error (camera or RTSP server failed); reboots |

## Settings

Everything tunable is in [src/config.h](src/config.h):

| Setting | Default | Meaning |
|---------|---------|---------|
| `CAMERA_JPEG_FRAME_SIZE` | `FRAMESIZE_VGA` | Resolution in hardware JPEG mode (OV3660) |
| `CAMERA_FRAME_SIZE` | `FRAMESIZE_QVGA` | Resolution in software JPEG mode (GC2145) |
| `CAMERA_PIXEL_FORMAT` | `0` (RGB565) | Raw format for the GC2145; `1` = YUV422, encodes faster |
| `QUALITY_MIN` / `QUALITY_MAX` | `8` / `31` | JPEG quality range used by adaptive quality (lower is better) |
| `TARGET_FPS` | `0` | Frame-rate cap, 0 = unlimited |
| `RTSP_MAX_CLIENTS` | `5` | Simultaneous viewers |
| `WIFI_RECONNECT_TIMEOUT` | `30` | Seconds offline before reboot |

## Layout

```
platformio.ini            Separate env; adds the rjsachse/ESP32-RTSPServer library
src/main.cpp              Wires the modules together, then deletes the Arduino loop task
src/config.h              All pins and tunables
src/camera_manager.*      Camera init (hardware JPEG first, raw fallback), software JPEG encoding
src/rtsp_stream.*         RTSP server and streaming task
src/network_quality.*     RSSI + FPS based quality recommendation
src/wifi_connector.*      WiFiManager provisioning and disconnect watchdog
src/led_controller.*      NeoPixel status colors and blinking
src/watchdog_manager.*    Task watchdog setup
src/device_info.*         Startup info printout
misc/merge.py             Optional post-build script that merges bootloader + app into one bin
```

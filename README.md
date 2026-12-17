# ESP32-S3-CAM WebServer

HTTP web control panel for the Goouuu ESP32-S3-CAM board (ESP32-S3 N16R8 with an OV3660 or GC2145 camera): live MJPEG streaming, snapshots, and camera tuning from the browser.

Ported from [zhuhai-esp/ESP32-S3-Goouuu-Cam / Goouuu-CAM-WebServer](https://github.com/zhuhai-esp/ESP32-S3-Goouuu-Cam/tree/main/Goouuu-CAM-WebServer) (MIT License), with comments, logs and the web UI translated from Chinese to English. Upstream targets the GC2145; this port also supports the OV3660 that ships on boards like the Aideepen "ESP32-S3-CAM N16R8" listing (Amazon ASIN B0H2TT5MRG).

## Features

- **MJPEG live stream** in the browser, with FPS readout
- **Web control panel** (Tailwind CSS via CDN, responsive for phone/desktop)
- **Snapshot** as JPEG from the panel, or as BMP from `/bmp` on port 81
- **Camera tuning**: resolution, quality, brightness, contrast, saturation, white balance, special effects
- **Sensor controls**: mirror, flip, auto exposure / gain / white balance
- **Wi-Fi info**: SSID, IP, signal strength
- **Device management**: reset defaults, remote reboot; settings persist in NVS
- **Register-level debug**: XCLK, PLL, window crop, register read/write
- **WebSocket** channel for live settings and status push (every 10 s, up to 4 clients)
- **mDNS**: reachable at `http://esp32cam.local`

## Hardware

| Part | Spec |
|------|------|
| Board | Goouuu ESP32-S3-CAM (ESP32-S3-N16R8 module, CH340C, dual USB-C, microSD slot) |
| Camera | OV3660 (3 MP, hardware JPEG) or GC2145 (2 MP, no JPEG), DVP |
| Flash | 16 MB |
| PSRAM | 8 MB (OPI) |
| Status LED | WS2812 on GPIO 48 |
| Antenna | On-board by default; the u.FL connector needs a resistor moved to use it |

Pin map: [src/camera_pins.h](src/camera_pins.h). Schematic and pinout images are in [docs/](docs/).

### Camera modes

The firmware detects the sensor at boot ([src/camera_setup.cpp](src/camera_setup.cpp)):

| Sensor | Pixel format | Default resolution | XCLK | Max resolution |
|--------|--------------|--------------------|------|----------------|
| OV3660 | JPEG (hardware) | 640x480 (VGA) | 20 MHz | 2048x1536 (QXGA) |
| GC2145 | RGB565, JPEG encoded in software | 320x240 (QVGA) | 14 MHz | 1600x1200 (UXGA) |

Large resolutions only fit in PSRAM in JPEG mode. If a resolution or format change fails, the camera falls back to the previous one.

## Build and flash

Requires [PlatformIO](https://platformio.org/) (VS Code extension or CLI).

```bash
pio run                     # build
pio run --target upload     # flash
pio device monitor          # serial log, 115200 baud
```

## First use

1. On boot the LED turns **red** and the board opens a Wi-Fi setup AP named `ESP32-CAM` (WiFiManager, 180 s timeout, then reboot).
2. Join it and pick your home network.
3. LED turns **green** once connected; the IP is printed on serial.
4. Open `http://<device-ip>/` or `http://esp32cam.local/`.

### Panel controls

| Control | Action |
|---------|--------|
| Start / `S` | Start MJPEG stream |
| Stop / `X` | Stop stream |
| Capture / `C` | Take a snapshot and preview it |
| Reset Defaults | Restore default camera settings |
| Reboot | Restart the device |
| `Esc` | Close the preview |

## API

### HTTP, port 80 (control)

| Endpoint | Description |
|----------|-------------|
| `/` | Control panel HTML |
| `/status` | Camera status JSON |
| `/wifi` | Wi-Fi info JSON |
| `/control?var=<name>&val=<n>` | Set a camera parameter |
| `/restart` | Reboot |
| `/xclk?xclk=14` | Set XCLK (MHz) |
| `/reg?reg=0xXX&mask=0xXX&val=0xXX` | Write a sensor register |
| `/greg?reg=0xXX&mask=0xXX` | Read a sensor register |
| `/pll?bypass=0&mul=...` | Configure PLL |
| `/resolution?sx=...&sy=...` | Configure window crop |
| `/ws` | WebSocket |

### HTTP, port 81 (frames)

| Endpoint | Description |
|----------|-------------|
| `/stream` | MJPEG stream |
| `/capture` | Single JPEG |
| `/bmp` | Single BMP |

Streaming runs on its own server so a long-lived stream never blocks the control panel.

### WebSocket messages

Client → server:
```json
{"cmd":"set","var":"brightness","val":1}
{"cmd":"get_status"}
{"cmd":"get_wifi"}
{"cmd":"restart"}
```

Server → client:
```json
{"type":"status","data":{...}}
{"type":"wifi","ssid":"...","ip":"...","rssi":-50,"quality":100,"mac":"..."}
{"type":"ack","var":"brightness","val":1,"ok":true}
{"type":"update","status":{...},"wifi":{...}}
{"type":"restarting"}
```

## Layout

```
platformio.ini        PlatformIO config (embeds src/index.html into the firmware)
src/main.cpp          Entry point: LED, camera init, WiFiManager, server start
src/camera_setup.cpp  Camera config: OV3660 JPEG first, GC2145 RGB565 fallback
src/camera_httpd.h    Shared declarations
src/camera_pins.h     Camera pin map
src/httpd_common.cpp  FPS filter, query parsing, JPEG chunk callback, port-81 server
src/httpd_server.cpp  Port-80 server, routes, /restart, /wifi, mDNS
src/httpd_capture.cpp JPEG and BMP capture
src/httpd_stream.cpp  MJPEG streaming
src/httpd_control.cpp Table-driven parameter setters, status JSON, GC2145 register patches
src/httpd_debug.cpp   Register / XCLK / PLL / window endpoints
src/httpd_ws.cpp      WebSocket handler, status push, NVS settings
src/index.html        Front end
misc/merge.py         Optional post-build script that merges bootloader + app into one bin
docs/                 Schematic and pinouts
```

## Notes

- The GC2145 has no hardware JPEG; frames are captured as RGB565 and encoded in software (`frame2jpg`), so expect modest frame rates at higher resolutions. The OV3660 streams JPEG straight from the sensor.
- The stock esp32-camera GC2145 driver stubs most image controls; `httpd_control.cpp` implements brightness, contrast, saturation, effects, AWB/AEC/AGC directly via SCCB registers.

## License

MIT, as the upstream project.

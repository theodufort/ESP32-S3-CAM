# ESP32-S3-CAM WebServer

HTTP web control panel for the Goouuu ESP32-S3-CAM board (ESP32-S3 N16R8 with an OV3660 or GC2145 camera): live MJPEG streaming, snapshots, and camera tuning from the browser.

Ported from [zhuhai-esp/ESP32-S3-Goouuu-Cam / Goouuu-CAM-WebServer](https://github.com/zhuhai-esp/ESP32-S3-Goouuu-Cam/tree/main/Goouuu-CAM-WebServer) (MIT License), with comments, logs and the web UI translated from Chinese to English. Upstream targets the GC2145; this port also supports the OV3660 that ships on boards like the Aideepen "ESP32-S3-CAM N16R8" listing (Amazon ASIN B0H2TT5MRG).

## Features

- **MJPEG live stream** in the browser, with the frame rate and frame size measured on the board
- **Web control panel** (Tailwind CSS via CDN, responsive for phone/desktop)
- **Snapshot** as JPEG from the panel, or as BMP from `/bmp` on port 81
- **Camera tuning**: resolution, quality, brightness, contrast, saturation, white balance, special effects
- **Sensor controls**: mirror, flip, auto exposure / gain / white balance
- **Wi-Fi info**: SSID, IP, signal strength
- **Device management**: reset defaults, remote reboot; settings persist in NVS
- **Register-level debug**: XCLK, PLL, window crop, register read/write
- **WebSocket** channel for live settings and status push (every 10 s, up to 4 clients)
- **mDNS**: reachable at `http://esp32cam.local`
- **Wi-Fi diagnostics** on the serial log: signal strength, disconnect reasons, auto-reboot after 10 minutes offline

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

The board has two USB-C ports. Use **TTL** (the CH340C USB-serial chip) for flashing and the serial log: it resets the board into download mode automatically. **OTG** is the ESP32-S3's native USB; uploads there only work after you hold BOOT, tap RST and release BOOT, and the firmware's serial log is not printed on it.

## First use

1. On boot the LED turns **red** and the board opens a Wi-Fi setup AP named `ESP32-CAM` (WiFiManager, 180 s timeout, then reboot).
2. Join it and pick your home network.
3. LED turns **green** once connected; the IP is printed on serial.
4. Open `http://<device-ip>/` or `http://esp32cam.local/`.

Wi-Fi credentials are kept in flash, so later boots connect directly. Reserving the board's IP in your router keeps the address stable, which helps if `esp32cam.local` does not resolve on your computer.

### Status LED

The large square WS2812 LED shows the firmware's state (the small red LED is just power):

| Color | Meaning |
|-------|---------|
| Red | Wi-Fi setup portal open (`ESP32-CAM` network), or camera init failed |
| Green | Connected to Wi-Fi |
| Amber | Wi-Fi link lost; reconnecting automatically, reboots after 10 minutes offline |

The WS2812 keeps its last color while the chip is in download mode or held in reset, so a color seen right after flashing may be stale.

### Profiles

The **Profile** menu at the top of Image Settings sets resolution, pixel format and JPEG quality in one step (one camera restart), and is remembered across reboots:

| Profile | OV3660 (JPEG) | GC2145 (RGB565) | Frame rate (OV3660, indoors) |
|---------|---------------|-----------------|------------------------------|
| Speed | 320x240, quality 12 | 240x176 | ~25 fps |
| Balanced (default) | 640x480, quality 12 | 320x240 | ~16 fps |
| Quality | 1280x720, quality 10 | 640x480 | ~10 fps |

Changing resolution, format or quality by hand shows **Custom**. Resolution is what sets the frame rate; the quality slider makes little difference below 800x600. Dim light lowers every figure, because the sensor lengthens its exposure.

On the OV3660, keep the pixel format on **JPEG**: the sensor compresses each frame itself. RGB565 frames are compressed by the ESP32 in software, which is 3 to 5 times slower at the same resolution (320x240: ~9 fps against ~24 fps).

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
| `/fps` | Live stream rate: `{"fps":17.9,"frame_bytes":10280,"streaming":true}`; `fps` is 0 when no frame went out in the last 2 s |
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

Streaming runs on its own server so a long-lived stream never blocks the control panel. The port-81 server handles one request at a time, so `/capture` and `/bmp` wait while a stream is open.

Changing `framesize` or `pixformat` re-initializes the camera: any open `/stream` connection is closed, and the client should reconnect (the panel does this automatically). `/fps` lives on port 80 because browsers fire the `<img>` load event only for the first MJPEG frame, so a page cannot count frames itself.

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

## Serial log

At 115200 baud on the TTL port, besides the boot and WiFiManager messages:

```
Wi-Fi scan: AP 38:AD:2B:2C:99:E8 at -52 dBm on channel 6
Wi-Fi scan: 'mynet' at -52 dBm on channel 6 (7 networks visible)
Wi-Fi connected: IP 10.0.0.20, AP 38:AD:2B:2C:99:E8, RSSI -52 dBm, channel 6
Camera ready! Open 'http://10.0.0.20' or 'http://esp32cam.local' to connect
Wi-Fi RSSI -53 dBm                                    (once a minute)
Wi-Fi disconnected: reason 200 (BEACON_TIMEOUT), last RSSI -88 dBm
```

The board joins the strongest access point with the saved network name (`Wi-Fi scan: AP ...` lines list them, and `Wi-Fi connected` names the one it picked). With a mesh or an extender, letting the radio choose could land it on a distant node, at around a third of the frame rate. Transmit power is set to 15 dBm, as at full power this board often fails to join when it sits close to the router.

Useful disconnect reasons: `NO_AP_FOUND` (out of range or router off), `BEACON_TIMEOUT` (signal lost), `AUTH_FAIL` / `4WAY_HANDSHAKE_TIMEOUT` (wrong password or a marginal link). A very strong signal (around -20 dBm, board right next to the router) can also cause failed handshakes; moving the board a meter or two away helps.

## Layout

```
platformio.ini        PlatformIO config (embeds src/index.html into the firmware)
src/main.cpp          Entry point: LED, camera init, WiFiManager, Wi-Fi logging and watchdog
src/camera_setup.cpp  Camera config: OV3660 JPEG first, GC2145 RGB565 fallback
src/camera_httpd.h    Shared declarations
src/camera_pins.h     Camera pin map
src/httpd_common.cpp  FPS filter, query parsing, JPEG chunk callback, port-81 server
src/httpd_server.cpp  Port-80 server, routes, /restart, /wifi, mDNS
src/httpd_capture.cpp JPEG and BMP capture
src/httpd_stream.cpp  MJPEG streaming, /fps stats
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

## RTSP firmware

[rtsp/](rtsp/) is a separate firmware for the same board that streams over RTSP (`rtsp://<device-ip>:554/`) for VLC, ffmpeg or an NVR, without the web panel. Build and flash it from that folder with `pio run -t upload`; see [rtsp/README.md](rtsp/README.md).

The RTSP firmware is inspired by and ported from [zhuhai-esp/ESP32-S3-Goouuu-Cam / Goouuu-CAM-RTSP](https://github.com/zhuhai-esp/ESP32-S3-Goouuu-Cam/tree/main/Goouuu-CAM-RTSP) (MIT License).

## License

MIT, as the upstream projects.

# ESP32-CAM RTSP frame source

Firmware for an AI-Thinker ESP32-CAM (OV2640). The board captures VGA JPEG
frames and publishes them over RTSP. Everything else — detection, landmarks,
quality gating, matching, liveness, the authorization decision — stays on
the laptop. The board holds no templates and drives no relay.

## Layout

| File | Responsibility |
|------|----------------|
| `src/main.cpp` | Boot state machine: join stored network, else raise the setup AP |
| `src/camera.{h,cpp}` | OV2640 bring-up at 640x480 |
| `src/camera_pins.h` | AI-Thinker pin map |
| `src/provisioning.{h,cpp}` | Credential storage in NVS, WiFi join, setup AP |
| `src/http_api.{h,cpp}` | Control server on port 80 |
| `src/rtsp_service.{h,cpp}` | RTSP server on port 8554 |

## Build and flash

```bash
cd firmware/esp32cam_rtsp
cp include/secrets.example.h include/secrets.h   # first time only
pio run
pio run -t upload --upload-port /dev/ttyUSB0
```

`include/secrets.h` is gitignored and must never be committed. Set
`CONTROL_TOKEN` in it before flashing:

```bash
head -c 24 /dev/urandom | base64 | tr -d '=+/' | cut -c1-24
```

Leave `DEFAULT_WIFI_SSID` and `DEFAULT_WIFI_PASSWORD` empty. Anything defined
there is compiled into `firmware.bin` as plaintext — `strings firmware.bin`
finds it immediately — and provisioning over the setup AP keeps the credentials
in NVS instead.

The AI-Thinker board has no USB. Flashing needs a USB-TTL adapter (or the MB
baseboard) with **IO0 tied to GND** while the board resets. Adapters that drive
DTR/RTS do this automatically; otherwise short IO0 to GND, tap RESET, upload,
then remove the jumper and reset again.

Serial log at 115200 baud:

```bash
pio device monitor -p /dev/ttyUSB0 -b 115200
```

## Boot behaviour

```
boot
 ├─ credentials in NVS, else the build-time defaults from secrets.h
 │    ├─ join succeeds → HTTP control server + RTSP server
 │    └─ join fails    → fall through to the setup AP
 └─ setup AP "ESP32CAM-Setup" on 192.168.4.1, waiting for POST /provision
```

The build-time defaults apply only to a board that has never been provisioned.
After `POST /forget` they are suppressed, so a wipe is not undone by the next
reboot.

A successful `/provision` does **not** reboot. The board keeps the station
connection it just proved works, closes the AP, and starts streaming — so the
IP already returned to the laptop stays valid.

## Control API (port 80)

What the server accepts depends on which interface it came up on. Over the
**setup AP** everything below is open. Over the **station link** — the LAN —
`/provision` is refused outright and `/forget` needs a token.

| Endpoint | Body | Setup AP | Station link |
|----------|------|----------|--------------|
| `GET /` | — | HTML provisioning form, for setup from a phone | short page explaining the board is already networked |
| `GET /status` | — | `{"status","connected","ssid","ip","rtsp","streaming","rssi","heap"}` | same |
| `POST /provision` | form fields `ssid`, `password` | `{"status":"connected","ip","rtsp"}` or `{"status":"error","reason"}` | **403**, radio untouched |
| `POST /forget` | header `X-Control-Token` | `{"status":"forgotten"}`, then reboots into the setup AP | same, or **401** without a matching token |

The WiFi password is accepted but never echoed back and never logged.

`/provision` is closed on the LAN because it is a way to steal the camera:
anyone who can reach port 80 could move the board onto their own access point
and receive the stream there, and the choice persists to NVS. Naming a network
that does not exist is just as bad in the other direction — the board spends
15 s failing to join and drops off the LAN. Refusing before touching the radio
avoids both. It reopens only when the board next comes up on the setup AP.

`/forget` exists because GPIO0 — the usual "hold to reset" pin — is the camera
XCLK line on this board, and pulling it low at boot enters the ROM bootloader
instead of the application. There is no physical reset button available. It has
to stay reachable on the LAN, since it is the only way to move a working board
to another router, so instead of closing it the firmware requires
`CONTROL_TOKEN` from `secrets.h` in an `X-Control-Token` header. Over the setup
AP no token is asked for: nothing is stored there yet to protect, and the phone
form cannot send a header.

```bash
curl -X POST -H "X-Control-Token: $FACE_ACCESS_BOARD_TOKEN" http://<ip>/forget
```

Provisioning over the setup AP is plain HTTP on an isolated WPA2 link that
exists only during setup. Keep the board and the laptop on a private VLAN or
LAN afterwards, as `docs/SECURITY.md` requires; never expose port 8554 or port
80 to the Internet.

## Using the stream

```bash
export FACE_ACCESS_CAMERA_SOURCE='rtsp://<ip>:8554/mjpeg/1'
.venv/bin/face-access --config config.yaml run --preview
```

Or set `camera.source` in `config.yaml` to the same URL and `camera.width`
/`camera.height` to 640/480.

## Measured behaviour

Bench run against a laptop on the same 2.4 GHz LAN, RSSI −41:

| Metric | Value |
|--------|-------|
| Resolution | 640x480 |
| Throughput | 11.6 fps over 30 s, 354 reads, 0 failures |
| Distinct frames | 354 of 354 — the decoder never repeats a buffer |
| Read latency | median 78 ms, p95 107 ms |
| Reconnects | 3 of 3 clean; a dropped client is accepted again immediately |
| RAM / flash | 21.9% / 34.3% |

Measure it yourself over at least 30 s. Short windows read high because the
handshake and the first buffered frames skew a small sample.

Frame pacing is `kFrameIntervalMs` in `rtsp_service.cpp` (80 ms). Lowering it
raises the ceiling but the radio, not the encoder, is the limit — past roughly
15 fps the board drops packets instead of delivering more usable frames.

## Known limits

- One RTSP client at a time. While a session is live the listener is not
  serviced, so a second viewer waits in the backlog. That matches the design:
  one laptop consumes the stream.
- No PAD/anti-spoofing on the board. A stream is only pixels; liveness stays a
  laptop concern, and per `docs/SECURITY.md` the pose challenge is not a
  substitute for ISO/IEC 30107 evaluation.
- Brownout resets almost always mean the 5V supply sags. The OV2640 draws hard
  during capture; use a supply good for 500 mA, not a USB-TTL adapter's 3V3 pin.

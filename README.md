# Glyph C5 Machine Health Monitor

A low-cost, wireless condition monitor for rotating machinery. An **ESP32-C5 (Glyph C5)** measures vibration, temperature and shaft speed, finds the dominant vibration frequency with an on-board FFT, and streams the results over WiFi to a live browser dashboard. Configurable thresholds drive status LEDs and an optional automatic shutdown output.

<!-- >> **Status:** working prototype. Not a certified safety device (see [Current limitations](#current-limitations)).
-->

![Enclosed Glyph C5 monitor](images/enclosed.jpeg)

---

## Table of contents

1. [Problem statement](#problem-statement)
2. [Target users](#target-users)
3. [Features](#features)
4. [How it works](#how-it-works)
5. [Hardware: BOM and wiring](#hardware-bom-and-wiring)
6. [PCB design files](#pcb-design-files)
7. [Enclosure (CAD)](#enclosure-cad)
8. [Build and flash instructions](#build-and-flash-instructions)
9. [Firmware generation (FirmGen)](#firmware-generation-firmgen)
10. [Using the dashboard](#using-the-dashboard)
11. [Configuration and commands](#configuration-and-commands)
12. [Data format](#data-format)
13. [Project gallery](#project-gallery)
14. [Troubleshooting](#troubleshooting)
15. [Current limitations](#current-limitations)
16. [Future scope](#future-scope)
17. [Repository layout](#repository-layout)
18. [License](#license)

---

## Problem statement

Motors, fans, pumps and similar machines usually show trouble before they fail: bearings wear and change the vibration frequency, overloaded machines run hot, and speed drifts or overshoots. Professional vibration analysers and condition-monitoring systems cover this well, but they are expensive and often closed, which puts them out of reach for small workshops, labs, classrooms and hobby projects. Without any monitoring, faults are found only after the machine breaks.

This project shows that a few inexpensive sensors and one WiFi-capable microcontroller are enough to:

- measure **vibration, temperature and speed** at the same time,
- extract the **dominant vibration frequency** instead of a raw accelerometer number,
- show it **live on any device with a browser**, with no cloud account or app,
- raise **warnings and trigger a shutdown output** when user-defined limits are crossed.

## Target users

- **Students and educators**: a hands-on example of sensors, FFT, RTOS tasks and WebSockets on one board.
- **Makers and hobbyists**: monitoring for workshop tools, 3D-printer fans, homemade rigs and test benches.
- **Small workshops and labs**: a first-level monitor for motors and pumps where an industrial system is not justified.
- **Prototyping and R&D teams**: a base for predictive-maintenance experiments and data collection.

## Features

- **Vibration analysis**: 3-axis accelerometer samples at a configurable rate (default 1 kHz) and 512-point FFT, reporting dominant frequency (Hz) and amplitude (g).
- **Temperature**: BMP280 reading in °C.
- **Speed and direction**: RPM and rotation direction from a quadrature encoder (HW-040).
- **Live dashboard**: single HTML file ([`Code/Glyph_C5_WiFi_Dashboard.html`](Code/Glyph_C5_WiFi_Dashboard.html)), no server or build step, connects over WebSocket.
- **User-defined thresholds**: up to 5 per quantity (vibration, temperature, RPM), each with a level (`info`, `warn`, `crit`), a message and an optional shutdown flag.
- **Status LEDs**: green = normal, red + green = warning, red = critical, blinking red = shutdown active.
- **Shutdown output**: automatic when a shutdown threshold is exceeded, or manual from the dashboard.
- **Persistent settings**: thresholds and FFT settings are stored in flash and survive reboots.
- **Self-recovering network**: tries your WiFi first and falls back to its own access point (`Glyph-C5`) if that fails.

## How it works

```
 MPU6050 ──┐                        ┌── FFT task (priority 2) ───────────────┐
 BMP280  ──┼── I2C (GPIO4/5) ───────┤  512 samples @ fs → mean removal →     │
           │                        │  Hamming window → FFT → peak search →  │
 Encoder ──┘── GPIO9/10 interrupts   │  parabolic interpolation → read BMP280 │
                     │              └────────────────────────────────────────┘
                     ▼                               │ latest f, amp, temp
              loop(): RPM every 250 ms   ──►  every 500 ms: check thresholds,
                                              update LEDs / shutdown pin,
                                              broadcast JSON on WebSocket :81
                                                         │
                                                         ▼
                                            Dashboard HTML (browser)
```

Key points:

- **One task owns the I2C bus.** The FFT task reads the MPU6050 and, between FFT windows, the BMP280. This avoids bus contention with `loop()`.
- **Vibration signal:** the magnitude of the 3-axis acceleration vector (±8 g range), with the average (gravity) removed before the FFT.
- **Frequency resolution:** `fs / 512` (about 1.95 Hz at 1 kHz). The peak is refined by parabolic interpolation.
- **Search band:** `fmin` to `fmax` (default 5 to 400 Hz, limited to fs/2).
- **Update rate:** the FFT result refreshes about every 0.6 to 1 s. Data is broadcast every 0.5 s.
- **Thresholds are compared against:** dominant frequency (Hz) for vibration, °C for temperature, and absolute RPM for speed.

## Hardware: BOM and wiring

### Bill of materials

| Qty | Part | Notes |
|----:|------|-------|
| 1 | ESP32-C5 board (Glyph C5) | 3.3 V logic |
| 1 | MPU6050 breakout (e.g. GY-521) | I2C address `0x68` (AD0 low) |
| 1 | BMP280 breakout | I2C address `0x77` (falls back to `0x76`). Use a 3.3 V module |
| 1 | HW-040 rotary encoder module | 80 counts per revolution as configured (`ENC_COUNTS_PER_REV`) |
| 1 | Red LED + 1 green LED | Wired active-low (see below) |
| 2 | Resistors for the LEDs | about 330 Ω to 1 kΩ |
| 1 | Relay / MOSFET driver or similar | Optional load-side device for the shutdown output |
| 1 | Pull-down resistor (about 10 kΩ) | Optional, keeps the shutdown pin low during boot |
| - | Breadboard / PCB, jumper wires, USB cable | A custom PCB is provided in [`PCB/`](PCB/) |

### Wiring

| Signal | ESP32-C5 pin | Connects to |
|--------|-------------|-------------|
| I2C SDA | GPIO 5 | MPU6050 SDA and BMP280 SDA |
| I2C SCL | GPIO 4 | MPU6050 SCL and BMP280 SCL |
| Encoder A (CLK) | GPIO 9 | HW-040 CLK (internal pull-up enabled) |
| Encoder B (DT) | GPIO 10 | HW-040 DT (internal pull-up enabled) |
| LED A (red) | GPIO 15 | LED cathode; anode to 3V3 through a resistor |
| LED B (green) | GPIO 8 | LED cathode; anode to 3V3 through a resistor |
| Shutdown output | GPIO 7 | Driver input. **HIGH = shutdown active** |
| Power | 3V3 and GND | VCC and GND of all modules |

Notes:

- Both I2C sensors share the same two wires at 400 kHz. Most breakout boards already include the pull-up resistors.
- The LEDs are active-low: the pin is driven LOW to light the LED. If you wire LEDs from the pin to GND instead, invert the logic in `setLed()`.
- Check your board's pinout before reusing these pins elsewhere: some ESP32 GPIOs are boot-strapping pins, and the shutdown output should stay in a safe state while the chip boots.
- Mount the MPU6050 rigidly on the machine. A loose sensor measures its own movement.

See the [schematic](PCB/schematic.jpeg) for the complete circuit.

## PCB design files

| File | Description |
|------|-------------|
| [`PCB/schematic.jpeg`](PCB/schematic.jpeg) | Circuit schematic |
| [`PCB/pcb.jpeg`](PCB/pcb.jpeg) | PCB layout |
| [`PCB/3dview.jpeg`](PCB/3dview.jpeg) | 3D render of the board |
| [`PCB/PCB.zip`](PCB/PCB.zip) | Full PCB project / manufacturing files (download) |

<table>
  <tr>
    <td align="center"><img src="PCB/schematic.jpeg" alt="Schematic" width="300"><br><sub>Schematic</sub></td>
    <td align="center"><img src="PCB/pcb.jpeg" alt="PCB layout" width="300"><br><sub>PCB layout</sub></td>
    <td align="center"><img src="PCB/3dview.jpeg" alt="PCB 3D view" width="300"><br><sub>3D view</sub></td>
  </tr>
</table>

## Enclosure (CAD)

| File | Description |
|------|-------------|
| [`CAD/enclosure-Laser cut.svg`](CAD/enclosure-Laser%20cut.svg) | Laser-cut enclosure drawing (SVG) |
| [`CAD/Box assembly viewer.html`](CAD/Box%20assembly%20viewer.html) | Interactive box assembly viewer. Download and open in a browser |

![Laser-cut enclosure drawing](CAD/enclosure-Laser%20cut.svg)

## Build and flash instructions

**Requirements**

- Arduino IDE 2.x
- **esp32 by Espressif** board package with ESP32-C5 support (install from Boards Manager and use a recent version)
- Libraries (Library Manager):
  - `ArduinoJson` **v7**
  - `arduinoFFT` **v2.x**
  - `Adafruit BMP280 Library` (also installs `Adafruit Unified Sensor` and `Adafruit BusIO`)
  - `WebSockets` by Markus Sattler (Links2004)

**Steps**

1. Clone the repository and open [`Code/firmware.ino`](Code/firmware.ino). The Arduino IDE requires the `.ino` file to sit in a folder with the same name, so copy it into a folder named `firmware` (or rename the `Code` folder) before opening it.
2. Edit the WiFi settings at the top of the sketch:
   ```cpp
   const char* WIFI_SSID = "your-network";
   const char* WIFI_PASS = "your-password";
   ```
   Do not commit real credentials to a public repository.
3. Select **Tools → Board → ESP32C5 Dev Module** (or the Glyph C5 entry if your package has one).
4. If your board uses its native USB port for serial, set **Tools → USB CDC On Boot → Enabled**.
5. Select the correct port and click **Upload**.
6. Open **Serial Monitor** at **115200 baud** and press the reset button. You should see:
   ```
   === BOOT === reset reason code: 1 ...
   I2C started
   MPU6050 WHO_AM_I: read 0x68
   BMP280: OK
   Connecting to WiFi...
   WiFi IP: 192.168.x.x
   Glyph C5 WiFi/WebSocket monitor ready.
   Freq: ... Hz | Amp: ... g | Temp: ... C | RPM: ... | WS clients: 0
   ```
7. If WiFi fails, the board starts its own network `Glyph-C5` and prints `AP IP: 192.168.4.1`. Join that network from your PC or phone, using the password defined in the sketch (`AP_PASS`).

![Assembled and soldered PCB](images/pcbsoldered.jpeg)

## Firmware generation (FirmGen)

The [`FirmGen/`](FirmGen/) folder holds the exported chat conversations used to develop the firmware and dashboard. They record the prompts, design decisions and iterations behind [`Code/firmware.ino`](Code/firmware.ino) and [`Code/Glyph_C5_WiFi_Dashboard.html`](Code/Glyph_C5_WiFi_Dashboard.html), and are included for reference and reproducibility.

| File | Description |
|------|-------------|
| [`chat-3351980d-af09-4f74-9a2d-b298171ba591.html`](FirmGen/chat-3351980d-af09-4f74-9a2d-b298171ba591.html) | Chat log 1 |
| [`chat-4c671107-527e-4928-bdd9-a5d5c01b57ad.html`](FirmGen/chat-4c671107-527e-4928-bdd9-a5d5c01b57ad.html) | Chat log 2 |
| [`chat-9af37597-0650-46f0-8de5-b8186ee517ac.html`](FirmGen/chat-9af37597-0650-46f0-8de5-b8186ee517ac.html) | Chat log 3 |

The chats are standalone HTML exports. GitHub shows HTML files as source code, so download a file and open it in a browser to read it.

## Using the dashboard

1. Make sure your PC or phone is on the **same network** as the board (or on the `Glyph-C5` network).
2. Open [`Code/Glyph_C5_WiFi_Dashboard.html`](Code/Glyph_C5_WiFi_Dashboard.html) in a browser (download the file first if you are viewing it on GitHub). Opening the local file directly, or serving it over plain `http://`, works. A page served over `https://` is blocked from making `ws://` connections.
3. Choose **WiFi (WebSocket)**, enter the IP address printed on the serial monitor, and press **Connect**.
4. The cards show live vibration frequency, temperature and RPM with history graphs. Thresholds, FFT settings and the shutdown/release buttons are in the settings panel.
5. Use the **Demo** mode to try the interface without hardware.

![Web dashboard](images/webinterface.jpeg)

> The dashboard page still lists a Bluetooth option from an earlier version. The current firmware does not include BLE, so use WiFi.

## Configuration and commands

Settings are edited from the dashboard and saved to flash. Defaults in the sketch:

| Setting | Default |
|---------|---------|
| Sample rate `fs` | 1000 Hz (100 to 2000) |
| Frequency band `fmin` / `fmax` | 5 Hz / 400 Hz |
| Vibration thresholds (dominant frequency) | 20 info, 60 warn, 120 crit + shutdown |
| Temperature thresholds | 40 °C info, 60 °C warn, 80 °C crit + shutdown |
| RPM thresholds | 1500 warn, 2500 crit + shutdown |

WebSocket commands (JSON text frames to port 81):

| Command | Effect |
|---------|--------|
| `{"cmd":"get_cfg"}` | Returns the current configuration |
| `{"cmd":"set_cfg", ...}` / `{"cmd":"set_fft", ...}` | Applies and saves settings |
| `{"cmd":"shutdown"}` | Drives the shutdown output HIGH |
| `{"cmd":"release"}` | Releases the shutdown output |

## Data format

The board broadcasts this message twice per second:

```json
{"t":"d","f":42.8,"a":0.012,"T":27.4,"r":1480,"dir":1,"off":false,"mpu":true,"bmp":true}
```

| Key | Meaning |
|-----|---------|
| `f` | Dominant vibration frequency (Hz) |
| `a` | Amplitude at that frequency (g) |
| `T` | Temperature (°C) |
| `r` | RPM (signed) and `dir` direction (-1, 0, 1) |
| `off` | Shutdown currently active |
| `mpu`, `bmp` | Sensor health flags |

## Project gallery

| | |
|---|---|
| ![Enclosed unit](images/enclosed.jpeg)<br><sub>Finished unit in its enclosure</sub> | ![Soldered PCB](images/pcbsoldered.jpeg)<br><sub>Soldered PCB</sub> |
| ![Bench testing](images/testing.jpeg)<br><sub>Bench testing</sub> | ![Web interface](images/webinterface.jpeg)<br><sub>Live web dashboard</sub> |
| ![Web interface during testing](images/web%20interface%20test.jpeg)<br><sub>Dashboard during a test run</sub> | |

## Troubleshooting

| Symptom | Likely cause and fix |
|---------|----------------------|
| Nothing on the serial monitor | Enable **USB CDC On Boot**, set 115200 baud, press reset after opening the monitor |
| `MPU6050 ... FAILED` or `BMP280: NOT FOUND` | Check SDA/SCL wiring, 3.3 V power, and the I2C address |
| Dashboard says connection timed out | Wrong IP. Use the address printed on the serial monitor (`WiFi IP:` or `AP IP:`). Make sure the device is on the same network |
| Works on PC, not on phone | Open the file in a real browser (not a chat or file-viewer preview), disable mobile data if on the `Glyph-C5` network, and check for router client isolation |
| Frequency jumps randomly, amplitude about 0.001 g | Machine is at rest. This is the sensor noise floor; real vibration gives a steady peak with a larger amplitude |
| Temperature reads high | The BMP280 is self-heating or sitting near the ESP32. Move it away from heat sources |

## Current limitations

- **Vibration thresholds use dominant frequency, not amplitude.** Many fault levels are better expressed as vibration amplitude or RMS velocity; this is a design choice that should be revisited.
- **Single combined signal.** The FFT runs on the magnitude of the 3-axis vector, not on each axis. This hides direction and can create harmonic artefacts when the vibration is perpendicular to gravity.
- **Software-timed sampling.** The MPU6050 is polled in a timed loop, not read through its FIFO or data-ready interrupt, so WiFi activity can add small timing jitter. The sensor's internal low-pass filter is disabled, so there is no proper anti-aliasing filter and the accelerometer's bandwidth is limited to roughly 260 Hz.
- **Slow update rate.** A 512-sample window means about 0.5 s of data per result, and the FFT uses double precision in software on a core without a hardware double FPU.
- **Temperature is not machine temperature.** The BMP280 measures the air around the sensor, not the motor or bearing surface.
- **RPM from an encoder module.** Suitable for bench demos; resolution is coarse at low speed and it needs mechanical coupling to the shaft.
- **No security.** The WebSocket is unauthenticated and unencrypted: anyone on the network can read data, change thresholds, or trigger or release the shutdown output. WiFi credentials are hard-coded in the sketch.
- **Shutdown is not fail-safe.** The shutdown state is not saved across reboots and nothing acts if the ESP32 hangs. It must not be the only protection for a machine.
- **Dashboard is a separate file.** It is not served by the board and must be opened from a computer or phone; its Bluetooth option is unused.
- **No data logging or history** beyond the live graphs in the browser, and no time stamps.
- **Limited network recovery.** The access-point fallback only happens at boot; there is no handling for losing WiFi later.
- **Tested as a prototype only.** Accuracy has not been validated against a calibrated reference.

## Future scope

- Serve the dashboard from the board (LittleFS or embedded) so users only need a browser and an IP address, plus a captive portal for WiFi setup.
- Per-axis FFT, a full spectrum plot, and RMS / velocity (mm/s) measurements aligned with standards such as ISO 10816 for threshold levels.
- Hardware-timed sampling using the MPU6050 FIFO or data-ready interrupt, with the on-chip low-pass filter enabled.
- Data logging to SD card or flash, CSV export, and time stamps via NTP.
- MQTT, Home Assistant or cloud dashboards for remote and multi-device monitoring.
- Authentication and encrypted transport (`wss://` / HTTPS) and credentials moved out of the source code.
- Hardware watchdog and fail-safe relay design so a stalled controller also cuts power.
- Trend analysis and anomaly detection (for example bearing-fault signatures or a simple machine-learning model) for predictive maintenance.
- Thermocouple or IR sensor for direct machine temperature, and a Hall or optical sensor for more robust RPM.
- Over-the-air firmware updates and an improved PCB and enclosure.

## Repository layout

```
.
├── README.md
├── CAD/
│   ├── Box assembly viewer.html      # Interactive enclosure assembly viewer
│   └── enclosure-Laser cut.svg       # Laser-cut enclosure drawing
├── Code/
│   ├── firmware.ino                  # ESP32-C5 firmware
│   └── Glyph_C5_WiFi_Dashboard.html  # Browser dashboard
├── FirmGen/
│   ├── chat-3351980d-af09-4f74-9a2d-b298171ba591.html
│   ├── chat-4c671107-527e-4928-bdd9-a5d5c01b57ad.html
│   └── chat-9af37597-0650-46f0-8de5-b8186ee517ac.html
├── images/
│   ├── enclosed.jpeg
│   ├── pcbsoldered.jpeg
│   ├── testing.jpeg
│   ├── web interface test.jpeg
│   └── webinterface.jpeg
└── PCB/
    ├── 3dview.jpeg
    ├── pcb.jpeg
    ├── PCB.zip                       # PCB project / manufacturing files
    └── schematic.jpeg
```

| Folder | Contents |
|--------|----------|
| [`Code/`](Code/) | Firmware and dashboard |
| [`PCB/`](PCB/) | Schematic, layout, 3D view and project archive |
| [`CAD/`](CAD/) | Enclosure drawings and assembly viewer |
| [`FirmGen/`](FirmGen/) | Chat logs from the firmware and dashboard generation process |
| [`images/`](images/) | Photos of the build, testing and web interface |

## License

Add your license here (for example MIT) and a `LICENSE` file to the repository.
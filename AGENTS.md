# STIMMY / CCC2 Lab

## Project purpose and current state

STIMMY (ZoneGuard in the original guide) is the hardware lab's smart dual-zone IoT security and environmental monitoring system. This repository is the complete portable development project. Read `README.md` for Windows installation, physical wiring, flashing, operating the dashboard, and continuing work on another laptop. `STIMMY Project Report.docx` contains the project report.

The STM32 firmware owns all sensor measurements, thresholds, alarms, and keypad/OLED behavior. The ESP32 receives that state over serial, relays user commands to the STM32, and serves a local browser dashboard. The static build guide is a separate offline teaching and simulation interface.

## Source and artifact map

| File or directory | Responsibility |
| --- | --- |
| `src/main.c` | STM32F103C8T6 firmware (C and STM32Cube HAL) |
| `platformio.ini` | STM32 build, ST-LINK upload, OLED diagnostic target |
| `stimmy_protocol.h` | Shared CRC-checked telemetry and command protocol, field IDs and profiles |
| `esp32/src/main.cpp` | ESP32 Wi-Fi AP, UART, HTTP API, state validation, event/history buffers |
| `esp32/web/` | Live dashboard HTML, CSS and JavaScript |
| `esp32/embed_web.py` | Embeds dashboard assets into the ESP32 firmware during compilation |
| `esp32/platformio.ini` | ESP32 Arduino build and upload settings |
| `index.html`, `guide.js`, `style.css` | Offline step-by-step guide, simulator, and lab logic diagrams |
| `iot-wiring.html`, `breadboard-map.*`, `wiring-map.*` | Wiring and hardware connection references |
| `firmware/` | Supplied STM32 HEX/BIN, OLED diagnostic HEX and complete ESP32 flash image |
| `setup.ps1`, `Install-STIMMY.cmd` | Windows provisioning, builds and uploads |
| `Install-STLINK.cmd`, `drivers/stsw-link009.zip` | Bundled signed Windows ST-LINK V2 driver installer |
| `Windows-Installer.url` | Opens the GitHub project ZIP download |

## Implemented functionality

- Two HC-SR04 ultrasonic zones with independent thresholds, arming, alerts, hysteresis, and motion estimates. DHT11 temperature/humidity readings, configurable environmental limits and monitoring profiles.
- Two SSD1306 I2C OLEDs, hardware I2C at 40 kHz with software I2C recovery, one-display fallback, animated/replayable startup greeting, CPU/environment/motion/activity screens, Group 1 roster, rock-paper-scissors, tic-tac-toe, manually selected aquarium and a monitoring mode selector (hold C; keys 1–7). Two independently scoped 4x4 keypads, a 20-second self-test (hold B) and optional servo on PA9.
- STM32-to-ESP32 serial telemetry, CRC-16/CCITT-FALSE at 115200 baud, DMA receive on STM32, and OLED-rendered pixel pages. Commands have IDs and acknowledgements. STM32 owns applied state and keypad/display behavior, including remote screen changes, key taps and A or # holds.
- ESP32 local access point `STIMMY-LAB` explicitly configured at `http://192.168.4.1/`. The API serves `/api/state`, `/api/history` and `/api/oled` and accepts POST `/api/command`. Dashboard includes a remote 4x4 keypad for either zone, live OLED buffer mirroring (virtual preview if a physical display is absent), direct screen selection, greeting replay, seven profiles, climate limit sliders, per-cause alarm state and event sequence, repeating phone-browser siren with local acknowledgement, system self-test results, built-in tutorial, live readings, graphs, session statistics, CSV export, activity log, calibrated range/level gauge and optional sequential doorway counts. Browser audio requires an active dashboard and user-enabled sound.
- Offline HTML wiring guide and simulator, generated wiring and breadboard diagrams, report, and precompiled firmware images. Previous builds produced the supplied firmware; the current physical configuration must be checked on actual boards.

## Hardware decisions to retain

| Signal | Connection |
| --- | --- |
| Sonar A | PA0 TRIG, PA10 ECHO |
| Sonar B | PB5 TRIG, PB4 ECHO |
| OLED A | PB6 SCL, PB7 SDA |
| OLED B | PB10 SCL, PB11 SDA |
| DHT11 | PA4 DATA with 3.3 V pull-up |
| UART | STM32 PA2 TX to ESP32 GPIO16 RX; STM32 PA3 RX to ESP32 GPIO17 TX; common GND |
| Optional servo | PA9 PWM |
| Programmer | ST-LINK via SWD; BOOT0 and BOOT1 at 0 for normal operation |

The sonar ECHO signals use the STM32's 5 V-tolerant PA10 and PB4 digital inputs. PB4 is released from JTAG while SWD is retained. Keep PA2 and PA3 reserved for UART. The boards have separate USB power supplies and share ground. Follow the wiring guide before working with powered circuitry. The existing keypad is individually calibrated; a replacement keypad may need its mapping updated in `src/main.c`. The servo is optional for the current firmware; check course requirements for the lab submission.

## Build and check changes on Windows

From PowerShell in the repository root, use `powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\setup.ps1` for initial setup. `Install-STIMMY.cmd` prepares both builds. The script uses project-local `.tools` for Python/PlatformIO and `.pio` directories for generated build outputs.

| Task | Argument to `setup.ps1` |
| --- | --- |
| Build STM32 | `-Action Build` |
| Build ESP32 and merged flash image | `-Action BuildESP32` |
| Check toolchain and ST-LINK | `-Action Doctor` |
| Install included ST-LINK driver (Administrator PowerShell) | `-Action Driver` |
| Flash STM32 via ST-LINK | `-Action Flash` |
| Flash supplied STM32 HEX | `-Action FlashHex` |
| Flash ESP32 via USB | `-Action FlashESP32 -EspPort COM5` (substitute the actual port) |

Open `index.html` in a browser to exercise the offline guide. For dashboard-only UI work, inspect `esp32/web/`; live API behavior requires the ESP32 or a test fixture. Rebuild ESP32 after changing its web assets. Rebuild both firmware targets after modifying the shared protocol and keep their generated firmware images consistent with source. For physical verification, use the demonstration checklist in the offline guide. Do not report real measurements or successful uploads unless they were actually observed.

For a cloud or other non-Windows development environment, use Python 3.9–3.13 and PlatformIO directly to compile the targets. For example:

```bash
python -m pip install platformio==6.1.19
python -m platformio run -e bluepill
python -m platformio run -d esp32 -e esp32dev
```

The direct build commands produce build outputs in `.pio`; `setup.ps1` also refreshes the portable firmware images and prepares local Windows upload tooling. Hardware upload and sensor commissioning require a local environment attached to the boards.

## Continuing the project

As of the December 19, 2026 build, both firmware projects compiled with the phone siren, climate sliders, monitoring mode selector, self-test and tutorial. The STM32 HEX was uploaded with verification, and the ESP32 complete flash image was uploaded on COM6 at 115200 baud with hash verification. On a new laptop, check the actual COM port, cable, bootloader entry, and upload result, then test the live UART link, remote controls and physical hardware. The physical upload status can vary by device and is separate from the supplied firmware files.

Possible follow-up work includes hardware commissioning on another laptop, documenting issues with individual boards, improving the dashboard or offline simulator, adding monitoring profiles, extending supported sensors, refining keypad calibration, and maintaining the report. These are optional directions for future requests. For any proposed hardware change, check the pin map, voltage levels, available GPIO, actual equipment and course constraints. For new protocol fields or commands, update both boards and the dashboard together and test the acknowledgements and invalid/offline cases.

Keep the guide, source, firmware builds and README aligned when behavior, pin assignments, or installation steps change. Do not commit `.tools`, `.pio`, browser caches, machine-specific paths, or duplicate generated project ZIPs. The student roster and report contain group details. This project is intended for the owner's private repository.

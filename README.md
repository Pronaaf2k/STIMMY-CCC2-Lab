# STIMMY — CCC2 Lab

STIMMY (also called ZoneGuard in the wiring guide) is a dual-zone IoT security and environmental monitoring system for the hardware lab. It uses an STM32 Blue Pill to read sensors and operate the OLEDs and keypads, and an ESP32 to serve a live Wi-Fi dashboard to a laptop or phone.

## Get the project on another Windows laptop

1. Sign in to the GitHub account that has access to [STIMMY-CCC2-Lab](https://github.com/Pronaaf2k/STIMMY-CCC2-Lab).
2. Choose **Code → Download ZIP**, or open [the Windows project download](https://github.com/Pronaaf2k/STIMMY-CCC2-Lab/archive/refs/heads/main.zip). Extract the entire ZIP to a writable folder such as `C:\Users\YourName\Documents\STIMMY-CCC2-Lab`. The `Windows-Installer.url` shortcut opens the same download page.
3. Double-click `index.html` to read the offline build guide and try the simulator. No installation or connected boards are necessary for this.
4. To prepare both boards' development tools, double-click `Install-STIMMY.cmd` in the extracted folder. It calls the Windows PowerShell setup script to install Python/PlatformIO as needed, build the two firmwares, and prepare the STM32 programmer. The initial setup requires internet access. Accept the Windows prompts if you choose to install a missing dependency.
5. If the ST-LINK V2 driver is needed, right-click **Install-STLINK.cmd**, select **Run as administrator**, and follow the prompts. The signed driver ZIP is included in `drivers/stsw-link009.zip`. Install the ESP32's USB driver if needed, follow the wiring guide, then flash the boards using the commands below. The installer prepares builds without uploading to a connected board.

For a development checkout, install [Git for Windows](https://git-scm.com/download/win) and open PowerShell:

```powershell
git clone https://github.com/Pronaaf2k/STIMMY-CCC2-Lab.git
cd STIMMY-CCC2-Lab
.\Install-STIMMY.cmd
```

Sign in through Git Credential Manager if prompted. On an existing checkout, `git pull` fetches the latest committed work. Use a clone when you want to modify the project and push updates.

## Continue development with Codex

1. Install or open [Codex](https://openai.com/codex/) on the second laptop and sign in to your account.
2. In the desktop app, select Codex and open the cloned or extracted `STIMMY-CCC2-Lab` folder as a project. Choose **Work in → This computer** for local development and USB hardware work.
3. Start a new Codex thread and ask it to read `AGENTS.md` and `README.md`, inspect the project, and continue the task you want. For example: “Read the repository instructions, explain the current STIMMY build, verify both firmware builds, and help me flash my ESP32.”
4. Use Git to commit and push your changes. On your other laptop, pull the latest changes before starting a new work session. Local tool installations and device-specific COM ports are set up independently on each laptop.

`AGENTS.md` records the architecture, implemented features, hardware decisions, build commands, and verification workflow. Codex loads this project guidance when starting work in the repository. The source, supplied firmware, wiring diagrams, and project report are included in the repository. See [Codex project instructions](https://learn.chatgpt.com/docs/agent-configuration/agents-md) for how this context is loaded.

For remote coding from a browser or phone, open Codex, choose a cloud environment and ask it to work on `Pronaaf2k/STIMMY-CCC2-Lab`. If needed, connect GitHub and select the private repository. On web or desktop, you can prepare a reusable environment through **Work in → Cloud → Select environment → Create environment**. Review any changes and commit them or open a pull request. USB flashing and physical sensor tests require the local laptop attached to the boards. See [Codex environments](https://learn.chatgpt.com/docs/environments/modes) and [Cloud environments](https://learn.chatgpt.com/docs/environments/cloud-environments).

Open **index.html** in your browser. The guide works offline and includes every connection, direct sonar wiring, setup and flash commands, testing steps, an interactive simulator, Boolean gate diagrams, and the optional servo appendix. Open **iot-wiring.html** for the ESP32 connection and live Wi-Fi dashboard instructions.

## First run in Windows PowerShell

The one-click installer above prepares both boards. For the STM32 toolchain alone, open the project directory in PowerShell and run:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\setup.ps1
```

The script installs a supported Python interpreter if necessary, then installs PlatformIO, ARM GCC, STM32Cube HAL, and other dependencies in `.tools`. The first build needs internet access.

The GitHub project ZIP includes the original signed [STSW-LINK009 Windows driver](https://www.st.com/en/development-tools/stsw-link009.html) at `drivers/stsw-link009.zip`. Before connecting the ST-LINK programmer, right-click `Install-STLINK.cmd` and select **Run as administrator**. Alternatively, from an Administrator PowerShell in the project folder, run:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\setup.ps1 -Action Driver
```

The driver install uses the bundled ZIP and Windows `pnputil`. A separate download is unnecessary. To install a different official driver package, supply its ZIP with `-DriverZip`.

If the ESP32 does not appear as a COM port in Device Manager, try a USB data cable and install the driver for the board's actual USB-to-serial chip, such as [CH340/CH341](https://www.wch-ic.com/downloads/CH341SER_EXE.html) or [CP210x](https://www.silabs.com/developer-tools/usb-to-uart-bridge-vcp-drivers).

After following the wiring and preflight steps, upload the firmware:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\setup.ps1 -Action Flash
```

To write the supplied HEX directly without rebuilding, use the already-installed OpenOCD uploader:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\setup.ps1 -Action FlashHex
```

Windows must have a working ST-LINK USB driver for either upload command.

## ESP32 live dashboard

The ESP32 30-pin development board hosts a local Wi-Fi network and a self-contained dashboard. Connect both boards with power disconnected, then power each board through its own USB cable.

| STM32 Blue Pill | ESP32 | Function |
| --- | --- | --- |
| PA2 (A2) | D16 / GPIO16 | STM32 TX → ESP32 RX |
| PA3 (A3) | D17 / GPIO17 | STM32 RX ← ESP32 TX |
| GND | GND | Common ground |

Move Sonar B TRIG from PA2 to PB5. Keep Sonar A TRIG PA0, Echo A PA10, and Echo B PB4. The ESP32 VIN and 3V3 pins stay disconnected from the Blue Pill. See [iot-wiring.html](iot-wiring.html) for the board orientation and doorway placement.

Build the ESP32 firmware with the existing local PlatformIO environment:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\setup.ps1 -Action BuildESP32
```

The complete 4 MB-target flash image is `firmware/stimmy-esp32.bin` (write starting at address `0x0`). To build and upload through USB, find the ESP32 port in Device Manager and replace COM5 with the port assigned to the ESP32:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\setup.ps1 -Action FlashESP32 -EspPort COM5
```

If the ESP32 cannot enter download mode, hold its BOOT button, briefly press and release EN/RESET, and start the upload. Release BOOT once the uploader connects. The upload speed in `esp32/platformio.ini` is 115200 baud. See [iot-wiring.html](iot-wiring.html) for additional USB troubleshooting.

Join Wi-Fi **STIMMY-LAB** (password **stimmy2026**) and open **http://192.168.4.1/**. The ESP32 explicitly configures this address at startup. No router or internet is required. The dashboard shows independent zone distances, proximity alarms, motion and range-change estimates, climate readings, dew point, environmental limit alerts, seven monitoring profiles, session statistics, a calibrated range/level gauge, four minutes of charts, CSV export and an activity log. The **STIMMY remote** section mirrors the two OLED render buffers, lets you choose an OLED view directly, and provides the same 4×4 keypad for Zone A or B. It also offers dedicated buttons to check monitoring mode, replay the introduction and hold A. When an OLED is absent, its software-rendered view is labeled Virtual preview. Remote controls are confirmed by the STM32 over CRC-checked serial messages. Doorway counting is optional for a sequential two-beam layout; it counts estimated entries and exits in RAM. All counts and charts are session data, so export before shutdown.

### Phone alarm and climate limits

1. Open the dashboard and tap **Enable phone alarm**, then **Test phone sound**. Keep the page open and the phone's media volume audible. A local browser alarm depends on the page staying active; a locked phone or closed browser may suspend it.
2. In Detection zones, arm either zone and apply its distance limit. The siren repeats on an intrusion or environmental alarm until you tap **Silence current alarm**. Silencing only quiets the current warning on that browser; a new detection can ring again.
3. Scroll to Environment. Adjust the maximum temperature slider (10–60°C) and maximum humidity slider (20–100% RH), or enter each value directly. Tap **Apply** for each threshold. For example, set 30°C and 80% RH. Applying either threshold enables both climate limits alongside the existing zone settings.
4. A valid reading at or above the selected threshold triggers the corresponding warning. The STM32 clears temperature alerts after a 2°C margin and humidity alerts after a 3% RH margin. The dashboard identifies the specific alarm cause and displays its reading and limit. Changing a monitoring profile reapplies that profile's starting settings, so check that climate alerts remain enabled afterward.

### System test and monitoring mode shortcuts

- Tap **Run system test** on the dashboard or hold **B** for about one second on a physical keypad. The 20-second test cycles through simulated Zone A, Zone B, high-temperature and high-humidity phone warnings. Real sensor alarms remain active and take priority. Run the test with the phone alarm enabled to hear the warnings.
- Hold a target in front of each sonar, and press any key on each physical keypad during the test. The result list reports valid sonar echoes, a checksum-valid DHT11 sample, successful OLED frame transfers, detected physical keys, and communication back to the STM32. The OLEDs show the live test results. The onboard LED flashes during the test when a real alarm is inactive; confirm the LED and phone sound yourself. Missing or untested hardware is reported as not observed. The test does not move the optional servo or claim to calibrate the sensors.
- Stop the test early by holding B again or pressing **Stop test** on the dashboard. While the test is running, physical keypad presses check input reception instead of changing settings; normal keypad views return automatically afterward.
- Hold **C** on either keypad to view the current monitoring mode on the OLED. Press **1–7** on that screen to select Security, Parking, Desk, Doorway, Storage, Climate or Range. Press D to return to CPU. The website's mode cards use the same presets, and **Check monitoring mode on OLED** opens the physical screen remotely.
- The **Open tutorial** link on the dashboard brings up connection instructions, alarm setup, monitoring mode shortcuts, test steps and troubleshooting directly at `192.168.4.1`.

To use the live dashboard on another laptop, tablet or phone, connect it to the same `STIMMY-LAB` Wi-Fi network and open [192.168.4.1](http://192.168.4.1/) in its browser. The ESP32 hosts the dashboard, so each viewing device needs only Wi-Fi and a browser. If the device warns that the Wi-Fi has no internet, stay connected to access the dashboard. The physical kit must be powered and the STM32–ESP32 link must be connected for live sensor readings.

ESP32 source lives in `esp32/src/main.cpp` and dashboard assets in `esp32/web/`. The build embeds those assets in the firmware. `stimmy_protocol.h` defines the shared serial frames. The board must expose a working USB serial port before the ESP32 can be programmed.

The project uses one STM32F103C8T6, one ESP32 development board, two I2C SSD1306 OLEDs, two HC-SR04s, a DHT11 and up to two passive 4×4 matrix keypads. The second Blue Pill is a spare. The optional servo uses PA9 PWM, and no servo, IR sensor or soil sensor is needed for the main firmware to operate. The course equipment list does specify a servo as required, so check the grading requirement if it remains unavailable.

The source is `src/main.c` and the build configuration is `platformio.ini`. This project uses the STM32Cube HAL in C through PlatformIO; the lab handout uses STM32CubeMX and Keil MDK. A successful ARM GCC 12.3.1 build for the 64 KB STM32F103C8 target produced `firmware/zoneguard.bin` and `firmware/zoneguard.hex` (Intel HEX with its flash address). These prebuilt files are available if you need a standalone copy for a compatible STM32 programmer.

The OLED drivers use 40 kHz hardware I2C by default and can fall back to open-drain software I2C on the same pins after a START or transaction fault. At startup, OLED A shows **HI, I'M STIMMY!** and OLED B shows a smiling face that blinks twice. A single working OLED displays a combined greeting and face. After the introduction the selected view stays visible. With two working OLEDs, OLED A (B6/B7) holds the climate overview, and OLED B (B10/B11) holds the selected control view. Press C to choose CPU, environment, motion, activity, rock paper scissors, tic tac toe or aquarium. D returns to CPU. Tap A on either keypad to open or close the Group 1 student roster; with two OLEDs it uses both screens, and with one OLED press C or # to move between the two roster pages. Hold A for about one second outside the roster to arm or disarm that keypad's zone. Digits followed by # confirm a threshold; * cancels entry. If no threshold is being entered, * replays the introduction. # also replays on a monitoring view when no threshold is being entered. Hold # for about one second to replay from any view. 1–3 choose rock/paper/scissors, 1–9 select a tic-tac-toe cell, and a short # clears the round or board. The greeting returns to the previously selected view. Keep the external pull-ups to 3.3 V if required.

For troubleshooting a single OLED, `firmware/oled-test.hex` is a separate diagnostic build using either PB6/PB7 or PB10/PB11, a 40 kHz hardware I2C clock, and a screen update every two seconds. It blinks the onboard LED once per second and does not initialize the sonar, DHT11, keypads or servo. Restore `firmware/zoneguard.hex` to operate the complete project. Both boot jumpers must be at 0 to run firmware from flash.

Physical wiring and flashing must be verified on the actual hardware. Both HC-SR04 modules use 5 V power and common ground. Sonar A connects TRIG to PA0 and ECHO directly to PA10. Sonar B connects TRIG to PB5 and ECHO directly to PB4. PA2 and PA3 are reserved for the ESP32 USART2 connection. PA10 and PB4 are 5 V-tolerant digital inputs with internal pulls disabled, so neither ECHO needs a divider. The firmware disables JTAG to release PB4 and retains SWD programming. Flash the updated firmware and disconnect the old PA1/PA3 ECHO connections and PA2 Sonar B TRIG before rewiring. PA2 is now the UART TX output, and PA3 is the UART RX input. See the [STM32F103C8 datasheet](https://www.st.com/resource/en/datasheet/stm32f103c8.pdf), Table 5 and the I/O characteristics.


The firmware key matrix is calibrated to the currently connected keypad ribbon based on its tested key presses. For this keypad, keep the existing wiring. Both keypad ports use the calibrated order (scan output 1–4 corresponds to physical C4, C3, C2, C1; sense input 1–4 corresponds to physical R4, R3, R1, R2). A replacement keypad can require a different mapping.

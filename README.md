# c!n tester: ProMicro-like Microcontroller Tester

## Project Overview

The **c!n tester** is a dedicated hardware and software solution designed for automated functional testing of ProMicro-like microcontrollers (MCUs). Its primary goal is to provide a fast and reliable way to verify basic pin connectivity and functionality before deployment.

> [!IMPORTANT]
> **Bug Reports & Logging:**
> * **Any bug reports must be accompanied by logs.** Reports without logs cannot be diagnosed and will be closed.
> * **How to access logs:** Inside the web tester, click **Console** (or **USB** on the pinout) to open the log view showing real-time outputs for both Master and Target MCUs.


## Hardware System

![H032](pics/assembly.jpg)

The hardware consists of a custom Printed Circuit Board (PCB) housing two microcontrollers:

1. **Master MCU:** Controls the entire testing process, communicates with the web application, and manages test sequences.

2. **Target MCU:** This is the ProMicro-like microcontroller under test.

Essentially, the PCB represents a direct connection of the pins of the two microcontrollers; the same setup can be achieved using regular wires.

## Software System

![Web tester](pics/web_screenshot.jpg)

**Technology Stack:**

* **WebHID & Web Serial** — browser-based communication and DFU flashing in desktop Chrome or Edge.
* **PlatformIO** — used to compile MCU firmware.

All communication between the web application and the MCUs is conducted over USB Raw HID, while firmware flashing uses Adafruit serial DFU over Web Serial.

### Quick Start

1. Open [https://aroum.github.io/cn_tester/](https://aroum.github.io/cn_tester/) in desktop Chrome or Edge (or download the standalone HTML from [Releases](https://github.com/aroum/cn_tester/releases/)).
2. Click **Flash Master**, select the Master DFU port, and then click **Connect** beside **Master**.
3. Insert the Target MCU, click **Flash & Run**, select the Target DFU port when prompted, and click **Connect** beside **Target** after flashing.
4. Check the test results on the pinout and **Pin results** table. If anything goes wrong, open **Console** to inspect the Master and Target logs.

## Testing Process Details

The system is designed for quick, repeatable functional checks. The Master MCU and the Target MCU communicate over dedicated lines to perform the tests.

### Test Sequence

The system uses an orchestrated handshake process to ensure reliable communication. On power-up, both MCUs send discovery messages. Once both devices are connected in the browser, the following sequence is performed:

1. **Handshake & Initialization:** The web app queries `VERSION` on both boards, verifies the protocol version, and sends `SYNC` (Master) / `INIT` (Target).

2. **All Pins HIGH:** The web app commands both MCUs to enter the `ALL_HIGH` stage. The Target drives all pins HIGH, and the Master verifies the connectivity.

3. **All Pins LOW:** The web app commands both MCUs to enter the `ALL_LOW` stage. The Target drives all pins LOW, and the Master verifies the state.

4. **Individual Pin Sequence:** The web app orchestrates a per-pin sequence. It commands the Target to toggle a specific pin and then commands the Master to verify that specific pin's state.

### Test Indicators

* **Web UI Indicators:** Real-time feedback for each test stage (All High, All Low, Sequence).
* **Pinout View:** A dynamic visualization shows exactly which pins passed or failed the test.
* **Master Hardware Button:** You can start the test by pressing the physical button on the Master MCU (P1.02) after it has been initialized.

## Offline browser tester

[Open the web tester on GitHub Pages](https://aroum.github.io/cn_tester/) in desktop Chrome or Edge.

[Preview the web tester](https://htmlpreview.github.io/?https://github.com/aroum/cn_tester/blob/main/web/index.html).

For offline use, open [web/index.html](web/index.html) directly in the browser. The HTML contains the interface and both firmware images. It runs from disk without a web server, network access, or an installed `adafruit-nrfutil`. For the latest standalone version, save the GitHub Pages HTML. The Pages workflow builds both firmware images from source and embeds them before publishing.

1. Click **Flash Master**. If the browser asks for access to the bootloader, click **Select Master DFU port**. For first-time setup, double-tap Reset on Master before selecting its DFU port. Keep Target out of DFU while flashing Master.
2. Click **Connect** beside Master to grant Raw HID access. To install the Target firmware, click **Flash Target** or **Flash & Run**. If prompted, click **Select Target DFU port** and authorize the nice!nano bootloader port. A previously authorized DFU port is opened automatically when the page can identify one new bootloader port. The page sends the embedded firmware using Adafruit serial DFU over Web Serial.
3. Click **Connect** beside Target to grant Raw HID access. **Flash & Run** starts testing after Target reconnects. Once both indicators are green, **Run Test** and the Master button on P1.02 start tests. The Master LED on P0.13 lights after all stages pass and clears with the result.
4. The page checks the protocol version of both boards before enabling **Run Test**. If it asks for an update, flash the indicated board using this page. **Console** shows each board’s firmware commit and protocol. Local builds from modified firmware sources show a `-dirty` suffix.
5. Expand **Pin results** to compare the expected and measured HIGH pins. The tester continues through the sequence after a pin fails. Disconnecting either board clears the pin results.
6. Click **Console** next to **Flash Master** or **USB** on the pinout to show the Master and Target logs below the tester.

Normal testing uses Raw HID on both boards. Web Serial is used for flashing in DFU mode. The serial DFU chooser targets the nice!nano bootloader USB ID `239a:00b3`. If your bootloader exposes a different USB ID, use the standalone flashing instructions for that board.

For a breaking change to HID commands or responses, bump `TESTER_PROTOCOL` in the shared firmware header and `PROTOCOL_VERSION` in the HTML together. The tests check that both embedded firmware images announce the version expected by the page. Run them with `node --test web/webhid.test.mjs`.

## USB HID Command Reference

Both boards accept case-insensitive newline-terminated ASCII commands over USB Raw HID.

### Master commands

| Command | Description | Response / Behavior |
| --- | --- | --- |
| `VERSION` | Query protocol and build revision | `Master: VERSION <protocol> <revision>` |
| `SYNC` | Reset test flags, clear PCB LED, return to `STATE_WAIT_BUTTON` | `Master: READY` |
| `INIT` | Initialize Master when idle/handshake/finished; clear PCB LED, enter `STATE_WAIT_BUTTON` | `Master: READY` |
| `START` | Request a new test run | `Master: START command received.` |
| `START_ALL_HIGH` | Start the All High stage | Samples all test pins and reports `Master: STAGE — ALL_HIGH: OK` or `FAIL` |
| `START_ALL_LOW` | Start the All Low stage | Samples all test pins and reports `Master: STAGE — ALL_LOW: OK` or `FAIL` |
| `START_SEQUENCE` | Start the Sequence stage | Transitions to `STATE_SEQUENCE` |
| `NEXT_PIN` | Sample the next pin in `STATE_SEQUENCE` (when ready) | Reports `Master: PIN_RESULT <expected> \| <measured>` and waits for `PIN_ADVANCE` |
| `PIN_ADVANCE` | Advance to the next pin index after `PIN_RESULT` | Increments index; on last pin reports `Master: STAGE — SEQUENCE: ALL OK` or `FAILED` |
| `DFU_SELF` | Reboot Master into serial DFU bootloader | Enters serial DFU mode |
| `FLASH` / `DFU` | Enter flash/DFU mode | Enters DFU mode |

### Target commands

| Command | Description | Response / Behavior |
| --- | --- | --- |
| `VERSION` | Query protocol, build revision, and capabilities | `Target: VERSION <protocol> <revision> DFU_SELF` |
| `INIT` | Reset all test pins LOW, reset sequence index, enter `STATE_IDLE` | `Target: READY` |
| `START_ALL_HIGH` | Drive all test pins HIGH | `Target: STAGE — ALL_HIGH: BEGIN`, then `Target: STAGE — ALL_HIGH: OK` |
| `START_ALL_LOW` | Drive all test pins LOW | `Target: STAGE — ALL_LOW: BEGIN`, then `Target: STAGE — ALL_LOW: OK` |
| `START_SEQUENCE` | Prepare sequential pin test (all pins LOW, index 0) | `Target: STAGE — SEQUENCE: BEGIN` |
| `NEXT_PIN` | Drive the current sequence pin HIGH (when not already HIGH) | `Target: PIN_HIGH` |
| `PIN_LOW` | Drive the current sequence pin LOW and advance index | `Target: PIN_LOW` (or `Target: PIN_TIMEOUT` on hold timeout) |
| `DFU_SELF` | Drive all test pins LOW and reboot into serial DFU bootloader | Enters serial DFU mode |

## Acknowledgements

A special thank you to the following community members:

Compilation & Testing: [@Rowb](https://github.com/Rowb), [@turtle-bazon](https://github.com/turtle-bazon)

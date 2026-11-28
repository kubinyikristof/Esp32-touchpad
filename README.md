# Touchpad Probe for ESP32-S3

ESP-IDF firmware for the ESP32-S3 SuperMini. It runs a local Wi-Fi access point and serves calibrated voltage readings, sample ranges and CSV capture. The firmware leaves each measured GPIO as an analog input. The touchpad needs its own confirmed power and any host initialization its protocol requires.

## Build with ESP-IDF 5.3 on Windows

Open **ESP-IDF 5.3 PowerShell**. Extract the project ZIP, then change to the folder containing the top-level `CMakeLists.txt`. You can also use the ESP-IDF terminal inside VS Code with the 5.3 environment selected.

```powershell
idf.py --version
idf.py set-target esp32s3
idf.py build
```

Check that the version starts with `v5.3`. Run `set-target` on first setup or when switching targets. For later edits, just run `idf.py build`. The project defaults to 4 MB flash. If your board differs, set its flash size with `idf.py menuconfig`.

## Flash and check the ESP by itself

1. Connect the SuperMini with a USB data cable and leave the touchpad ribbon disconnected. In PowerShell, run `python -m serial.tools.list_ports` to find its COM port.
2. Run `idf.py -p COM5 flash monitor`, replacing `COM5` with that port. Press **Ctrl+]** to exit the monitor.
3. On your phone or computer, join Wi-Fi **Touchpad-Probe** with password **touchpad-s3**. Stay connected if asked about internet access. Open **http://192.168.4.1**.
4. To test, jumper ESP GPIO1 to ESP GND. Wire 1 should show a low raw value and close to 0 mV. If you have two equal 10 kΩ resistors, use the divider below from the ESP's own **3V3** rail. The ADC should show roughly 1.65 V and the estimated wire voltage roughly 3.3 V. The built-in ADC gives approximate readings.

## Wire labels and ESP inputs

The numbers in the left column are your wire labels. A label says nothing about that wire's electrical function. A confirmed ground wire goes to **GND**, with its corresponding measurement GPIO left unwired. If a proposed ESP header pin is absent on your board, check its GPIO markings before wiring.

| Touchpad wire label | ESP32-S3 GPIO |
| --- | --- |
| 1 | 1 |
| 2 | 2 |
| 3 | 8 |
| 4 | 4 |
| 5 | 5 |
| 6 | 6 |
| 7 | 7 |
| 9 | 9 |
| 10 | 10 |
| 11 | 11 |
| 12 | 12 |

GPIO3 controls startup strapping, so wire 3 is measured on GPIO8. GPIO11 and GPIO12 use ADC2, which Wi-Fi also uses. If those rows show missing samples or repeated read errors, temporarily disconnect a known working ADC1 channel and move the signal's divided probe to that GPIO. Keep a note of the temporary mapping. The dashboard reports failures separately from valid zero readings.

## Before probing the Dell board

Confirm the touchpad's ground, power input, and expected voltage range from its part number, donor schematic or a measurement on its original host. A wire color alone does not establish ground. Keep unknown wires disconnected from the ESP. Use the original laptop connection to power and initialize the touchpad if available, so the controller can send reports. If it is a loose module, identify its supply pins and required voltage before powering it.

For a confirmed **0–5 V** line, start with a single probe with the following divider. Turn off both devices while making or moving connections, and use a verified common ground. Power the ESP before applying a voltage to its inputs. Only probe additional lines together once you have verified that the divider load does not disturb their signals. A divider is intended for a known voltage range and can load a weakly pulled-up bus.

```text
Known signal ── 10 kΩ ──┬── ESP GPIO from table
                        │
                       10 kΩ
                        │
Confirmed common GND ───┴── ESP GND
```

The dashboard reports voltage at the ESP pin and a separate estimate at the wire for this equal-resistor divider. Direct measurements near the 3.3 V rail can exceed the ADC's calibrated measurement range. Keep all GPIOs within their electrical ratings.

## Capture an activity log

Select **Idle**, start recording, and wait a few seconds. Then select one swipe or button action and repeat it several times. Pause briefly between actions. Use **Download CSV** to save the readings and labels. The file includes sample counts, range and errors. Pin ranges and repeated transitions can help pick signals to investigate. Clock and data lines can be shared by multiple actions, and this sampling rate does not decode PS/2 or I²C packets. If the data points to a bus, identifying and decoding that bus is the next step.

# SkySense V1 — Starter Firmware

This is an **unverified starter sketch**, intended to be adapted and tested on the first assembled SkySense V1 prototype. It reads the BMP280 and ICM-42688-P over I²C, updates an RGB status LED, and prints CSV sensor data to native USB Serial and UART.

## Requirements
- Arduino IDE 2.x with **esp32 by Espressif Systems** board package (Arduino-ESP32 3.x recommended)
- **Adafruit NeoPixel** library
- ESP32-C3-MINI-1-N4 board configuration, with **USB CDC On Boot enabled** for native USB Serial output
- Regulated **5 V power supplied via JST-GH**. USB-C VBUS is not connected to the board power rail on this PCB revision.

## Setup
1. Install the ESP32 board package and Adafruit NeoPixel library.
2. Open `SkySense_V1.ino` and verify GPIO assignments against your PCB netlist.
3. Choose an ESP32-C3 board configuration, enable USB CDC On Boot, and select the correct serial port.
4. Power SkySense from the JST connector using a current-limited regulated 5 V supply. Share ground with the USB host. Keep drone propellers removed.
5. Hold BOOT (GPIO9), pulse RESET (EN), then release BOOT if needed to enter download mode. Upload the sketch.
6. Open Serial Monitor at 115200 baud. Sensor initialization status and CSV readings should appear.

## Pin assignments
| Function | GPIO |
|---|---:|
| SDA | 4 |
| SCL | 5 |
| RGB DIN | 10 |
| UART TX | 21 |
| UART RX | 20 |
| IMU interrupt (not used by sketch) | 6 |
| USB D− / D+ | 18 / 19 |
| BOOT | 9 |

## I²C addresses
- BMP280: `0x76`, chip ID `0x58`
- ICM-42688-P: `0x68`, WHO_AM_I `0x47`

## CSV output
`ms,temp_C,pressure_hPa,altitude_m,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps`

Acceleration is in g and angular rate is in degrees per second. The altitude estimate depends on `SEA_LEVEL_HPA`, which must be calibrated for meaningful readings. `nan` indicates unavailable readings.

## Configuration
Edit `SAMPLE_PERIOD_MS`, `SEA_LEVEL_HPA`, `FC_BAUD`, and the GPIO definitions at the top of the sketch. The sketch uses simple polling and does not apply IMU bias calibration or coordinate transformation.

## Important limitations
- **Not flight-control firmware.** The UART stream is custom CSV, not MAVLink, MSP, or another standard flight-controller protocol.
- **Not tested on physical SkySense V1 hardware.** Check I²C device IDs, sensor axes, LED color order, and actual PCB wiring before relying on it.
- USB-C is **data-only** on this board revision. External 5 V JST power is required.
- The ESP32-C3 USB Serial/JTAG connection may require manual BOOT/RESET to recover from a bad firmware image.
- Do not use this prototype for flight-critical sensing or autonomous flight without extensive validation.

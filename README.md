# T-Watch 2021 firmware

Firmware for the LilyGO T-Watch 2021 (ESP32-PICO-D4, round 240×240 GC9A01).

## What it does

Faces, in order (BTN 2 or a tap on a watch face moves to the next one):

| Face | Use |
|---|---|
| Analog, digital | Time, date, battery |
| Steps | Steps today (BMA423 step counter), distance, ring towards a 10 000 goal; new count at midnight, kept over restarts |
| Stopwatch | Tap: start/stop. BTN 3: reset when stopped |
| Timer | BTN 3: 1-60 min. Tap: start/pause. Wakes the watch and buzzes when done |
| Alarm | Tap hours (+1 h) or minutes (+5 min). BTN 3: on/off. Daily, PCF8563 RTC alarm, wakes the watch |
| Compass | QMC5883L. BTN 3: calibrate (turn the watch for 20 s). Hold it flat |
| Info | Board, battery, time source, accelerometer, free memory |

- Time from the PCF8563 RTC; NTP sync at boot if Wi-Fi is set in `include/secrets.h`. Time zone: Bulgaria (`kTimeZone` in `src/main.cpp`).
- The screen turns off after 15 s and the ESP32 goes into light sleep. It wakes on a button, a touch, a double tap, or when you raise the wrist to look at it (any movement wakes the CPU with the screen off; the screen turns on only if it faces up).
- The 16-bit frame buffer is in the 2 MB PSRAM of the ESP32-PICO-V3-02.

| Button | Position | Action |
|---|---|---|
| Power/reset | top left | Hardware: restarts the watch (POWERON_RESET), not readable by the firmware |
| BTN 2 | top right | Next face |
| BTN 1 | bottom left | Screen off now |
| BTN 3 | bottom right | Brightness; on the stopwatch, timer, alarm and compass faces see above |

Measured on this watch (V1.1): the BMA423 sits upside down (axis remap `BOTTOM_LAYER_BOTTOM_RIGHT_CORNER`), the QMC5883L has 12 o'clock along -Y and 3 o'clock along +X. I2C: 0x0D QMC5883L, 0x15 CST816S, 0x18 BMA423, 0x51 PCF8563.

Not done yet: Bluetooth LE time sync and notifications (planned: Gadgetbridge, Bangle.js protocol; check first whether BLE works together with light sleep).

## Setup

```sh
python3 -m venv .venv
.venv/bin/pip install platformio esptool
cp include/secrets.example.h include/secrets.h   # optional: Wi-Fi for NTP
```

## Back up the stock firmware first

The flash is 4 MB or 8 MB depending on the module. `flash_id` tells you which:

```sh
mkdir -p backup
.venv/bin/esptool.py --port /dev/ttyUSB0 flash_id
.venv/bin/esptool.py --port /dev/ttyUSB0 --baud 460800 read_flash 0 ALL backup/stock.bin
```

## Build and upload

```sh
.venv/bin/pio run                         # build (board V1.1, default)
.venv/bin/pio run -t upload               # upload
.venv/bin/pio device monitor              # serial log at 115200
.venv/bin/pio run -e twatch2021_v1 -t upload   # for an original V1 board
```

The revision is printed on the PCB silkscreen. V1 and V1.1 differ only in the BTN_2/BTN_3 swap and the touch interrupt pin (35 vs 32). If the buttons seem swapped or touch doesn't wake the watch, flash the other environment.

## Hardware notes

- The watch's USB-C port is **not USB**. It carries the ESP32 UART (plus IO0 and EN). You need the T-U2T programmer or a USB-UART adapter with a USB-C breakout. See `T-U2T/schematic` in [Xinyuan-LilyGO/T-Watch-2021](https://github.com/Xinyuan-LilyGO/T-Watch-2021).
- GPIO5 (`PIN_PWR_ON`) has to be driven HIGH at boot or the watch powers itself off on battery.
- `tools/bootlog.py` resets the watch over RTS and dumps its serial output using only the Python standard library.

## Layout

```
include/board.h     pin map (V1 / V1.1)
include/display.h   LovyanGFX config for the GC9A01 panel
include/hw.h        power, battery, motor, buttons, touch, RTC
src/hw.cpp          (+ RTC alarm)
include/motion.h    BMA423: steps, wrist tilt, double tap, raise to wake
src/motion.cpp
include/compass.h   QMC5883L compass with calibration
src/compass.cpp
src/main.cpp        faces, stopwatch, timer, alarm, time sync, sleep
```

## License

[MIT](LICENSE). Libraries: [LovyanGFX](https://github.com/lovyan03/LovyanGFX) (FreeBSD license), [SensorLib](https://github.com/lewisxhe/SensorLib) (MIT).

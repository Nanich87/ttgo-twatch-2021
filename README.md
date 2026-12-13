# T-Watch 2021 firmware

Firmware for the LilyGO T-Watch 2021 (ESP32-PICO-D4, round 240×240 GC9A01).

## What it does

- Three faces: analog, digital (with a battery ring) and an info screen (board revision, battery mV, time source, free RAM).
- Time from the PCF8563 RTC. With Wi-Fi configured it syncs over NTP at boot and writes the result back to the RTC. If the RTC lost power and there is no Wi-Fi, it starts from the firmware build time.
- Time zone: Bulgaria (EET/EEST). Change `kTimeZone` in `src/main.cpp` for another zone.
- The screen turns off after 15 s of inactivity and the ESP32 goes into light sleep. Any button or a touch wakes it.

| Control | Action |
|---|---|
| Tap the screen / BTN_2 | Next face |
| BTN_3 | Brightness (4 levels) |
| BTN_1 (GPIO0) | Screen off now |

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
src/hw.cpp
src/main.cpp        watch faces, time sync, sleep
```

#pragma once
// Pin map for LilyGO T-Watch 2021.
// Source: Xinyuan-LilyGO/T-Watch-2021, TWatch_2021_Library/src/board/*.h

#if !defined(TWATCH_REV_V1) && !defined(TWATCH_REV_V1_1)
#define TWATCH_REV_V1_1
#endif

// Power / battery
#define PIN_PWR_ON    5   // must be driven HIGH to keep the watch powered
#define PIN_CHARGING  2   // LOW while charging
#define PIN_BAT_ADC   36

// Vibration motor
#define PIN_MOTOR     4

// I2C bus: touch (CST816S), RTC (PCF8563), accel (BMA423), magnetometer
#define PIN_I2C_SDA   26
#define PIN_I2C_SCL   25

// Touch
#define PIN_TOUCH_RST 33

// Display (GC9A01, SPI)
#define PIN_TFT_MOSI  13
#define PIN_TFT_SCLK  14
#define PIN_TFT_CS    15
#define PIN_TFT_DC    19
#define PIN_TFT_RST   27
#define PIN_TFT_BL    21

// Buttons (active LOW)
#define PIN_BTN_1     0

#if defined(TWATCH_REV_V1_1)
#define PIN_BTN_2     35
#define PIN_BTN_3     34
#define PIN_TOUCH_INT 32  // V1.1: touch, RTC and accelerometer share GPIO32
#define BOARD_REV_NAME "V1.1"
#else
#define PIN_BTN_2     34
#define PIN_BTN_3     35
#define PIN_TOUCH_INT 35
#define BOARD_REV_NAME "V1"
#endif

// I2C addresses
#define I2C_ADDR_CST816S 0x15
#define I2C_ADDR_PCF8563 0x51

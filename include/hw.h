#pragma once
#include <Arduino.h>
#include <time.h>

// ---- Power / battery ------------------------------------------------------
void power_init();
uint16_t battery_mv();      // averaged battery voltage in millivolts
uint8_t battery_percent();  // 0..100, from the LilyGO discharge table
bool battery_charging();

// ---- Vibration motor -------------------------------------------------------
void motor_init();
void motor_buzz(uint16_t ms);  // non-blocking
void motor_loop();

// ---- Buttons ---------------------------------------------------------------
enum ButtonId : uint8_t {
    BTN_NONE = 0,
    BTN_1,
    BTN_2,
    BTN_3
};

void buttons_init();
ButtonId buttons_poll();  // returns a button on its press edge (debounced)

// ---- Touch (CST816S) -------------------------------------------------------
struct TouchPoint {
    bool down;
    int16_t x, y;
    uint8_t gesture;
};

bool touch_init();
bool touch_read(TouchPoint &tp);

// ---- RTC (PCF8563), stores UTC ---------------------------------------------
bool rtc_init();
bool rtc_valid();  // false if the oscillator stopped (lost power)
bool rtc_read(time_t &utc);
bool rtc_write(time_t utc);
// Daily alarm at hour:minute UTC. The RTC pulls GPIO32 low when it fires,
// until rtc_alarm_clear() is called.
bool rtc_alarm_set(uint8_t hour_utc, uint8_t minute_utc);
bool rtc_alarm_disable();
bool rtc_alarm_fired();
bool rtc_alarm_clear();

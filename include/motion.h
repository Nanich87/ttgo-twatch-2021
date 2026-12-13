#pragma once
#include <Arduino.h>
#include <time.h>

// BMA423 accelerometer: step counter, wrist tilt and double tap.
// The chip counts steps and detects gestures by itself, also while the
// ESP32 sleeps; its interrupt shares GPIO32 with touch and the RTC (V1.1).

enum MotionEvent : uint8_t {
    MOTION_NONE = 0,
    MOTION_TILT = 1,        // wrist turned towards the face
    MOTION_DOUBLE_TAP = 2,  // two quick taps on the watch
    MOTION_ANY = 4,         // any movement of the arm (used to check for a raised wrist)
};

bool motion_init();

// Steps since local midnight. Survives restarts on the same day.
uint32_t motion_steps_today();

// Call about once a second and after each wake-up: starts a new day at
// midnight and saves the count now and then.
void motion_tick(time_t now);

// Acceleration in g, in the chip's own axes
bool motion_read_g(float &x, float &y, float &z);

// True if the display faces up, as when you look at the watch
bool motion_face_up();

// Reads and clears the chip's interrupt status. Returns MotionEvent flags.
uint8_t motion_poll();

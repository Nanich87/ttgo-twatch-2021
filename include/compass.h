#pragma once
#include <Arduino.h>

// QMC5883L magnetometer (I2C 0x0D). It is only switched on while the
// compass face is shown.

bool compass_init();
void compass_start();
void compass_stop();

// Calibration: turn the watch slowly in all directions between start and
// finish. The offsets are kept in flash.
void compass_calibration_start();
void compass_calibration_finish();
bool compass_calibrating();
bool compass_calibrated();

// Reads a new sample. Returns false if there is none yet.
// x and y are the calibrated field in the chip's axes (thousands of raw units),
// heading is in degrees, 0 = north, clockwise.
bool compass_read(float &x, float &y, float &heading);

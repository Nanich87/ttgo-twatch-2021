#include "compass.h"

#include <MagnetometerDrv.hpp>
#include <Preferences.h>
#include <Wire.h>
#include <math.h>

#include "board.h"

// Measured on the watch lying face up: with 12 o'clock pointing north the
// field is along -Y, with 12 o'clock pointing east along -X. So 12 o'clock is
// the chip's -Y and 3 o'clock its +X; heading = atan2(-x, -y).
#define COMPASS_NORTH(x, y) (-(y))
#define COMPASS_EAST(x, y) (-(x))

static SensorQMC5883L mag;
static Preferences prefs;
static bool compass_ok = false;
static bool calibrating = false;

// Hard-iron offsets and soft-iron scale per axis, from the calibration
static float offset_x = 0;
static float offset_y = 0;
static float scale_x = 1;
static float scale_y = 1;
static bool calibrated = false;

static int16_t min_x = 0;
static int16_t max_x = 0;
static int16_t min_y = 0;
static int16_t max_y = 0;

bool compass_init() {
    prefs.begin("compass", false);
    calibrated = prefs.getBool("ok", false);
    offset_x = prefs.getFloat("ox", 0);
    offset_y = prefs.getFloat("oy", 0);
    scale_x = prefs.getFloat("sx", 1);
    scale_y = prefs.getFloat("sy", 1);

    compass_ok = mag.begin(Wire, QMC5883L_SLAVE_ADDRESS);  // Wire is already started in setup()
    if (!compass_ok) {
        log_w("QMC5883L not found");
        return false;
    }
    compass_stop();
    return true;
}

void compass_start() {
    if (!compass_ok) {
        return;
    }
    mag.configMagnetometer(OperationMode::CONTINUOUS_MEASUREMENT,
                           MagFullScaleRange::FS_2G,
                           50.0f,
                           MagOverSampleRatio::OSR_1);
}

void compass_stop() {
    if (!compass_ok) {
        return;
    }
    mag.setOperationMode(OperationMode::SUSPEND);
}

void compass_calibration_start() {
    calibrating = true;
    min_x = INT16_MAX;
    max_x = INT16_MIN;
    min_y = INT16_MAX;
    max_y = INT16_MIN;
}

void compass_calibration_finish() {
    calibrating = false;
    float range_x = (float)max_x - min_x;
    float range_y = (float)max_y - min_y;
    if (range_x < 100 || range_y < 100) {
        // Not turned enough: keep the old calibration
        return;
    }
    offset_x = ((float)max_x + min_x) / 2.0f;
    offset_y = ((float)max_y + min_y) / 2.0f;
    float average = (range_x + range_y) / 4.0f;
    scale_x = average / (range_x / 2.0f);
    scale_y = average / (range_y / 2.0f);
    calibrated = true;
    prefs.putBool("ok", true);
    prefs.putFloat("ox", offset_x);
    prefs.putFloat("oy", offset_y);
    prefs.putFloat("sx", scale_x);
    prefs.putFloat("sy", scale_y);
}

bool compass_calibrating() {
    return calibrating;
}

bool compass_calibrated() {
    return calibrated;
}

bool compass_read(float &x, float &y, float &heading) {
    if (!compass_ok) {
        return false;
    }
    MagnetometerData data;
    if (!mag.readData(data)) {
        return false;
    }
    if (calibrating) {
        min_x = min(min_x, data.raw.x);
        max_x = max(max_x, data.raw.x);
        min_y = min(min_y, data.raw.y);
        max_y = max(max_y, data.raw.y);
    }
    // In thousands of raw units, for display
    x = (data.raw.x - offset_x) * scale_x / 1000.0f;
    y = (data.raw.y - offset_y) * scale_y / 1000.0f;
    // How the chip's axes lie in the watch, found by testing (see README)
    heading = atan2f(COMPASS_EAST(x, y), COMPASS_NORTH(x, y)) * 180.0f / (float)M_PI;
    if (heading < 0) {
        heading += 360.0f;
    }
    return true;
}

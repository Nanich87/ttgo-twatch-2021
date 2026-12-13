#include "motion.h"

#include <AccelerometerDrv.hpp>
#include <Preferences.h>
#include <Wire.h>

#include "board.h"

// Adds latched interrupts, which SensorLib doesn't expose
class WatchBMA423 : public SensorBMA423 {
  public:
    bool setLatchedInterrupts() {
        return bma4_set_interrupt_mode(BMA4_LATCH_MODE, dev.get()) == 0;
    }
};

static WatchBMA423 accel;
static Preferences prefs;
static bool motion_ok = false;

// Steps counted before the last restart today, read back from flash
static uint32_t steps_offset = 0;
// Local date of the current count as YYYYMMDD, 0 until the time is known
static uint32_t steps_day = 0;
static uint32_t steps_saved = 0;
static uint32_t saved_at = 0;
static const uint32_t kSaveIntervalMs = 10UL * 60UL * 1000UL;

static uint32_t local_day(time_t now) {
    struct tm t;
    localtime_r(&now, &t);
    return (uint32_t)(t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday;
}

static void save_steps() {
    uint32_t steps = motion_steps_today();
    prefs.putUInt("day", steps_day);
    prefs.putUInt("steps", steps);
    steps_saved = steps;
    saved_at = millis();
}

bool motion_init() {
    prefs.begin("motion", false);

    motion_ok = accel.begin(Wire, BMA4XX_I2C_ADDR_SDO_LOW);  // Wire is already started in setup()
    if (!motion_ok) {
        log_w("BMA423 not found");
        return false;
    }

    // 200 Hz is the minimum for tap detection
    accel.configAccelerometer(OperationMode::NORMAL,
                              AccelFullScaleRange::FS_2G,
                              200.0f,
                              AccelBandwidth::OSR2_AVG2,
                              AccelPerfMode::CIC_AVG_MODE);
    // The chip sits upside down on the board: X points to 3 o'clock, Y to 6 o'clock
    // and Z into the watch. Wrist tilt needs X to 3, Y to 12 and Z out of the display.
    accel.setRemapAxes(SensorRemap::BOTTOM_LAYER_BOTTOM_RIGHT_CORNER);
    accel.selectPlatform(SensorBMA423::Platform::WRISTBAND);

    // GPIO32 is shared with touch and the RTC: active low, open drain
    accel.setInterruptPinConfig(InterruptPinMap::PIN1,
                                false,  // level trigger
                                true,   // active low (open drain)
                                true,   // output enable
                                false); // input disable

    // Keep the pin low until the event is read. A short pulse is missed while
    // the ESP32 is in light sleep, so a wrist tilt would not wake the watch.
    accel.setLatchedInterrupts();

    accel.enableStepCounter(true, 1, true);
    accel.enableTiltDetector(true, true, InterruptPinMap::PIN1);
    // Any movement wakes the ESP32 with the screen still off; it then checks
    // whether the watch was raised to look at it. Defaults: 83 mg for 100 ms.
    SensorBMA423::MotionAxesConfig axes;
    accel.enableAnyMotionDetection(axes, true, true, InterruptPinMap::PIN1);
    accel.selectTapType(TapType::DOUBLE_TAP);
    accel.enableTapDetector(true, true, InterruptPinMap::PIN1);
    accel.getInterruptStatus();

    Serial.printf("BMA423 ready\n");
    return true;
}

uint32_t motion_steps_today() {
    if (!motion_ok) {
        return steps_offset;
    }
    return steps_offset + accel.getStepCount();
}

void motion_tick(time_t now) {
    if (!motion_ok) {
        return;
    }
    uint32_t today = local_day(now);
    if (steps_day == 0) {
        // First call after boot: continue today's count if there is one
        if (prefs.getUInt("day", 0) == today) {
            steps_offset = prefs.getUInt("steps", 0);
        }
        steps_day = today;
        steps_saved = motion_steps_today();
        saved_at = millis();
        return;
    }
    if (today != steps_day) {
        accel.resetStepCounter();
        steps_offset = 0;
        steps_day = today;
        save_steps();
        return;
    }
    if (motion_steps_today() != steps_saved && millis() - saved_at > kSaveIntervalMs) {
        save_steps();
    }
}

uint8_t motion_poll() {
    if (!motion_ok) {
        return MOTION_NONE;
    }
    uint16_t status = accel.getInterruptStatus();
    uint8_t events = MOTION_NONE;
    if (status & BMA423_TILT_INT) {
        events |= MOTION_TILT;
    }
    if (status & BMA423_WAKEUP_INT) {
        events |= MOTION_DOUBLE_TAP;
    }
    if (status & BMA423_ANY_NO_MOTION_INT) {
        events |= MOTION_ANY;
    }
    return events;
}

bool motion_read_g(float &x, float &y, float &z) {
    if (!motion_ok) {
        return false;
    }
    AccelerometerData data;
    if (!accel.readData(data)) {
        return false;
    }
    x = data.mps2.x / 9.80665f;
    y = data.mps2.y / 9.80665f;
    z = data.mps2.z / 9.80665f;
    return true;
}

bool motion_face_up() {
    float x = 0;
    float y = 0;
    float z = 0;
    if (!motion_read_g(x, y, z)) {
        return false;
    }
    // The chip's Z axis points into the watch: -1 g with the display facing up.
    // -0.6 g allows the display to lean up to about 50 degrees.
    return z <= -0.6f;
}

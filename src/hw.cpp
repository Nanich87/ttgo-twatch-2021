#include "hw.h"

#include <Wire.h>
#include <driver/gpio.h>

#include "board.h"

// ============================ Power / battery ===============================

// LilyGO discharge table, mV at 0%,10%,...,100%
static const uint16_t kBatTable[11] = {3000, 3450, 3680, 3740, 3770, 3790, 3820, 3920, 3980, 4060, 4120};

void power_init() {
    pinMode(PIN_PWR_ON, OUTPUT);
    digitalWrite(PIN_PWR_ON, HIGH);
    // Latch the pin, so it stays HIGH during light sleep too. If it drops,
    // the watch switches itself off when running on the battery.
    gpio_hold_en((gpio_num_t)PIN_PWR_ON);
    pinMode(PIN_CHARGING, INPUT_PULLUP);
    pinMode(PIN_BAT_ADC, INPUT);
    analogSetPinAttenuation(PIN_BAT_ADC, ADC_11db);
}

uint16_t battery_mv() {
    // The pin sits behind a 1:2 divider. analogReadMilliVolts() uses the eFuse
    // calibration. The official library adds ~200 mV for its raw-ADC formula;
    // calibrated readings do not need that.
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) {
        sum += analogReadMilliVolts(PIN_BAT_ADC);
    }
    return (uint16_t)((sum / 16) * 2);
}

uint8_t battery_percent() {
    uint16_t mv = battery_mv();
    if (mv <= kBatTable[0]) {
        return 0;
    }
    if (mv >= kBatTable[10]) {
        return 100;
    }
    for (int i = 0; i < 10; i++) {
        if (mv < kBatTable[i + 1]) {
            return i * 10 + (mv - kBatTable[i]) * 10 / (kBatTable[i + 1] - kBatTable[i]);
        }
    }
    return 100;
}

bool battery_charging() {
    return digitalRead(PIN_CHARGING) == LOW;
}

// ============================ Motor ==========================================

static uint32_t motor_off_at = 0;

void motor_init() {
    pinMode(PIN_MOTOR, OUTPUT);
    digitalWrite(PIN_MOTOR, LOW);
}

void motor_buzz(uint16_t ms) {
    digitalWrite(PIN_MOTOR, HIGH);
    motor_off_at = millis() + ms;
}

void motor_loop() {
    if (motor_off_at && (int32_t)(millis() - motor_off_at) >= 0) {
        digitalWrite(PIN_MOTOR, LOW);
        motor_off_at = 0;
    }
}

// ============================ Buttons ========================================

static const uint8_t kBtnPins[3] = {PIN_BTN_1, PIN_BTN_2, PIN_BTN_3};
static bool btn_state[3];
static uint32_t btn_changed[3];

void buttons_init() {
    // GPIO34/35 are input-only and have no internal pull-ups; the board has
    // external ones. GPIO0 gets the internal pull-up as well.
    pinMode(PIN_BTN_1, INPUT_PULLUP);
    pinMode(PIN_BTN_2, INPUT);
    pinMode(PIN_BTN_3, INPUT);
    for (int i = 0; i < 3; i++) {
        btn_state[i] = digitalRead(kBtnPins[i]) == LOW;
    }
}

ButtonId buttons_poll() {
    uint32_t now = millis();
    for (int i = 0; i < 3; i++) {
        bool pressed = digitalRead(kBtnPins[i]) == LOW;
        if (pressed != btn_state[i] && now - btn_changed[i] > 30) {
            btn_state[i] = pressed;
            btn_changed[i] = now;
            if (pressed) {
                return (ButtonId)(i + 1);
            }
        }
    }
    return BTN_NONE;
}

// ============================ Touch (CST816S) ================================

static bool touch_ok = false;

static bool i2c_read(uint8_t addr, uint8_t reg, uint8_t *buf, size_t len) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) {
        return false;
    }
    if (Wire.requestFrom(addr, (uint8_t)len) != len) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        buf[i] = Wire.read();
    }
    return true;
}

static bool i2c_write(uint8_t addr, uint8_t reg, const uint8_t *buf, size_t len) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    Wire.write(buf, len);
    return Wire.endTransmission() == 0;
}

bool touch_init() {
    pinMode(PIN_TOUCH_RST, OUTPUT);
    digitalWrite(PIN_TOUCH_RST, LOW);
    delay(20);
    digitalWrite(PIN_TOUCH_RST, HIGH);
    delay(100);
    pinMode(PIN_TOUCH_INT, INPUT);

    uint8_t chip_id = 0;
    touch_ok = i2c_read(I2C_ADDR_CST816S, 0xA7, &chip_id, 1);
    if (touch_ok) {
        // Keep the controller awake so it keeps answering on I2C (0xFE DisAutoSleep)
        const uint8_t one = 1;
        i2c_write(I2C_ADDR_CST816S, 0xFE, &one, 1);
        log_i("CST816S found, chip id 0x%02X", chip_id);
    }
    else {
        log_w("CST816S not found");
    }
    return touch_ok;
}

bool touch_read(TouchPoint &tp) {
    tp.down = false;
    if (!touch_ok) {
        return false;
    }
    uint8_t d[6];  // 0x01 gesture, 0x02 fingers, 0x03..0x06 X/Y
    if (!i2c_read(I2C_ADDR_CST816S, 0x01, d, sizeof(d))) {
        return false;
    }
    tp.gesture = d[0];
    tp.down = d[1] > 0;
    tp.x = ((d[2] & 0x0F) << 8) | d[3];
    tp.y = ((d[4] & 0x0F) << 8) | d[5];
    return true;
}

// ============================ RTC (PCF8563) ==================================

static bool rtc_ok = false;

static uint8_t bcd2bin(uint8_t v) {
    return (v & 0x0F) + (v >> 4) * 10;
}

static uint8_t bin2bcd(uint8_t v) {
    return ((v / 10) << 4) | (v % 10);
}

// days_from_civil (Howard Hinnant), avoids depending on the TZ setting
static int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

bool rtc_init() {
    const uint8_t ctrl[2] = {0x00, 0x00};  // normal mode, no alarms/timer IRQ
    rtc_ok = i2c_write(I2C_ADDR_PCF8563, 0x00, ctrl, 2);
    if (!rtc_ok) {
        log_w("PCF8563 not found");
    }
    return rtc_ok;
}

bool rtc_valid() {
    uint8_t sec;
    if (!rtc_ok || !i2c_read(I2C_ADDR_PCF8563, 0x02, &sec, 1)) {
        return false;
    }
    return (sec & 0x80) == 0;  // VL bit: clock integrity not guaranteed
}

bool rtc_read(time_t &utc) {
    uint8_t r[7];
    if (!rtc_ok || !i2c_read(I2C_ADDR_PCF8563, 0x02, r, 7)) {
        return false;
    }
    int sec = bcd2bin(r[0] & 0x7F);
    int min = bcd2bin(r[1] & 0x7F);
    int hour = bcd2bin(r[2] & 0x3F);
    int day = bcd2bin(r[3] & 0x3F);
    int mon = bcd2bin(r[5] & 0x1F);
    int year = 2000 + bcd2bin(r[6]);
    if (mon < 1 || mon > 12 || day < 1 || day > 31) {
        return false;
    }
    utc = (time_t)(days_from_civil(year, mon, day) * 86400 + hour * 3600 + min * 60 + sec);
    return true;
}

bool rtc_write(time_t utc) {
    if (!rtc_ok) {
        return false;
    }
    struct tm t;
    gmtime_r(&utc, &t);
    uint8_t r[7] = {
        bin2bcd(t.tm_sec),  // also clears VL
        bin2bcd(t.tm_min),  bin2bcd(t.tm_hour),    bin2bcd(t.tm_mday),
        (uint8_t)t.tm_wday, bin2bcd(t.tm_mon + 1), bin2bcd((t.tm_year + 1900) % 100),
    };
    return i2c_write(I2C_ADDR_PCF8563, 0x02, r, 7);
}

// Control_2 (0x01): bit 3 AF alarm flag, bit 1 AIE alarm interrupt enable
static const uint8_t kRtcControl2 = 0x01;
static const uint8_t kRtcAlarmFlag = 0x08;
static const uint8_t kRtcAlarmIrq = 0x02;
// Alarm registers 0x09..0x0C: minute, hour, day, weekday. Bit 7 set = ignored.
static const uint8_t kRtcAlarmMinute = 0x09;
static const uint8_t kRtcAlarmOff = 0x80;

bool rtc_alarm_set(uint8_t hour_utc, uint8_t minute_utc) {
    if (!rtc_ok) {
        return false;
    }
    // Match minute and hour only, so the alarm repeats every day
    const uint8_t alarm[4] = {
        bin2bcd(minute_utc),
        bin2bcd(hour_utc),
        kRtcAlarmOff,
        kRtcAlarmOff,
    };
    if (!i2c_write(I2C_ADDR_PCF8563, kRtcAlarmMinute, alarm, 4)) {
        return false;
    }
    const uint8_t ctrl = kRtcAlarmIrq;  // also clears AF
    return i2c_write(I2C_ADDR_PCF8563, kRtcControl2, &ctrl, 1);
}

bool rtc_alarm_disable() {
    if (!rtc_ok) {
        return false;
    }
    const uint8_t alarm[4] = {kRtcAlarmOff, kRtcAlarmOff, kRtcAlarmOff, kRtcAlarmOff};
    const uint8_t ctrl = 0x00;
    return i2c_write(I2C_ADDR_PCF8563, kRtcAlarmMinute, alarm, 4) && i2c_write(I2C_ADDR_PCF8563, kRtcControl2, &ctrl, 1);
}

bool rtc_alarm_fired() {
    uint8_t ctrl = 0;
    if (!rtc_ok || !i2c_read(I2C_ADDR_PCF8563, kRtcControl2, &ctrl, 1)) {
        return false;
    }
    return (ctrl & kRtcAlarmFlag) != 0;
}

bool rtc_alarm_clear() {
    uint8_t ctrl = 0;
    if (!rtc_ok || !i2c_read(I2C_ADDR_PCF8563, kRtcControl2, &ctrl, 1)) {
        return false;
    }
    ctrl &= (uint8_t)~kRtcAlarmFlag;
    return i2c_write(I2C_ADDR_PCF8563, kRtcControl2, &ctrl, 1);
}

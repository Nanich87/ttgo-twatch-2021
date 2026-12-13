// T-Watch 2021 firmware: round watch face with RTC, NTP sync, touch,
// buttons, battery and screen-off light sleep.
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_sleep.h>
#include <esp_sntp.h>
#include <sys/time.h>

#include "board.h"
#include "display.h"
#include "hw.h"
#include "motion.h"
#include "compass.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef WIFI_SSID
#define WIFI_SSID ""
#define WIFI_PASSWORD ""
#endif

// ---- Settings ----------------------------------------------------------------
// POSIX TZ string for Bulgaria (EET/EEST). Change for another zone.
static const char *kTimeZone = "EET-2EEST,M3.5.0/3,M10.5.0/4";
static const uint32_t kScreenTimeoutMs = 15000;
static const uint8_t kBrightness[] = {40, 100, 170, 255};
static const uint32_t kStepGoal = 10000;
// Average step length for the distance estimate
static const float kStepLengthM = 0.75f;
#define USE_LIGHT_SLEEP 1

// ---- Colors ------------------------------------------------------------------
static const uint16_t C_BG = 0x0000;
static const uint16_t C_TEXT = 0xFFFF;
static const uint16_t C_DIM = 0x7BEF;     // grey
static const uint16_t C_TICK = 0x4208;    // dark grey
static const uint16_t C_ACCENT = 0xFD20;  // orange
static const uint16_t C_SECOND = 0xF8A2;  // red
static const uint16_t C_OK = 0x37E6;      // green
static const uint16_t C_WARN = 0xFFE0;    // yellow

static const char *kWeekday[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
static const char *kMonth[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                               "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};

static LGFX lcd;
static LGFX_Sprite canvas(&lcd);

enum Face : uint8_t {
    FACE_ANALOG = 0,
    FACE_DIGITAL,
    FACE_STEPS,
    FACE_STOPWATCH,
    FACE_TIMER,
    FACE_ALARM,
    FACE_COMPASS,
    FACE_INFO,
    FACE_COUNT
};

static Face face = FACE_ANALOG;
static uint8_t brightness_idx = 1;
static uint32_t last_activity = 0;
static bool time_ok = false;
static bool ntp_synced = false;
static bool touch_was_down = false;
static bool ignore_touch_until_release = false;
static uint8_t battery_pct = 0;
static uint16_t battery_mv_cached = 0;
static bool charging = false;
static uint32_t battery_updated = 0;
// Short message drawn over the current face, e.g. the name of a pressed button
static char toast_text[32] = "";
static uint32_t toast_until = 0;

// Stopwatch. millis() keeps counting during light sleep.
static bool sw_running = false;
static uint32_t sw_started = 0;
static uint32_t sw_elapsed = 0;  // time counted before the last start

// Countdown timer
static const uint8_t kTimerMinutes[] = {1, 2, 3, 5, 10, 15, 20, 30, 45, 60};
static uint8_t timer_preset = 3;  // 5 minutes
static bool timer_running = false;
static uint32_t timer_ends = 0;
static uint32_t timer_left = 5UL * 60UL * 1000UL;  // while paused or stopped

// Alert: the screen stays on and the motor buzzes until dismissed
static bool alerting = false;
static const char *alert_title = "";
static uint32_t alert_started = 0;
static uint32_t alert_next_buzz = 0;
static const uint32_t kAlertMaxMs = 60000;

// Daily alarm, local time, kept in flash
static Preferences alarm_prefs;
static bool alarm_on = false;
static uint8_t alarm_hour = 7;
static uint8_t alarm_minute = 0;

// Where the last touch was, for the alarm face
static int16_t touch_x = 0;
static int16_t touch_y = 0;

// ================================ Time ========================================

static void set_system_time(time_t utc) {
    struct timeval tv = {.tv_sec = utc, .tv_usec = 0};
    settimeofday(&tv, nullptr);
}

// Compile time of this firmware (local time of the build machine): a usable
// fallback when the RTC lost power and there is no Wi-Fi.
static time_t build_time() {
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4] = {0};
    struct tm t = {};
    sscanf(__DATE__, "%3s %d %d", mon, &t.tm_mday, &t.tm_year);
    sscanf(__TIME__, "%d:%d:%d", &t.tm_hour, &t.tm_min, &t.tm_sec);
    t.tm_mon = (strstr(months, mon) - months) / 3;
    t.tm_year -= 1900;
    t.tm_isdst = -1;
    return mktime(&t);  // uses TZ
}

static bool ntp_sync() {
    if (strlen(WIFI_SSID) == 0) {
        return false;
    }
    log_i("Connecting to Wi-Fi '%s'", WIFI_SSID);
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 12000) {
        delay(200);
    }
    bool ok = false;
    if (WiFi.status() == WL_CONNECTED) {
        configTzTime(kTimeZone, "pool.ntp.org", "time.google.com");
        t0 = millis();
        while (sntp_get_sync_status() != SNTP_SYNC_STATUS_COMPLETED && millis() - t0 < 10000) {
            delay(100);
        }
        ok = sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;
        if (ok) {
            rtc_write(time(nullptr));
            log_i("NTP sync ok, RTC updated");
        }
        else {
            log_w("NTP sync timed out");
        }
    }
    else {
        log_w("Wi-Fi connect failed");
    }
    esp_sntp_stop();
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    return ok;
}

static void time_init() {
    setenv("TZ", kTimeZone, 1);
    tzset();
    time_t utc;
    if (rtc_valid() && rtc_read(utc) && utc > 1700000000) {
        set_system_time(utc);
        time_ok = true;
        log_i("Time from RTC");
    }
    else {
        set_system_time(build_time());
        rtc_write(time(nullptr));
        log_w("RTC invalid, using firmware build time");
    }
}

// ================================ Drawing =====================================

static void polar(float deg, float r, int &x, int &y) {
    float a = (deg - 90.0f) * DEG_TO_RAD;
    x = 120 + (int)lroundf(cosf(a) * r);
    y = 120 + (int)lroundf(sinf(a) * r);
}

static void hand(float deg, float len, float tail, float width, uint16_t color) {
    int x0, y0, x1, y1;
    polar(deg + 180.0f, tail, x0, y0);
    polar(deg, len, x1, y1);
    canvas.drawWideLine(x0, y0, x1, y1, width, color);
}

static void draw_battery_text(int y) {
    char buf[16];
    snprintf(buf, sizeof(buf), charging ? "+%u%%" : "%u%%", battery_pct);
    uint16_t col = charging ? C_OK : (battery_pct <= 15 ? C_SECOND : C_DIM);
    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(col);
    canvas.drawString(buf, 120, y);
}

static void draw_analog(const struct tm &t) {
    for (int i = 0; i < 60; i++) {
        int x0, y0, x1, y1;
        bool hour_mark = i % 5 == 0;
        polar(i * 6.0f, 118, x0, y0);
        polar(i * 6.0f, hour_mark ? 104 : 112, x1, y1);
        canvas.drawWideLine(x0, y0, x1, y1, hour_mark ? 2.0f : 0.8f,
                            i == 0 ? C_ACCENT : (hour_mark ? C_TEXT : C_TICK));
    }

    canvas.setFont(&fonts::Font4);
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(C_DIM);
    canvas.drawString("12", 120, 30);
    canvas.drawString("3", 210, 120);
    canvas.drawString("6", 120, 210);
    canvas.drawString("9", 30, 120);

    char buf[16];
    snprintf(buf, sizeof(buf), "%s %d", kWeekday[t.tm_wday], t.tm_mday);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(C_ACCENT);
    canvas.drawString(buf, 120, 72);
    draw_battery_text(168);

    float sec = t.tm_sec;
    float min = t.tm_min + sec / 60.0f;
    float hr = (t.tm_hour % 12) + min / 60.0f;
    hand(hr * 30.0f, 56, 12, 4.0f, C_TEXT);
    hand(min * 6.0f, 86, 14, 2.6f, C_TEXT);
    hand(sec * 6.0f, 96, 20, 1.0f, C_SECOND);
    canvas.fillSmoothCircle(120, 120, 5, C_SECOND);
    canvas.fillSmoothCircle(120, 120, 2, C_BG);
}

static void draw_digital(const struct tm &t) {
    // Battery ring: 270 degrees, gap at the bottom
    float span = 270.0f * battery_pct / 100.0f;
    canvas.fillArc(120, 120, 112, 117, 135, 405, C_TICK);
    if (span > 0) {
        canvas.fillArc(120, 120, 112, 117, 135, 135 + span,
                       charging ? C_OK : (battery_pct <= 15 ? C_SECOND : C_ACCENT));
    }

    char buf[24];
    snprintf(buf, sizeof(buf), "%02d:%02d", t.tm_hour, t.tm_min);
    canvas.setFont(&fonts::Font7);
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(C_TEXT);
    canvas.drawString(buf, 120, 108);

    snprintf(buf, sizeof(buf), "%02d", t.tm_sec);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(C_ACCENT);
    canvas.drawString(buf, 120, 158);

    snprintf(buf, sizeof(buf), "%s %d %s", kWeekday[t.tm_wday], t.tm_mday, kMonth[t.tm_mon]);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(C_DIM);
    canvas.drawString(buf, 120, 58);
    draw_battery_text(190);
}

static void draw_info(const struct tm &t) {
    char buf[40];
    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(middle_center);
    int y = 40;
    auto line = [&](const char *label, const char *value, uint16_t col) {
        canvas.setTextColor(C_DIM);
        canvas.drawString(label, 120, y);
        canvas.setTextColor(col);
        canvas.drawString(value, 120, y + 16);
        y += 34;
    };
    line("BOARD", "T-Watch 2021 " BOARD_REV_NAME, C_TEXT);
    snprintf(buf, sizeof(buf), "%u mV  %u%%%s", battery_mv_cached, battery_pct, charging ? "  CHG" : "");
    line("BATTERY", buf, charging ? C_OK : C_TEXT);
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
             t.tm_hour, t.tm_min);
    line(ntp_synced ? "TIME (NTP)" : (time_ok ? "TIME (RTC)" : "TIME (BUILD)"), buf,
         time_ok || ntp_synced ? C_TEXT : C_WARN);
    float ax = 0;
    float ay = 0;
    float az = 0;
    motion_read_g(ax, ay, az);
    snprintf(buf, sizeof(buf), "X %+.2f  Y %+.2f  Z %+.2f", ax, ay, az);
    line("ACCEL (g)", buf, C_TEXT);
    snprintf(buf, sizeof(buf), "%u KB + PSRAM %u KB", ESP.getFreeHeap() / 1024, ESP.getFreePsram() / 1024);
    line("MEMORY", buf, C_TEXT);
}

static void show_toast(const char *text) {
    strlcpy(toast_text, text, sizeof(toast_text));
    toast_until = millis() + 1500;
}

static void draw_toast() {
    if ((int32_t)(millis() - toast_until) >= 0) {
        return;
    }
    canvas.fillRoundRect(40, 96, 160, 48, 12, C_TICK);
    canvas.drawRoundRect(40, 96, 160, 48, 12, C_ACCENT);
    canvas.setFont(&fonts::Font4);
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(C_TEXT);
    canvas.drawString(toast_text, 120, 121);
}

static void draw_steps() {
    uint32_t steps = motion_steps_today();
    float done = steps >= kStepGoal ? 1.0f : (float)steps / kStepGoal;

    // Progress ring towards the daily goal, starting at the top
    canvas.fillArc(120, 120, 104, 114, 0, 360, C_TICK);
    if (done > 0) {
        canvas.fillArc(120, 120, 104, 114, 270, 270 + 360.0f * done, steps >= kStepGoal ? C_OK : C_ACCENT);
    }

    char buf[24];
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(C_DIM);
    canvas.drawString("STEPS TODAY", 120, 62);

    snprintf(buf, sizeof(buf), "%lu", (unsigned long)steps);
    canvas.setFont(&fonts::Font7);
    canvas.setTextColor(C_TEXT);
    canvas.drawString(buf, 120, 112);

    snprintf(buf, sizeof(buf), "%.2f km", steps * kStepLengthM / 1000.0f);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(C_ACCENT);
    canvas.drawString(buf, 120, 158);

    snprintf(buf, sizeof(buf), "goal %lu", (unsigned long)kStepGoal);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(C_DIM);
    canvas.drawString(buf, 120, 186);
}

static uint32_t stopwatch_ms() {
    if (sw_running) {
        return sw_elapsed + (millis() - sw_started);
    }
    return sw_elapsed;
}

static uint32_t timer_ms_left() {
    if (!timer_running) {
        return timer_left;
    }
    int32_t left = (int32_t)(timer_ends - millis());
    return left > 0 ? (uint32_t)left : 0;
}

static uint32_t timer_preset_ms() {
    return (uint32_t)kTimerMinutes[timer_preset] * 60UL * 1000UL;
}

static void draw_hint(const char *text) {
    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(C_DIM);
    canvas.drawString(text, 120, 196);
}

static void draw_stopwatch() {
    uint32_t ms = stopwatch_ms();
    uint32_t total_s = ms / 1000;
    char buf[24];

    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(sw_running ? C_OK : C_DIM);
    canvas.drawString(sw_running ? "STOPWATCH - RUNNING" : "STOPWATCH", 120, 58);

    if (total_s >= 3600) {
        snprintf(buf, sizeof(buf), "%lu:%02lu:%02lu", total_s / 3600, (total_s / 60) % 60, total_s % 60);
    }
    else {
        snprintf(buf, sizeof(buf), "%02lu:%02lu", total_s / 60, total_s % 60);
    }
    canvas.setFont(&fonts::Font7);
    canvas.setTextColor(C_TEXT);
    canvas.drawString(buf, 120, 112);

    snprintf(buf, sizeof(buf), ".%lu", (ms / 100) % 10);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(C_ACCENT);
    canvas.drawString(buf, 120, 158);

    draw_hint(sw_running ? "tap: stop" : "tap: start   BTN3: reset");
}

static void draw_timer() {
    uint32_t left = timer_ms_left();
    uint32_t total = timer_preset_ms();
    float part = total > 0 ? (float)left / total : 0;
    if (part > 1.0f) {
        part = 1.0f;
    }

    canvas.fillArc(120, 120, 104, 114, 0, 360, C_TICK);
    if (part > 0) {
        canvas.fillArc(120, 120, 104, 114, 270, 270 + 360.0f * part, timer_running ? C_OK : C_ACCENT);
    }

    // Round up, so the display shows 00:00 only when the time is up
    uint32_t s = (left + 999) / 1000;
    char buf[24];
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(timer_running ? C_OK : C_DIM);
    canvas.drawString(timer_running ? "TIMER - RUNNING" : "TIMER", 120, 58);

    snprintf(buf, sizeof(buf), "%02lu:%02lu", s / 60, s % 60);
    canvas.setFont(&fonts::Font7);
    canvas.setTextColor(C_TEXT);
    canvas.drawString(buf, 120, 112);

    snprintf(buf, sizeof(buf), "%u min", kTimerMinutes[timer_preset]);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(C_ACCENT);
    canvas.drawString(buf, 120, 158);

    if (timer_running) {
        draw_hint("tap: pause");
    }
    else {
        draw_hint("tap: start   BTN3: minutes");
    }
}

static void draw_alert() {
    bool on = ((millis() - alert_started) / 500) % 2 == 0;
    canvas.fillScreen(on ? C_ACCENT : C_BG);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(on ? C_BG : C_ACCENT);
    canvas.drawString(alert_title, 120, 110);
    canvas.setFont(&fonts::Font2);
    canvas.drawString("tap or press a button", 120, 150);
}

static void alert_start(const char *title) {
    alerting = true;
    alert_title = title;
    alert_started = millis();
    alert_next_buzz = 0;
}

static void alert_stop() {
    alerting = false;
    digitalWrite(PIN_MOTOR, LOW);
}

// The RTC keeps UTC: find the next local hour:minute and program its UTC time.
// Called again after each alarm, so a summer/winter time change is followed.
static void alarm_apply() {
    alarm_prefs.putBool("on", alarm_on);
    alarm_prefs.putUChar("hour", alarm_hour);
    alarm_prefs.putUChar("minute", alarm_minute);
    if (!alarm_on) {
        rtc_alarm_disable();
        return;
    }
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    t.tm_hour = alarm_hour;
    t.tm_min = alarm_minute;
    t.tm_sec = 0;
    t.tm_isdst = -1;
    time_t next = mktime(&t);
    if (next <= now) {
        t.tm_mday += 1;
        t.tm_isdst = -1;
        next = mktime(&t);
    }
    struct tm u;
    gmtime_r(&next, &u);
    rtc_alarm_set(u.tm_hour, u.tm_min);
}

static void alarm_init() {
    alarm_prefs.begin("alarm", false);
    alarm_on = alarm_prefs.getBool("on", false);
    alarm_hour = alarm_prefs.getUChar("hour", 7);
    alarm_minute = alarm_prefs.getUChar("minute", 0);
    alarm_apply();
}

static void draw_alarm() {
    char buf[8];
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(alarm_on ? C_OK : C_DIM);
    canvas.drawString(alarm_on ? "ALARM - ON" : "ALARM - OFF", 120, 58);

    // Hours and minutes are drawn apart, so each can be tapped
    canvas.setFont(&fonts::Font7);
    canvas.setTextColor(alarm_on ? C_TEXT : C_DIM);
    snprintf(buf, sizeof(buf), "%02u", alarm_hour);
    canvas.drawString(buf, 78, 112);
    snprintf(buf, sizeof(buf), "%02u", alarm_minute);
    canvas.drawString(buf, 162, 112);
    canvas.fillCircle(120, 100, 4, C_ACCENT);
    canvas.fillCircle(120, 124, 4, C_ACCENT);

    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(C_DIM);
    canvas.drawString("+1 h", 78, 152);
    canvas.drawString("+5 min", 162, 152);
    draw_hint("BTN3: on / off");
}

static float compass_x = 0;
static float compass_y = 0;
static float compass_heading = 0;
static bool compass_has_data = false;
static uint32_t calibration_ends = 0;
static const uint32_t kCalibrationMs = 20000;

static void draw_compass() {
    float x = 0;
    float y = 0;
    float heading = 0;
    if (compass_read(x, y, heading)) {
        compass_x = x;
        compass_y = y;
        compass_heading = heading;
        compass_has_data = true;
    }

    canvas.setTextDatum(middle_center);
    if (compass_calibrating()) {
        int32_t left = (int32_t)(calibration_ends - millis());
        canvas.setFont(&fonts::Font4);
        canvas.setTextColor(C_ACCENT);
        canvas.drawString("CALIBRATING", 120, 90);
        canvas.setFont(&fonts::Font2);
        canvas.setTextColor(C_TEXT);
        canvas.drawString("turn the watch slowly", 120, 125);
        canvas.drawString("in all directions", 120, 143);
        char buf[16];
        snprintf(buf, sizeof(buf), "%ld s", left > 0 ? (long)(left / 1000 + 1) : 0L);
        canvas.setTextColor(C_DIM);
        canvas.drawString(buf, 120, 175);
        return;
    }

    // Dial: the letters stay with the world, so they turn against the heading
    canvas.drawCircle(120, 120, 112, C_TICK);
    const char *names[] = {"N", "E", "S", "W"};
    canvas.setFont(&fonts::Font4);
    for (int i = 0; i < 4; i++) {
        int px = 0;
        int py = 0;
        polar(i * 90.0f - compass_heading, 96, px, py);
        canvas.setTextColor(i == 0 ? C_SECOND : C_DIM);
        canvas.drawString(names[i], px, py);
    }
    // Needle to the north
    int nx = 0;
    int ny = 0;
    polar(-compass_heading, 70, nx, ny);
    canvas.drawWideLine(120, 120, nx, ny, 4.0f, C_SECOND);
    canvas.fillSmoothCircle(120, 120, 5, C_TEXT);

    char buf[24];
    snprintf(buf, sizeof(buf), "%03.0f", compass_heading);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(C_TEXT);
    canvas.drawString(compass_has_data ? buf : "---", 120, 160);

    snprintf(buf, sizeof(buf), "X %+.2f  Y %+.2f", compass_x, compass_y);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(C_DIM);
    canvas.drawString(buf, 120, 186);
    if (!compass_calibrated()) {
        canvas.setTextColor(C_WARN);
        canvas.drawString("BTN3: calibrate", 120, 204);
    }
}

static void render() {
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    canvas.fillScreen(C_BG);
    if (alerting) {
        draw_alert();
        canvas.pushSprite(0, 0);
        return;
    }
    switch (face) {
        case FACE_ANALOG:
            draw_analog(t);
            break;
        case FACE_DIGITAL:
            draw_digital(t);
            break;
        case FACE_STEPS:
            draw_steps();
            break;
        case FACE_STOPWATCH:
            draw_stopwatch();
            break;
        case FACE_TIMER:
            draw_timer();
            break;
        case FACE_ALARM:
            draw_alarm();
            break;
        case FACE_COMPASS:
            draw_compass();
            break;
        default:
            draw_info(t);
            break;
    }
    draw_toast();
    canvas.pushSprite(0, 0);
}

static void update_battery(bool force = false) {
    if (!force && millis() - battery_updated < 5000) {
        return;
    }
    battery_mv_cached = battery_mv();
    battery_pct = battery_percent();
    charging = battery_charging();
    battery_updated = millis();
}

// ================================ Sleep =======================================

// Watches the accelerometer for a moment after the arm moved: true if the
// display turns up towards the face and stays there.
static bool wrist_raised() {
    uint8_t face_up_count = 0;
    for (int i = 0; i < 16; i++) {
        delay(50);
        if (motion_face_up()) {
            face_up_count++;
            if (face_up_count >= 3) {
                return true;
            }
        }
        else {
            face_up_count = 0;
        }
    }
    return false;
}

// Called after a GPIO wake-up from light sleep. GPIO32 is shared by touch,
// the RTC and the accelerometer, so find out what it was.
static bool should_wake_screen() {
    if (digitalRead(PIN_BTN_1) == LOW || digitalRead(PIN_BTN_2) == LOW || digitalRead(PIN_BTN_3) == LOW) {
        return true;
    }
    uint8_t events = motion_poll();
    if (events & (MOTION_TILT | MOTION_DOUBLE_TAP)) {
        return true;
    }
    if (events & MOTION_ANY) {
        bool raised = wrist_raised();
        // Clear events from the check itself, so the line is released before sleeping
        motion_poll();
        return raised;
    }
    // Touch or RTC
    return true;
}

static void sleep_until_wake() {
#if USE_LIGHT_SLEEP
    log_i("Screen off, light sleep");
    Serial.flush();
    lcd.setBrightness(0);
    lcd.sleep();
    digitalWrite(PIN_MOTOR, LOW);
    compass_stop();

    const gpio_num_t pins[] = {(gpio_num_t)PIN_BTN_1, (gpio_num_t)PIN_BTN_2, (gpio_num_t)PIN_BTN_3,
                               (gpio_num_t)PIN_TOUCH_INT};
    for (auto p : pins) {
        gpio_wakeup_enable(p, GPIO_INTR_LOW_LEVEL);
    }
    // Release the accelerometer's latched interrupt line first, or the
    // watch would wake up again at once
    motion_poll();
    esp_sleep_enable_gpio_wakeup();
    while (true) {
        // Wake up once a minute anyway to keep the battery reading fresh, or
        // earlier when the countdown timer ends
        uint64_t sleep_us = 60ULL * 1000000ULL;
        if (timer_running) {
            uint64_t left_us = (uint64_t)timer_ms_left() * 1000ULL + 1000ULL;
            if (left_us < sleep_us) {
                sleep_us = left_us;
            }
        }
        esp_sleep_enable_timer_wakeup(sleep_us);
        esp_light_sleep_start();
        if (esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_GPIO) {
            // Timer wake-up: start a new step count at midnight even while asleep
            motion_tick(time(nullptr));
            if (timer_running && timer_ms_left() == 0) {
                break;
            }
            continue;
        }
        if (should_wake_screen()) {
            break;
        }
    }

    for (auto p : pins) {
        gpio_wakeup_disable(p);
    }
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    // gpio_wakeup_enable() reconfigured the pins' interrupt type; restore inputs
    buttons_init();
    pinMode(PIN_TOUCH_INT, INPUT);

    lcd.wakeup();
    if (face == FACE_COMPASS) {
        compass_start();
    }
    update_battery(true);
    render();
    lcd.setBrightness(kBrightness[brightness_idx]);
    ignore_touch_until_release = true;
    log_i("Woke up");
#else
    lcd.setBrightness(0);
    while (buttons_poll() == BTN_NONE) {
        TouchPoint tp;
        if (touch_read(tp) && tp.down) {
            break;
        }
        delay(50);
    }
    lcd.setBrightness(kBrightness[brightness_idx]);
    ignore_touch_until_release = true;
#endif
    last_activity = millis();
}

// ================================ Main ========================================

static void splash(const char *msg) {
    canvas.fillScreen(C_BG);
    canvas.setFont(&fonts::Font4);
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(C_ACCENT);
    canvas.drawString("T-Watch", 120, 100);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(C_DIM);
    canvas.drawString(msg, 120, 135);
    canvas.pushSprite(0, 0);
}

void setup() {
    power_init();  // first: keep the watch powered
    Serial.begin(115200);
    delay(50);
    Serial.printf("T-Watch 2021 %s, flash %u KB, PSRAM %u KB\n", BOARD_REV_NAME, ESP.getFlashChipSize() / 1024,
                  ESP.getPsramSize() / 1024);

    motor_init();
    buttons_init();
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 400000);

    lcd.init();
    lcd.setBrightness(0);
    // Full 16-bit frame buffer is 112 KB; fall back to 8-bit if RAM is short.
    // The 16-bit frame buffer (112 KB) goes to PSRAM; internal RAM stays free for Wi-Fi and BLE
    canvas.setPsram(true);
    canvas.setColorDepth(16);
    if (!canvas.createSprite(240, 240)) {
        log_w("16-bit sprite failed, using 8-bit");
        canvas.setColorDepth(8);
        canvas.createSprite(240, 240);
    }
    splash("starting...");
    lcd.setBrightness(kBrightness[brightness_idx]);

    touch_init();
    rtc_init();
    time_init();
    motion_init();
    motion_tick(time(nullptr));
    alarm_init();
    compass_init();
    update_battery(true);

    if (strlen(WIFI_SSID) > 0) {
        splash("syncing time...");
        ntp_synced = ntp_sync();
        if (ntp_synced) {
            time_ok = true;
        }
    }

    motor_buzz(60);
    last_activity = millis();
    render();
}

// A tap on the screen: an action on the stopwatch and timer faces,
// otherwise the next face
static void on_tap() {
    motor_buzz(25);
    if (alerting) {
        alert_stop();
        return;
    }
    if (face == FACE_STOPWATCH) {
        if (sw_running) {
            sw_elapsed = stopwatch_ms();
            sw_running = false;
        }
        else {
            sw_started = millis();
            sw_running = true;
        }
        return;
    }
    if (face == FACE_TIMER) {
        if (timer_running) {
            timer_left = timer_ms_left();
            timer_running = false;
        }
        else {
            if (timer_left == 0) {
                timer_left = timer_preset_ms();
            }
            timer_ends = millis() + timer_left;
            timer_running = true;
        }
        return;
    }
    if (face == FACE_ALARM) {
        // Taps on the hours or the minutes change them; elsewhere: next face
        if (touch_y > 70 && touch_y < 170) {
            if (touch_x < 120) {
                alarm_hour = (alarm_hour + 1) % 24;
            }
            else {
                alarm_minute = (alarm_minute + 5) % 60;
            }
            alarm_on = true;
            alarm_apply();
            return;
        }
    }
    face = (Face)((face + 1) % FACE_COUNT);
}

void loop() {
    static uint32_t last_render = 0;
    static uint32_t last_motion = 0;
    motor_loop();
    update_battery();

    // The RTC alarm keeps GPIO32 low until its flag is cleared
    static uint32_t last_alarm_check = 0;
    if (alarm_on && millis() - last_alarm_check >= 1000) {
        last_alarm_check = millis();
        if (rtc_alarm_fired()) {
            rtc_alarm_clear();
            alarm_apply();
            face = FACE_ALARM;
            alert_start("ALARM");
        }
    }

    // Countdown finished
    if (timer_running && timer_ms_left() == 0) {
        timer_running = false;
        timer_left = timer_preset_ms();
        face = FACE_TIMER;
        alert_start("TIME'S UP");
    }

    if (alerting) {
        last_activity = millis();
        if ((int32_t)(millis() - alert_next_buzz) >= 0) {
            motor_buzz(400);
            alert_next_buzz = millis() + 800;
        }
        if (millis() - alert_started > kAlertMaxMs) {
            alert_stop();
        }
    }

    ButtonId button = buttons_poll();
    if (button != BTN_NONE && alerting) {
        alert_stop();
        last_activity = millis();
        last_render = 0;
        button = BTN_NONE;
    }

    switch (button) {
        case BTN_1:  // screen off now
            sleep_until_wake();
            return;
        case BTN_2:  // next face
            face = (Face)((face + 1) % FACE_COUNT);
            motor_buzz(25);
            last_activity = millis();
            last_render = 0;
            break;
        case BTN_3:
            if (face == FACE_STOPWATCH && !sw_running) {
                sw_elapsed = 0;
            }
            else if (face == FACE_TIMER && !timer_running) {
                timer_preset = (timer_preset + 1) % sizeof(kTimerMinutes);
                timer_left = timer_preset_ms();
            }
            else if (face == FACE_ALARM) {
                alarm_on = !alarm_on;
                alarm_apply();
            }
            else if (face == FACE_COMPASS && !compass_calibrating()) {
                compass_calibration_start();
                calibration_ends = millis() + kCalibrationMs;
            }
            else {
                brightness_idx = (brightness_idx + 1) % sizeof(kBrightness);
                lcd.setBrightness(kBrightness[brightness_idx]);
            }
            motor_buzz(25);
            last_activity = millis();
            last_render = 0;
            break;
        default:
            break;
    }

    TouchPoint tp;
    if (touch_read(tp)) {
        if (tp.down) {
            last_activity = millis();
            touch_x = tp.x;
            touch_y = tp.y;
        }
        if (!tp.down && touch_was_down) {  // released: a tap switches the face
            if (ignore_touch_until_release) {
                ignore_touch_until_release = false;
            }
            else {
                on_tap();
                last_render = 0;
            }
        }
        touch_was_down = tp.down;
    }

    if (millis() - last_motion >= 250) {
        last_motion = millis();
        uint8_t events = motion_poll();
        // A gesture while the screen is on keeps it on; plain movement doesn't
        if (events & (MOTION_TILT | MOTION_DOUBLE_TAP)) {
            last_activity = millis();
        }
        motion_tick(time(nullptr));
    }

    // The magnetometer only runs while its face is shown
    static bool compass_running = false;
    if ((face == FACE_COMPASS) != compass_running) {
        compass_running = face == FACE_COMPASS;
        if (compass_running) {
            compass_start();
        }
        else {
            compass_stop();
        }
    }
    if (compass_calibrating()) {
        last_activity = millis();
        if ((int32_t)(millis() - calibration_ends) >= 0) {
            compass_calibration_finish();
            motor_buzz(200);
        }
    }

    if (millis() - last_activity > kScreenTimeoutMs) {
        sleep_until_wake();
        return;
    }

    // Analog face moves the second hand smoothly-ish at 5 fps; the running
    // stopwatch shows tenths; others at 2 fps
    uint32_t period = 500;
    if (face == FACE_ANALOG || alerting) {
        period = 200;
    }
    if (face == FACE_STOPWATCH && sw_running) {
        period = 100;
    }
    if (face == FACE_COMPASS) {
        period = 100;
    }
    if (millis() - last_render >= period) {
        render();
        last_render = millis();
    }
    delay(10);
}

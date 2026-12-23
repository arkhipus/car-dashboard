// Car Dashboard: Inclinometer + GPS Speedometer
// ESP32-S3 SuperMini, MPU6050/MPU6500, GPS module, GC9A01 240x240 round display
// LazyDays Creation 
// Button (GPIO5, INPUT_PULLUP, to GND):
//   short press : switch Screen1 (inclinometer) <-> Screen2 (speedometer)
//   long press  : Screen1 -> re-zero inclinometer (keep still), Screen2 -> reset odometer

#include <Arduino.h>
#include <lvgl.h>
#include <Wire.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>
#include "Mpu6500Driver.hpp"
#include <TinyGPSPlus.h>
#include <Preferences.h>

#include <LovyanGFX.hpp>
#include "LGFX_GC9A01.hpp"

extern "C"
{
#include "ui.h"
#include "ui_Screen1.h"
#include "ui_Screen2.h"
}

// ---------------- Pins ----------------
#define PIN_BL   8  // Display backlight
#define PIN_SCL  3  // IMU
#define PIN_SDA  4  // IMU
#define GPS_TX   7  // ESP32 TX -> GPS RX
#define GPS_RX   6  // ESP32 RX <- GPS TX
#define PIN_BTN  5  // Screen switch button (to GND)

// ---------------- Button timing ----------------
static const uint32_t DEBOUNCE_MS = 30;
static const uint32_t LONG_PRESS_MS = 1500;
static const uint32_t GPS_TIMEOUT_MS = 2000;

// ---------------- Display (GC9A01, config in LGFX_GC9A01.hpp) ----------------
LGFX display;

static const uint16_t screenWidth = 240;
static const uint16_t screenHeight = 240;

static lv_disp_draw_buf_t draw_buf;
static lv_color_t buf1[screenWidth * 20];
static lv_color_t buf2[screenWidth * 20];

void my_disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p)
{
    uint32_t w = area->x2 - area->x1 + 1;
    uint32_t h = area->y2 - area->y1 + 1;

    display.startWrite();
    display.setAddrWindow(area->x1, area->y1, w, h);
    display.pushImage(area->x1, area->y1, w, h, (uint16_t *)&color_p->full);
    display.endWrite();

    lv_disp_flush_ready(disp);
}

void my_touchpad_read(lv_indev_drv_t *indev, lv_indev_data_t *data)
{
    data->state = LV_INDEV_STATE_RELEASED;
}

// ---------------- Screen state ----------------
static uint8_t currentScreen = 1; // 1 = inclinometer, 2 = speedometer

// =====================================================================
//                            INCLINOMETER
// =====================================================================
// Gauge: 0 at top, clockwise. Roll zero at 270 deg (left), pitch zero at 90 deg (right).
// +-40 deg of tilt spans 54 deg of gauge arc -> 1.35 gauge deg per tilt deg.
static const float MAX_TILT = 40.0f;
static const float GAUGE_DEG_PER_DEG = 1.35f;

// Car icon rotation: flip the sign if an icon tilts the wrong way
static const float ROLL_ICON_SIGN = 1.0f;
static const float PITCH_ICON_SIGN = -1.0f;

static int32_t lastRollAng = -1, lastPitchAng = -1;
static int32_t lastRollIcon = -1, lastPitchIcon = -1;
static int lastRollLbl = -1000, lastPitchLbl = -1000;

static inline int32_t wrapAngle(float deg) // deg -> LVGL 0.1 deg units, 0..3599
{
    int32_t a = (int32_t)lroundf(deg * 10.0f) % 3600;
    if (a < 0) a += 3600;
    return a;
}

// pitch: deg, + = nose up. roll: deg, + = right side down (clockwise)
static void setInclination(float pitch, float roll)
{
    // Labels (true values): pitch with sign, roll without
    int rl = (int)lroundf(fabsf(roll));
    int pl = (int)lroundf(pitch);
    if (rl != lastRollLbl)
    {
        lastRollLbl = rl;
        lv_label_set_text_fmt(ui_labelroll, "%d", rl);
    }
    if (pl != lastPitchLbl)
    {
        lastPitchLbl = pl;
        if (pl == 0) lv_label_set_text(ui_labelpitch, "0");
        else lv_label_set_text_fmt(ui_labelpitch, "%+d", pl);
    }

    // Pointers and icons capped at +-40
    if (pitch > MAX_TILT) pitch = MAX_TILT;
    if (pitch < -MAX_TILT) pitch = -MAX_TILT;
    if (roll > MAX_TILT) roll = MAX_TILT;
    if (roll < -MAX_TILT) roll = -MAX_TILT;

    // Roll pointer: clockwise roll -> clockwise rotation
    int32_t rollAng = wrapAngle(roll * GAUGE_DEG_PER_DEG);
    if (rollAng != lastRollAng)
    {
        lastRollAng = rollAng;
        lv_img_set_angle(ui_rollpointer, rollAng);
    }

    // Pitch pointer: +pitch moves toward the top (counter-clockwise on the right side)
    int32_t pitchAng = wrapAngle(-pitch * GAUGE_DEG_PER_DEG);
    if (pitchAng != lastPitchAng)
    {
        lastPitchAng = pitchAng;
        lv_img_set_angle(ui_pitchpointer, pitchAng);
    }

    // Car icons
    int32_t rollIcon = wrapAngle(roll * ROLL_ICON_SIGN);
    if (rollIcon != lastRollIcon)
    {
        lastRollIcon = rollIcon;
        lv_img_set_angle(ui_rollicon, rollIcon);
    }
    int32_t pitchIcon = wrapAngle(pitch * PITCH_ICON_SIGN);
    if (pitchIcon != lastPitchIcon)
    {
        lastPitchIcon = pitchIcon;
        lv_img_set_angle(ui_pitchicon, pitchIcon);
    }
}

// ---------------- MPU6050 / MPU6500 ----------------
// Flip these if the display moves the wrong way for your mounting
static const float ROLL_SIGN = -1.0f;
static const float PITCH_SIGN = 1.0f;
static const float IMU_MOUNT_PITCH_DEG = 12.0f; // Sensor +X points up and leans toward the car's front

static const float ALPHA = 0.98f; // complementary filter: gyro weight (higher = smoother, slower drift correction)
static const float GPS_ACCEL_THRESHOLD = 0.8f; // m/s^2
static const float ACCEL_RESIDUAL_THRESHOLD = 3.0f; // degrees
static const float ACCEL_MAGNITUDE_ERROR_THRESHOLD = 1.0f; // m/s^2
static const uint32_t GPS_MOTION_HOLD_MS = 1500;
static const uint32_t IMU_MOTION_HOLD_MS = 500;

Adafruit_MPU6050 mpu;
Mpu6500Driver mpu6500;
HardwareSerial GPSSerial(1);
TinyGPSPlus gps;
Preferences prefs;
static bool preferencesOk = false;
static bool sensorOk = false;
static const uint8_t MPU_I2C_ADDRESS = 0x68;
static const uint8_t MPU6500_WHO_AM_I = 0x70;
enum class ImuModel : uint8_t
{
    None,
    Mpu6050,
    Mpu6500
};
static ImuModel imuModel = ImuModel::None;
static const uint32_t CALIBRATION_VERSION = 2;
struct SensorCalibration
{
    uint32_t version;
    float gyroBiasRoll;
    float gyroBiasPitch;
    float rollOffset;
    float pitchOffset;
};

static float gyroBiasRoll = 0, gyroBiasPitch = 0; // rad/s in vehicle axes
static float rollOffset = 0, pitchOffset = 0; // accel angle offsets from calibration
static float rollDeg = 0, pitchDeg = 0;
static float mountSin = 0, mountCos = 1;
static uint32_t sensorLastUs = 0;
static uint32_t accelCorrectionDisabledUntilMs = 0;
static uint32_t lastGpsSpeedAge = UINT32_MAX;
static uint32_t previousGpsSampleMs = 0;
static float previousGpsSpeedMps = 0;
static float previousGpsCourseDeg = 0;
static bool previousGpsSampleValid = false;
static bool previousGpsCourseValid = false;

static bool readImuEvents(sensors_event_t &accel, sensors_event_t &gyro, sensors_event_t &temp)
{
    if (imuModel == ImuModel::Mpu6050)
        return mpu.getEvent(&accel, &gyro, &temp);
    if (imuModel == ImuModel::Mpu6500)
        return mpu6500.getEvent(&accel, &gyro, &temp);
    return false;
}

static bool beginImu()
{
    Wire.setPins(PIN_SDA, PIN_SCL);
    if (!Wire.begin())
    {
        Serial.println("Could not start I2C.");
        return false;
    }

    uint8_t identity;
    if (!Mpu6500Driver::readIdentity(Wire, MPU_I2C_ADDRESS, identity))
    {
        Serial.println("No IMU responded at I2C address 0x68.");
        return false;
    }

    if (identity == 0x68)
    {
        if (!mpu.begin(MPU_I2C_ADDRESS, &Wire))
        {
            Serial.println("MPU6050 initialization failed.");
            return false;
        }

        Wire.setClock(400000);
        mpu.setAccelerometerRange(MPU6050_RANGE_2_G);
        mpu.setGyroRange(MPU6050_RANGE_500_DEG);
        mpu.setFilterBandwidth(MPU6050_BAND_44_HZ);
        imuModel = ImuModel::Mpu6050;
        Serial.println("Initialized MPU6050.");
        return true;
    }

    if (identity == MPU6500_WHO_AM_I)
    {
        Wire.setClock(400000);
        if (!mpu6500.begin(Wire, MPU_I2C_ADDRESS))
        {
            Serial.println("MPU6500 initialization failed.");
            return false;
        }

        imuModel = ImuModel::Mpu6500;
        Serial.println("Initialized MPU6500.");
        return true;
    }

    Serial.printf("Unsupported IMU at 0x68 (WHO_AM_I=0x%02X).\n", identity);
    return false;
}

static void suspendAccelCorrection(uint32_t nowMs, uint32_t durationMs)
{
    uint32_t untilMs = nowMs + durationMs;
    if ((int32_t)(untilMs - accelCorrectionDisabledUntilMs) > 0)
        accelCorrectionDisabledUntilMs = untilMs;
}

static void updateGpsMotion()
{
    if (!gps.speed.isValid())
    {
        lastGpsSpeedAge = UINT32_MAX;
        return;
    }

    uint32_t speedAge = gps.speed.age();
    if (speedAge >= GPS_TIMEOUT_MS)
    {
        lastGpsSpeedAge = UINT32_MAX;
        return;
    }
    if (speedAge >= lastGpsSpeedAge)
    {
        lastGpsSpeedAge = speedAge;
        return;
    }
    lastGpsSpeedAge = speedAge;

    uint32_t sampleMs = millis() - speedAge;
    float speedMps = gps.speed.kmph() / 3.6f;
    bool courseValid = gps.course.isValid() && gps.course.age() < GPS_TIMEOUT_MS;
    float courseDeg = courseValid ? gps.course.deg() : 0.0f;
    if (!isfinite(speedMps) || (courseValid && !isfinite(courseDeg)))
        return;

    if (previousGpsSampleValid)
    {
        float dt = (sampleMs - previousGpsSampleMs) * 0.001f;
        if (dt >= 0.25f && dt <= 2.5f)
        {
            float longitudinalAccel = fabsf(speedMps - previousGpsSpeedMps) / dt;
            float lateralAccel = 0.0f;
            if (courseValid && previousGpsCourseValid)
            {
                float courseDelta = courseDeg - previousGpsCourseDeg;
                if (courseDelta > 180.0f) courseDelta -= 360.0f;
                if (courseDelta < -180.0f) courseDelta += 360.0f;
                float averageSpeed = (speedMps + previousGpsSpeedMps) * 0.5f;
                lateralAccel = averageSpeed * fabsf(courseDelta * DEG_TO_RAD) / dt;
            }

            if (longitudinalAccel > GPS_ACCEL_THRESHOLD ||
                lateralAccel > GPS_ACCEL_THRESHOLD)
                suspendAccelCorrection(millis(), GPS_MOTION_HOLD_MS);
        }
    }

    previousGpsSampleMs = sampleMs;
    previousGpsSpeedMps = speedMps;
    previousGpsCourseDeg = courseDeg;
    previousGpsCourseValid = courseValid;
    previousGpsSampleValid = true;
}

static void accelAngles(const sensors_event_t &a, float &roll, float &pitch,
                        float rollZero, float pitchZero)
{
    float forward = mountSin * a.acceleration.x + mountCos * a.acceleration.z;
    float right = a.acceleration.y;
    float up = mountCos * a.acceleration.x - mountSin * a.acceleration.z;

    roll = atan2f(right, up) * RAD_TO_DEG - rollZero;
    pitch = atan2f(forward, sqrtf(right * right + up * up)) * RAD_TO_DEG - pitchZero;
}

static bool loadSensorCalibration()
{
    if (!preferencesOk || prefs.getBytesLength("imu_cal") != sizeof(SensorCalibration))
        return false;

    SensorCalibration calibration;
    if (prefs.getBytes("imu_cal", &calibration, sizeof(calibration)) != sizeof(calibration) ||
        calibration.version != CALIBRATION_VERSION ||
        !isfinite(calibration.gyroBiasRoll) || !isfinite(calibration.gyroBiasPitch) ||
        !isfinite(calibration.rollOffset) || !isfinite(calibration.pitchOffset))
        return false;

    gyroBiasRoll = calibration.gyroBiasRoll;
    gyroBiasPitch = calibration.gyroBiasPitch;
    rollOffset = calibration.rollOffset;
    pitchOffset = calibration.pitchOffset;
    return true;
}

// Keep the board still: average gyro bias and gravity angles, then persist as one NVS blob.
static bool calibrateSensor()
{
    if (!sensorOk || !preferencesOk)
        return false;

    const int N = 200;
    float sgRoll = 0, sgPitch = 0, sr = 0, sp = 0;

    for (int i = 0; i < N; i++)
    {
        sensors_event_t a, g, t;
        if (!readImuEvents(a, g, t))
            return false;

        float r, p;
        accelAngles(a, r, p, 0, 0);
        float accelMagnitude = sqrtf(a.acceleration.x * a.acceleration.x +
                                     a.acceleration.y * a.acceleration.y +
                                     a.acceleration.z * a.acceleration.z);
        if (!isfinite(r) || !isfinite(p) ||
            !isfinite(g.gyro.x) || !isfinite(g.gyro.y) ||
            !isfinite(accelMagnitude) || accelMagnitude < 6.0f || accelMagnitude > 13.0f)
            return false;

        float gyroRoll = mountSin * g.gyro.x + mountCos * g.gyro.z;
        float gyroPitch = g.gyro.y;
        sgRoll += gyroRoll;
        sgPitch += gyroPitch;
        sr += r;
        sp += p;
        delay(5);
    }

    SensorCalibration calibration = {
        CALIBRATION_VERSION,
        sgRoll / N,
        sgPitch / N,
        sr / N,
        sp / N};
    if (prefs.putBytes("imu_cal", &calibration, sizeof(calibration)) != sizeof(calibration))
        return false;

    gyroBiasRoll = calibration.gyroBiasRoll;
    gyroBiasPitch = calibration.gyroBiasPitch;
    rollOffset = calibration.rollOffset;
    pitchOffset = calibration.pitchOffset;
    rollDeg = 0;
    pitchDeg = 0;
    sensorLastUs = 0; // restart dt timing
    return true;
}

// ~100 Hz, non-blocking
static void updateSensor()
{
    uint32_t nowUs = micros();
    if (sensorLastUs == 0) { sensorLastUs = nowUs; return; }

    float dt = (nowUs - sensorLastUs) * 1e-6f;
    if (dt < 0.01f) return;
    sensorLastUs = nowUs;
    if (dt > 0.1f) dt = 0.1f;

    sensors_event_t a, g, t;
    if (!readImuEvents(a, g, t))
        return;

    float accRoll, accPitch;
    accelAngles(a, accRoll, accPitch, rollOffset, pitchOffset);

    float gyroRoll = mountSin * g.gyro.x + mountCos * g.gyro.z;
    float gyroPitch = g.gyro.y;
    float gx = (gyroRoll - gyroBiasRoll) * RAD_TO_DEG; // roll rate
    float gy = (gyroPitch - gyroBiasPitch) * RAD_TO_DEG; // pitch rate

    float predictedRoll = rollDeg + gx * dt;
    float predictedPitch = pitchDeg + gy * dt;
    float rollResidual = accRoll - predictedRoll;
    float pitchResidual = accPitch - predictedPitch;
    float residual = sqrtf(rollResidual * rollResidual + pitchResidual * pitchResidual);
    float accelMagnitude = sqrtf(a.acceleration.x * a.acceleration.x +
                                 a.acceleration.y * a.acceleration.y +
                                 a.acceleration.z * a.acceleration.z);
    uint32_t nowMs = millis();

    if (residual > ACCEL_RESIDUAL_THRESHOLD ||
        fabsf(accelMagnitude - SENSORS_GRAVITY_STANDARD) > ACCEL_MAGNITUDE_ERROR_THRESHOLD)
        suspendAccelCorrection(nowMs, IMU_MOTION_HOLD_MS);

    bool motionDetected = (int32_t)(accelCorrectionDisabledUntilMs - nowMs) > 0;
    float accelCorrection = motionDetected ? 0.0f : (1.0f - ALPHA);
    rollDeg = predictedRoll + accelCorrection * rollResidual;
    pitchDeg = predictedPitch + accelCorrection * pitchResidual;
}

// =====================================================================
//                            SPEEDOMETER
// =====================================================================
// Set false to display km/h and km instead of mph and miles.
static constexpr bool DISPLAY_SPEED_IN_MPH = true;
static constexpr float KMH_TO_MPH = 0.621371f;

// Odometer (NVS)
static uint32_t odoKm = 0;     // saved whole km
static float odoFracKm = 0.0f; // unsaved part of the current km

// Gauge
const float MAX_DISPLAY_SPEED = DISPLAY_SPEED_IN_MPH ? 120.0f : 180.0f;
const float NEEDLE_ZERO_DEG = 240.0f;  // 0, clockwise from straight up
const float NEEDLE_SWEEP_DEG = 240.0f; // 240 -> 360 -> 120

const float SPEED_DEADBAND_KMH = 0.8f;
const float NEEDLE_SMOOTH = 0.15f; // 0..1, lower = smoother

static float targetSpeed = 0.0f; // configured display units from GPS
static float shownNeedle = 0.0f; // smoothed display speed driving the needle
static int32_t lastNeedleAngle = -1;
static int32_t lastSpeedInt = -2;
static int32_t lastSats = -2;
static int32_t lastOdoKm = -1;

static int32_t speedToAngle(float displaySpeed)
{
    if (displaySpeed < 0) displaySpeed = 0;
    if (displaySpeed > MAX_DISPLAY_SPEED) displaySpeed = MAX_DISPLAY_SPEED;

    float deg = NEEDLE_ZERO_DEG + (displaySpeed / MAX_DISPLAY_SPEED) * NEEDLE_SWEEP_DEG;
    int32_t a = (int32_t)(deg * 10.0f + 0.5f);
    return a % 3600; // LVGL angle: 0.1 deg units
}

static void maskGaugeText(int16_t x, int16_t y, uint16_t width, uint16_t height)
{
    lv_obj_t *mask = lv_obj_create(ui_Screen2);
    lv_obj_remove_style_all(mask);
    lv_obj_set_pos(mask, x, y);
    lv_obj_set_size(mask, width, height);
    lv_obj_set_style_bg_color(mask, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(mask, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(mask, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(mask, 0, LV_PART_MAIN);
    lv_obj_clear_flag(mask, LV_OBJ_FLAG_SCROLLABLE);
}

static void addGaugeLabel(const char *text, int16_t centerX, int16_t centerY)
{
    lv_obj_t *label = lv_label_create(ui_Screen2);
    lv_label_set_text(label, text);
    lv_obj_set_align(label, LV_ALIGN_CENTER);
    lv_obj_set_x(label, centerX - screenWidth / 2);
    lv_obj_set_y(label, centerY - screenHeight / 2);
    lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_font(label, &ui_font_Font2, LV_PART_MAIN);
}

static void configureMphGaugeFace()
{
    if (!DISPLAY_SPEED_IN_MPH)
        return;

    const int16_t oldLabelMasks[][4] = {
        {27, 161, 20, 20}, {15, 116, 33, 18}, {25, 78, 32, 20},
        {42, 44, 32, 20}, {81, 20, 34, 20}, {119, 20, 42, 20},
        {156, 42, 36, 20}, {181, 77, 40, 20}, {184, 116, 40, 18},
        {173, 157, 44, 24}};
    for (const auto &mask : oldLabelMasks)
        maskGaugeText(mask[0], mask[1], mask[2], mask[3]);

    maskGaugeText(94, 150, 52, 20);

    const char *labels[] = {"0", "20", "40", "60", "80", "100", "120"};
    const int16_t labelCenters[][2] = {
        {38, 168}, {31, 104}, {62, 51}, {120, 30},
        {178, 51}, {209, 104}, {198, 168}};
    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i)
        addGaugeLabel(labels[i], labelCenters[i][0], labelCenters[i][1]);
    addGaugeLabel("mph", 120, 160);
}

// Runs always (odometer keeps counting); labels only touched when Screen2 is shown
static void updateGPS(bool updateLabels)
{
    bool speedOk = gps.speed.isValid() && gps.speed.age() < GPS_TIMEOUT_MS;
    float speedKmh = 0.0f;

    if (speedOk)
    {
        speedKmh = gps.speed.kmph();
        if (speedKmh < SPEED_DEADBAND_KMH) speedKmh = 0.0f;
        targetSpeed = DISPLAY_SPEED_IN_MPH ? speedKmh * KMH_TO_MPH : speedKmh;
    }
    else
    {
        targetSpeed = 0.0f;
    }

    // Keep odometer storage and integration metric for compatibility with saved data.
    static uint32_t lastOdoMs = 0;
    uint32_t nowMs = millis();
    float dtH = (nowMs - lastOdoMs) / 3600000.0f;
    lastOdoMs = nowMs;
    if (speedOk && speedKmh > 0.0f && dtH < 0.001f) // ignore gaps > 3.6 s
    {
        odoFracKm += speedKmh * dtH;
        if (odoFracKm >= 1.0f)
        {
            uint32_t whole = (uint32_t)odoFracKm;
            odoKm += whole;
            odoFracKm -= whole;
            prefs.putUInt("km", odoKm);
        }
    }

    if (!updateLabels) return;

    if ((int32_t)odoKm != lastOdoKm)
    {
        lastOdoKm = odoKm;
        if (DISPLAY_SPEED_IN_MPH)
            lv_label_set_text_fmt(ui_mileagelabel, "%.1f mi", odoKm * KMH_TO_MPH);
        else
            lv_label_set_text_fmt(ui_mileagelabel, "%lu km", (unsigned long)odoKm);
    }

    // Speed label
    int32_t speedInt = speedOk ? (int32_t)(targetSpeed + 0.5f) : -1;
    if (speedInt != lastSpeedInt)
    {
        lastSpeedInt = speedInt;
        if (speedInt < 0)
            lv_label_set_text(ui_speedlabel, "--");
        else
            lv_label_set_text_fmt(ui_speedlabel, "%d", (int)speedInt);
    }

    // Satellite label
    int32_t sats = gps.satellites.isValid() ? (int32_t)gps.satellites.value() : -1;
    if (sats != lastSats)
    {
        lastSats = sats;
        if (sats < 0)
            lv_label_set_text(ui_gpslabel, "--");
        else
            lv_label_set_text_fmt(ui_gpslabel, "%d", (int)sats);
    }
}

static void updateNeedle()
{
    shownNeedle += (targetSpeed - shownNeedle) * NEEDLE_SMOOTH;
    if (fabsf(targetSpeed - shownNeedle) < 0.05f)
        shownNeedle = targetSpeed;

    int32_t angle = speedToAngle(shownNeedle);
    if (angle != lastNeedleAngle)
    {
        lastNeedleAngle = angle;
        lv_img_set_angle(ui_needle, angle);
    }
}

// =====================================================================
//                       SCREEN SWITCH + BUTTON
// =====================================================================
static void showScreen(uint8_t s)
{
    currentScreen = s;

    // Invalidate caches so the newly shown screen redraws everything
    lastRollAng = lastPitchAng = lastRollIcon = lastPitchIcon = -1;
    lastRollLbl = lastPitchLbl = -1000;
    lastNeedleAngle = -1;
    lastSpeedInt = -2;
    lastSats = -2;
    lastOdoKm = -1;

    lv_scr_load(s == 1 ? ui_Screen1 : ui_Screen2); // instant switch
}

static lv_obj_t *showCalibrationOverlay()
{
    lv_obj_t *overlay = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(overlay);
    lv_obj_set_size(overlay, screenWidth, screenHeight);
    lv_obj_center(overlay);
    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(overlay, 0, LV_PART_MAIN);
    lv_obj_clear_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *label = lv_label_create(overlay);
    lv_label_set_text(label, "ZEROING\nKEEP STILL");
    lv_obj_set_style_text_font(label, &ui_font_Font2, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(label);

    lv_refr_now(NULL);
    return label;
}

static void onLongPress()
{
    if (currentScreen == 1)
    {
        lv_obj_t *label = showCalibrationOverlay();
        bool success = calibrateSensor();
        lv_label_set_text(label, success ? "SUCCESS\nZERO SET" : "ERROR\nZERO FAILED");
        lv_refr_now(NULL);
        delay(1200);
        lv_obj_del(lv_obj_get_parent(label));
        lv_refr_now(NULL);
    }
    else
    {
        odoKm = 0;
        odoFracKm = 0.0f;
        prefs.putUInt("km", 0);
        lastOdoKm = -1; // force label refresh
    }
}

static void handleButton(uint32_t now)
{
    static bool lastRaw = HIGH, stable = HIGH, longDone = false;
    static uint32_t lastChange = 0, pressAt = 0;

    bool raw = digitalRead(PIN_BTN);
    if (raw != lastRaw)
    {
        lastRaw = raw;
        lastChange = now;
    }

    if ((now - lastChange) >= DEBOUNCE_MS && raw != stable)
    {
        stable = raw;
        if (stable == LOW)
        {
            pressAt = now;
            longDone = false;
        }
        else if (!longDone) // released after a short press
        {
            showScreen(currentScreen == 1 ? 2 : 1);
        }
    }

    if (stable == LOW && !longDone && (now - pressAt) >= LONG_PRESS_MS)
    {
        longDone = true;
        onLongPress();
    }
}

// =====================================================================
void setup()
{
    Serial.begin(115200);
    delay(500);
    mountSin = sinf(IMU_MOUNT_PITCH_DEG * DEG_TO_RAD);
    mountCos = cosf(IMU_MOUNT_PITCH_DEG * DEG_TO_RAD);

    pinMode(PIN_BL, OUTPUT);
    digitalWrite(PIN_BL, HIGH);
    pinMode(PIN_BTN, INPUT_PULLUP);

    display.init();
    display.setRotation(0);
    display.setSwapBytes(true);

    lv_init();
    lv_disp_draw_buf_init(&draw_buf, buf1, buf2, screenWidth * 20);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = screenWidth;
    disp_drv.ver_res = screenHeight;
    disp_drv.flush_cb = my_disp_flush;
    disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = my_touchpad_read;
    lv_indev_drv_register(&indev_drv);

    ui_init(); // loads Screen1

    // Initial UI state
    setInclination(0, 0);
    lv_label_set_text(ui_speedlabel, "--");
    lv_label_set_text(ui_gpslabel, "--");
    lv_img_set_angle(ui_needle, speedToAngle(0));
    configureMphGaugeFace();

    // GPS + odometer
    GPSSerial.begin(9600, SERIAL_8N1, GPS_RX, GPS_TX);
    preferencesOk = prefs.begin("odo", false);
    if (preferencesOk)
    {
        odoKm = prefs.getUInt("km", 0);
        if (loadSensorCalibration())
            Serial.println("Loaded saved IMU calibration.");
        else
            Serial.println("No saved IMU calibration; hold the button to zero.");
    }
    else
    {
        Serial.println("Could not open NVS; odometer and calibration will not persist.");
    }

    // MPU6050 / MPU6500
    sensorOk = beginImu();

    Serial.printf("Free heap: %u, largest block: %u\n",
                  (unsigned)ESP.getFreeHeap(),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

void loop()
{
    static uint32_t lastTick = 0;
    static uint32_t lastIncl = 0;
    static uint32_t lastGpsUpdate = 0;
    static uint32_t lastNeedleUpdate = 0;
    static uint32_t lastPrint = 0;

    uint32_t now = millis();
    lv_tick_inc(now - lastTick);
    lastTick = now;

    handleButton(now);

    // Feed GPS parser
    while (GPSSerial.available())
        gps.encode(GPSSerial.read());

    updateGpsMotion();

    // Inclinometer filter always runs
    if (sensorOk) updateSensor();

    // GPS values / odometer always run, labels only on Screen2
    if (now - lastGpsUpdate >= 100)
    {
        lastGpsUpdate = now;
        updateGPS(currentScreen == 2);
    }

    if (currentScreen == 1)
    {
        if (now - lastIncl >= 20)
        {
            lastIncl = now;
            if (sensorOk) setInclination(pitchDeg * PITCH_SIGN, rollDeg * ROLL_SIGN);
        }
    }
    else
    {
        if (now - lastNeedleUpdate >= 20)
        {
            lastNeedleUpdate = now;
            updateNeedle();
        }
    }

    if (sensorOk && now - lastPrint >= 100) // Serial debug
    {
        lastPrint = now;
        Serial.printf("pitch: %.1f  roll: %.1f\n", pitchDeg, rollDeg);
    }

    lv_timer_handler();
}

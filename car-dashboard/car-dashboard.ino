// Car Dashboard: Inclinometer + GPS Speedometer + Compass + Elevation
// ESP32-S3 SuperMini, MPU6050, GPS module, GC9A01 240x240 round display
// LazyDays Creation 
// Button (GPIO5, INPUT_PULLUP, to GND):
//   short press : cycle inclinometer, speedometer, compass, and elevation
//   long press  : calibrate, reset odometer, or reset elevation profile by screen

#include <Arduino.h>
#include <lvgl.h>
#include <Wire.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>
#include <TinyGPSPlus.h>
#include <Preferences.h>
#include <stdio.h>
#include <string.h>

#include <LovyanGFX.hpp>
#include "LGFX_GC9A01.hpp"

extern "C"
{
#include "ui.h"
#include "ui_Screen1.h"
#include "ui_Screen2.h"
#include "ui_Screen3.h"
#include "ui_Screen4.h"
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
static uint8_t currentScreen = 1; // 1 = inclinometer, 2 = speedometer, 3 = compass, 4 = elevation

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

// ---------------- MPU6050 ----------------
// Flip these if the display moves the wrong way for your mounting
static const float ROLL_SIGN = -1.0f;
static const float PITCH_SIGN = 1.0f;
static const float IMU_MOUNT_PITCH_DEG = 12.0f; // Sensor +X points up and leans toward the car's front
static const float COMPASS_MOUNT_PITCH_DEG = IMU_MOUNT_PITCH_DEG;

static const float ALPHA = 0.98f; // complementary filter: gyro weight (higher = smoother, slower drift correction)
static const float GPS_ACCEL_THRESHOLD = 0.8f; // m/s^2
static const float GPS_MOTION_MIN_SPEED_MPS = 5.0f; // Ignore noisy GPS acceleration below 18 km/h.
static const float ACCEL_MAGNITUDE_ERROR_THRESHOLD = 1.0f; // m/s^2
static const uint32_t GPS_MOTION_HOLD_MS = 1500;
static const uint32_t IMU_MOTION_HOLD_MS = 500;
static const float ODOMETER_START_SPEED_KMH = 10.0f;
static const float ODOMETER_STOP_SPEED_KMH = 6.0f;
static const uint32_t ODOMETER_MOTION_CONFIRM_MS = 3000;

Adafruit_MPU6050 mpu;
HardwareSerial GPSSerial(1);
TinyGPSPlus gps;
Preferences prefs;
static bool preferencesOk = false;
static bool sensorOk = false;
static const uint8_t MPU_I2C_ADDRESS = 0x68;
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

static const uint8_t QMC_I2C_ADDRESS = 0x0D;
static const uint32_t COMPASS_CALIBRATION_VERSION = 7;
static const uint32_t COMPASS_CALIBRATION_MS = 30000;
static const uint32_t COMPASS_POLL_INTERVAL_MS = 20;
static const uint32_t COMPASS_MIN_CALIBRATION_SAMPLES = 100;
static const int32_t COMPASS_MIN_HORIZONTAL_SPAN = 200;

struct CompassCalibration
{
    uint32_t version;
    float leftOffset;
    float forwardOffset;
    float leftScale;
    float forwardScale;
};

Preferences compassPrefs;
static bool compassPreferencesOk = false;
static bool compassOk = false;
static bool compassCalibrated = false;
static bool compassCalibrating = false;
static bool compassReadError = false;
static bool compassHeadingValid = false;
static float compassXOffset = 0;
static float compassZOffset = 0;
static float compassScaleLeft = 1;
static float compassScaleForward = 1;
static float filteredCompassHeading = 0;
static float compassMountSin = 0;
static float compassMountCos = 1;
static uint32_t compassCalibrationStartedMs = 0;
static uint32_t compassCalibrationSampleCount = 0;
static uint32_t compassCalibrationStatusPollCount = 0;
static uint32_t compassCalibrationReadyCount = 0;
static uint32_t lastCompassDiagnosticMs = 0;
static uint32_t lastCompassInitAttemptMs = 0;
static uint32_t lastCompassMissingLogMs = UINT32_MAX;
static bool compassInitAttempted = false;
static bool initialCompassCalibrationStarted = false;
static int32_t compassMinX = 32767;
static int32_t compassMaxX = -32768;
static int32_t compassMinZ = 32767;
static int32_t compassMaxZ = -32768;

static const uint8_t COMPASS_RESULT_NONE = 0;
static const uint8_t COMPASS_RESULT_SAVED = 1;
static const uint8_t COMPASS_RESULT_FAILED = 2;
static const uint8_t COMPASS_RESULT_STORAGE_ERROR = 3;
static const uint8_t COMPASS_STATUS_SENSOR_MISSING = 0;
static const uint8_t COMPASS_STATUS_SENSOR_ERROR = 1;
static const uint8_t COMPASS_STATUS_CALIBRATING = 2;
static const uint8_t COMPASS_STATUS_CALIBRATION_SAVED = 3;
static const uint8_t COMPASS_STATUS_CALIBRATION_FAILED = 4;
static const uint8_t COMPASS_STATUS_STORAGE_ERROR = 5;
static const uint8_t COMPASS_STATUS_NEEDS_CALIBRATION = 6;
static const uint8_t COMPASS_STATUS_READY = 7;

static uint8_t compassCalibrationResult = COMPASS_RESULT_NONE;
static uint32_t compassResultVisibleUntilMs = 0;
static int32_t lastCompassHeadingDisplay = -2;
static int32_t lastCompassDialAngle = -1;
static int lastCompassStatusDisplay = -1;

static const uint8_t ELEVATION_PROFILE_CAPACITY = 64;
static const float ELEVATION_PROFILE_INITIAL_SPACING_MILES = 0.15f;
static const float ELEVATION_FILTER_ALPHA = 0.25f;
static const float ELEVATION_MIN_MOVING_SPEED_KMH = 3.0f;
static const float ELEVATION_MAX_SEGMENT_METERS = 250.0f;
static const float METERS_TO_FEET = 3.28084f;
static const float METERS_TO_MILES = 0.000621371f;
static const float ELEVATION_SAVE_DISTANCE_MILES = 0.5f;
static const uint32_t ELEVATION_SAVE_INTERVAL_MS = 300000;
static const uint32_t ELEVATION_SAVE_RETRY_MS = 30000;
static const uint32_t ELEVATION_PROFILE_VERSION = 1;

struct ElevationProfileStorage
{
    uint32_t version;
    uint8_t sampleCount;
    uint8_t flags;
    uint8_t reserved[2];
    float sampleSpacingMiles;
    float nextSampleMiles;
    float tripDistanceMiles;
    float filteredFeet;
    float minimumFeet;
    float maximumFeet;
    float profile[ELEVATION_PROFILE_CAPACITY];
};
static_assert(sizeof(ElevationProfileStorage) <= 512,
              "Elevation profile NVS record should remain compact.");

Preferences elevationPrefs;
static bool elevationPreferencesOk = false;
static float elevationProfile[ELEVATION_PROFILE_CAPACITY] = {};
static uint8_t elevationProfileCount = 0;
static float elevationProfileSpacingMiles = ELEVATION_PROFILE_INITIAL_SPACING_MILES;
static float elevationNextSampleMiles = 0;
static float elevationTripDistanceMiles = 0;
static float elevationFilteredFeet = 0;
static float elevationMinimumFeet = 0;
static float elevationMaximumFeet = 0;
static bool elevationFilterInitialized = false;
static bool elevationCurrentValid = false;
static bool elevationTripExtremesValid = false;
static bool elevationPreviousLocationValid = false;
static bool elevationChartDirty = true;
static bool elevationPersistenceDirty = false;
static bool elevationHasStoredProfile = false;
static double elevationPreviousLatitude = 0;
static double elevationPreviousLongitude = 0;
static uint32_t lastElevationLocationAge = UINT32_MAX;
static float elevationLastSavedDistanceMiles = 0;
static uint32_t elevationLastSaveMs = 0;
static uint32_t elevationLastSaveAttemptMs = 0;
static uint32_t elevationResetNoticeUntilMs = 0;

static void showScreen(uint8_t screen);

static bool readImuEvents(sensors_event_t &accel, sensors_event_t &gyro, sensors_event_t &temp)
{
    return mpu.getEvent(&accel, &gyro, &temp);
}

static bool beginImu()
{
    Wire.setPins(PIN_SDA, PIN_SCL);
    if (!Wire.begin())
    {
        Serial.println("Could not start I2C.");
        return false;
    }

    if (!mpu.begin(MPU_I2C_ADDRESS, &Wire))
    {
        Serial.println("MPU6050 initialization failed.");
        return false;
    }

    Wire.setClock(400000);
    mpu.setAccelerometerRange(MPU6050_RANGE_2_G);
    mpu.setGyroRange(MPU6050_RANGE_500_DEG);
    mpu.setFilterBandwidth(MPU6050_BAND_44_HZ);
    Serial.println("Initialized MPU6050.");
    return true;
}

static bool qmcWriteRegister(uint8_t reg, uint8_t value)
{
    Wire.beginTransmission(QMC_I2C_ADDRESS);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

static bool qmcReadRegisters(uint8_t reg, uint8_t *data, uint8_t length)
{
    Wire.beginTransmission(QMC_I2C_ADDRESS);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0)
        return false;

    if (Wire.requestFrom(QMC_I2C_ADDRESS, length) != length)
    {
        while (Wire.available())
            Wire.read();
        return false;
    }

    for (uint8_t i = 0; i < length; i++)
        data[i] = Wire.read();

    return true;
}

static bool beginCompass()
{
    Wire.beginTransmission(QMC_I2C_ADDRESS);
    if (Wire.endTransmission() != 0)
        return false;

    // 0x1D selects continuous mode, 200 Hz, +/-8 gauss, and 512x oversampling.
    if (!qmcWriteRegister(0x0B, 0x01) || !qmcWriteRegister(0x09, 0x1D))
    {
        Serial.println("Could not configure QMC5883L.");
        return false;
    }

    Serial.println("Initialized QMC5883L.");
    return true;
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
            float averageSpeed = (speedMps + previousGpsSpeedMps) * 0.5f;
            if (averageSpeed >= GPS_MOTION_MIN_SPEED_MPS)
            {
                float longitudinalAccel = fabsf(speedMps - previousGpsSpeedMps) / dt;
                float lateralAccel = 0.0f;
                if (courseValid && previousGpsCourseValid)
                {
                    float courseDelta = courseDeg - previousGpsCourseDeg;
                    if (courseDelta > 180.0f) courseDelta -= 360.0f;
                    if (courseDelta < -180.0f) courseDelta += 360.0f;
                    lateralAccel = averageSpeed * fabsf(courseDelta * DEG_TO_RAD) / dt;
                }

                if (longitudinalAccel > GPS_ACCEL_THRESHOLD ||
                    lateralAccel > GPS_ACCEL_THRESHOLD)
                    suspendAccelCorrection(millis(), GPS_MOTION_HOLD_MS);
            }
        }
    }

    previousGpsSampleMs = sampleMs;
    previousGpsSpeedMps = speedMps;
    previousGpsCourseDeg = courseDeg;
    previousGpsCourseValid = courseValid;
    previousGpsSampleValid = true;
}

static void accelVehicleAxes(const sensors_event_t &a, float &forward, float &right, float &up)
{
    forward = mountSin * a.acceleration.x + mountCos * a.acceleration.z;
    right = a.acceleration.y;
    up = mountCos * a.acceleration.x - mountSin * a.acceleration.z;
}

static void accelAngles(const sensors_event_t &a, float &roll, float &pitch,
                        float rollZero, float pitchZero)
{
    float forward, right, up;
    accelVehicleAxes(a, forward, right, up);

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

static bool loadCompassCalibration()
{
    if (!compassPreferencesOk ||
        compassPrefs.getBytesLength("mag_cal") != sizeof(CompassCalibration))
        return false;

    CompassCalibration calibration;
    if (compassPrefs.getBytes("mag_cal", &calibration, sizeof(calibration)) != sizeof(calibration) ||
        calibration.version != COMPASS_CALIBRATION_VERSION ||
        !isfinite(calibration.leftOffset) ||
        !isfinite(calibration.forwardOffset) ||
        !isfinite(calibration.leftScale) || calibration.leftScale < 0.1f ||
        calibration.leftScale > 10.0f ||
        !isfinite(calibration.forwardScale) || calibration.forwardScale < 0.1f ||
        calibration.forwardScale > 10.0f)
        return false;

    compassXOffset = calibration.leftOffset;
    compassZOffset = calibration.forwardOffset;
    compassScaleLeft = calibration.leftScale;
    compassScaleForward = calibration.forwardScale;
    compassCalibrated = true;
    return true;
}

static uint8_t compassStatus(uint32_t now)
{
    if (!compassOk)
        return COMPASS_STATUS_SENSOR_MISSING;
    if (compassReadError)
        return COMPASS_STATUS_SENSOR_ERROR;
    if (compassCalibrating)
        return COMPASS_STATUS_CALIBRATING;
    if (compassCalibrationResult != COMPASS_RESULT_NONE &&
        (!compassResultVisibleUntilMs ||
         (int32_t)(compassResultVisibleUntilMs - now) > 0))
    {
        switch (compassCalibrationResult)
        {
        case COMPASS_RESULT_SAVED:
            return COMPASS_STATUS_CALIBRATION_SAVED;
        case COMPASS_RESULT_FAILED:
            return COMPASS_STATUS_CALIBRATION_FAILED;
        case COMPASS_RESULT_STORAGE_ERROR:
            return COMPASS_STATUS_STORAGE_ERROR;
        case COMPASS_RESULT_NONE:
            break;
        }
    }
    return compassCalibrated ? COMPASS_STATUS_READY : COMPASS_STATUS_NEEDS_CALIBRATION;
}

static const char *compassStatusText(uint8_t status)
{
    switch (status)
    {
    case COMPASS_STATUS_SENSOR_MISSING: return "NO QMC5883L";
    case COMPASS_STATUS_SENSOR_ERROR: return "MAG I2C ERROR";
    case COMPASS_STATUS_CALIBRATING: return "ROTATE LEVEL";
    case COMPASS_STATUS_CALIBRATION_SAVED: return "CALIBRATION SAVED";
    case COMPASS_STATUS_CALIBRATION_FAILED: return "CAL FAILED - RETRY";
    case COMPASS_STATUS_STORAGE_ERROR: return "NVS SAVE FAILED";
    case COMPASS_STATUS_NEEDS_CALIBRATION: return "HOLD TO CAL";
    case COMPASS_STATUS_READY: return "";
    }
    return "COMPASS ERROR";
}

static void updateCompassDisplay(uint32_t now)
{
    if (currentScreen != 3 || !ui_compassHeading || !ui_compassStatus)
        return;

    int32_t headingDisplay = -1;
    if (compassOk && !compassReadError && !compassCalibrating &&
        compassCalibrated && compassHeadingValid)
    {
        headingDisplay = (int32_t)lroundf(filteredCompassHeading);
        if (headingDisplay >= 360)
            headingDisplay = 0;
    }

    if (headingDisplay != lastCompassHeadingDisplay)
    {
        lastCompassHeadingDisplay = headingDisplay;
        if (headingDisplay < 0)
            lv_label_set_text(ui_compassHeading, "---");
        else
            lv_label_set_text_fmt(ui_compassHeading, "%03ld", (long)headingDisplay);
    }

    int32_t dialAngle = compassHeadingValid && compassCalibrated && !compassReadError
                            ? wrapAngle(-filteredCompassHeading)
                            : 0;
    if (dialAngle != lastCompassDialAngle)
    {
        lastCompassDialAngle = dialAngle;
        lv_img_set_angle(ui_compassDial, dialAngle);
    }

    uint8_t status = compassStatus(now);
    if ((int)status != lastCompassStatusDisplay)
    {
        lastCompassStatusDisplay = (int)status;
        lv_label_set_text(ui_compassStatus, compassStatusText(status));
    }
}

static bool calculateCompassHeading(float magneticLeft, float magneticForward,
                                    float &heading)
{
    if (!isfinite(magneticLeft) || !isfinite(magneticForward) ||
        (magneticLeft * magneticLeft + magneticForward * magneticForward) < 1.0f)
        return false;

    heading = atan2f(magneticLeft, magneticForward) * RAD_TO_DEG;
    if (heading < 0)
        heading += 360.0f;
    return isfinite(heading);
}

static void setCompassCalibrationResult(uint8_t result, uint32_t now)
{
    compassCalibrationResult = result;
    compassResultVisibleUntilMs =
        result == COMPASS_RESULT_SAVED ? now + 3000 : 0;
}

static void startCompassCalibration(uint32_t now)
{
    if (!compassOk || compassCalibrating)
        return;
    if (!compassPreferencesOk)
    {
        setCompassCalibrationResult(COMPASS_RESULT_STORAGE_ERROR, now);
        updateCompassDisplay(now);
        return;
    }

    compassCalibrating = true;
    compassCalibrationStartedMs = now;
    compassCalibrationSampleCount = 0;
    compassCalibrationStatusPollCount = 0;
    compassCalibrationReadyCount = 0;
    compassMinX = compassMinZ = 32767;
    compassMaxX = compassMaxZ = -32768;
    compassCalibrationResult = COMPASS_RESULT_NONE;
    compassResultVisibleUntilMs = 0;
    updateCompassDisplay(now);
}

static void finishCompassCalibration2D(uint32_t now)
{
    compassCalibrating = false;
    int32_t leftSpan = compassMaxX - compassMinX;
    int32_t forwardSpan = compassMaxZ - compassMinZ;
    Serial.printf("QMC 2D samples=%lu polls=%lu ready=%lu spans=%ld,%ld\n",
                  (unsigned long)compassCalibrationSampleCount,
                  (unsigned long)compassCalibrationStatusPollCount,
                  (unsigned long)compassCalibrationReadyCount,
                  (long)leftSpan, (long)forwardSpan);
    if (compassCalibrationSampleCount < COMPASS_MIN_CALIBRATION_SAMPLES ||
        leftSpan < COMPASS_MIN_HORIZONTAL_SPAN ||
        forwardSpan < COMPASS_MIN_HORIZONTAL_SPAN)
    {
        Serial.println("QMC 2D calibration failed: rotate through a full level circle.");
        setCompassCalibrationResult(COMPASS_RESULT_FAILED, now);
        updateCompassDisplay(now);
        return;
    }

    CompassCalibration calibration = {};
    calibration.version = COMPASS_CALIBRATION_VERSION;
    calibration.leftOffset = (compassMaxX + compassMinX) * 0.5f;
    calibration.forwardOffset = (compassMaxZ + compassMinZ) * 0.5f;
    float leftRadius = leftSpan * 0.5f;
    float forwardRadius = forwardSpan * 0.5f;
    float targetRadius = (leftRadius + forwardRadius) * 0.5f;
    calibration.leftScale = targetRadius / leftRadius;
    calibration.forwardScale = targetRadius / forwardRadius;
    if (!isfinite(calibration.leftScale) || calibration.leftScale < 0.1f ||
        calibration.leftScale > 10.0f || !isfinite(calibration.forwardScale) ||
        calibration.forwardScale < 0.1f || calibration.forwardScale > 10.0f)
    {
        Serial.println("QMC 2D calibration failed: uneven horizontal axis ranges.");
        setCompassCalibrationResult(COMPASS_RESULT_FAILED, now);
        updateCompassDisplay(now);
        return;
    }

    if (compassPrefs.putBytes("mag_cal", &calibration, sizeof(calibration)) != sizeof(calibration))
    {
        Serial.println("QMC5883L calibration could not be saved to NVS.");
        setCompassCalibrationResult(COMPASS_RESULT_STORAGE_ERROR, now);
        updateCompassDisplay(now);
        return;
    }

    compassXOffset = calibration.leftOffset;
    compassZOffset = calibration.forwardOffset;
    compassScaleLeft = calibration.leftScale;
    compassScaleForward = calibration.forwardScale;
    compassCalibrated = true;
    compassHeadingValid = false;
    Serial.printf("QMC 2D offsets=%.1f,%.1f scales=%.3f,%.3f\n",
                  compassXOffset, compassZOffset,
                  compassScaleLeft, compassScaleForward);
    Serial.println("Saved QMC5883L 2D calibration.");
    setCompassCalibrationResult(COMPASS_RESULT_SAVED, now);
    updateCompassDisplay(now);
}

static void updateCompass(uint32_t now)
{
    static uint32_t lastPollMs = 0;
    if (compassCalibrating &&
        now - compassCalibrationStartedMs >= COMPASS_CALIBRATION_MS)
    {
        finishCompassCalibration2D(now);
        return;
    }

    if (!compassOk || now - lastPollMs < COMPASS_POLL_INTERVAL_MS)
    {
        updateCompassDisplay(now);
        return;
    }
    lastPollMs = now;

    if (compassCalibrating)
        compassCalibrationStatusPollCount++;
    uint8_t status;
    if (!qmcReadRegisters(0x06, &status, 1))
    {
        if (!compassReadError)
            Serial.println("QMC5883L I2C read failed.");
        compassReadError = true;
        updateCompassDisplay(now);
        return;
    }
    compassReadError = false;
    if (!(status & 0x01))
    {
        updateCompassDisplay(now);
        return;
    }
    if (compassCalibrating)
        compassCalibrationReadyCount++;

    uint8_t data[6];
    if (!qmcReadRegisters(0x00, data, sizeof(data)))
    {
        if (!compassReadError)
            Serial.println("QMC5883L data read failed.");
        compassReadError = true;
        updateCompassDisplay(now);
        return;
    }
    compassReadError = false;

    int16_t rawX = (int16_t)((uint16_t)data[1] << 8 | data[0]);
    int16_t rawY = (int16_t)((uint16_t)data[3] << 8 | data[2]);
    int16_t rawZ = (int16_t)((uint16_t)data[5] << 8 | data[4]);

    float rawForward = compassMountSin * rawY + compassMountCos * rawZ;
    if (compassCalibrating)
    {
        compassMinX = min(compassMinX, (int32_t)rawX);
        compassMaxX = max(compassMaxX, (int32_t)rawX);
        compassMinZ = min(compassMinZ, (int32_t)lroundf(rawForward));
        compassMaxZ = max(compassMaxZ, (int32_t)lroundf(rawForward));
        compassCalibrationSampleCount++;
    }

    float magneticLeft = (rawX - compassXOffset) * compassScaleLeft;
    float magneticForward = (rawForward - compassZOffset) * compassScaleForward;
    float heading = 0.0f;
    bool calculatedHeading = compassCalibrated &&
                             calculateCompassHeading(magneticLeft, magneticForward, heading);
    if (compassCalibrated)
    {
        if (!calculatedHeading)
            compassHeadingValid = false;
        else if (compassHeadingValid)
        {
            float difference = heading - filteredCompassHeading;
            if (difference > 180.0f) difference -= 360.0f;
            if (difference < -180.0f) difference += 360.0f;
            filteredCompassHeading += 0.20f * difference;
            if (filteredCompassHeading < 0) filteredCompassHeading += 360.0f;
            if (filteredCompassHeading >= 360.0f) filteredCompassHeading -= 360.0f;
        }
        else
        {
            filteredCompassHeading = heading;
            compassHeadingValid = true;
        }
    }

    if (currentScreen == 3 && now - lastCompassDiagnosticMs >= 1000)
    {
        lastCompassDiagnosticMs = now;
        Serial.printf("QMC raw=%d,%d,%d horizontal=%.1f,%.1f heading=%.1f valid=%u cal=%u\n",
                      rawX, rawY, rawZ, magneticLeft, magneticForward, heading,
                      (unsigned)calculatedHeading, (unsigned)compassCalibrated);
    }

    updateCompassDisplay(now);
}

static void serviceCompass(uint32_t now)
{
    while (Serial.available())
    {
        char command = Serial.read();
        if (command == 'R' || command == 'r')
        {
            if (!compassOk || compassCalibrating || !compassPreferencesOk)
            {
                Serial.println("QMC 2D recalibration unavailable right now.");
                continue;
            }

            showScreen(3);
            if (compassPrefs.isKey("mag_cal") && !compassPrefs.remove("mag_cal"))
            {
                Serial.println("QMC saved calibration could not be cleared from NVS.");
                continue;
            }

            compassCalibrated = false;
            compassHeadingValid = false;
            compassXOffset = compassZOffset = 0;
            compassScaleLeft = compassScaleForward = 1;
            initialCompassCalibrationStarted = true;
            startCompassCalibration(now);
            Serial.println("QMC 2D calibration started; rotate level through a full circle.");
        }
    }

    if (!compassOk &&
        (!compassInitAttempted || now - lastCompassInitAttemptMs >= 1000))
    {
        compassInitAttempted = true;
        lastCompassInitAttemptMs = now;
        compassOk = beginCompass();
        if (!compassOk &&
            (lastCompassMissingLogMs == UINT32_MAX ||
             now - lastCompassMissingLogMs >= 5000))
        {
            Serial.println("QMC5883L not responding at I2C address 0x0D; retrying.");
            lastCompassMissingLogMs = now;
        }
    }

    if (compassOk && !compassCalibrated && currentScreen == 3 &&
        !compassCalibrating && !initialCompassCalibrationStarted)
    {
        initialCompassCalibrationStarted = true;
        startCompassCalibration(now);
    }

    updateCompass(now);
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
    float gx = -(gyroRoll - gyroBiasRoll) * RAD_TO_DEG; // roll rate matches accel angle sign
    float gy = (gyroPitch - gyroBiasPitch) * RAD_TO_DEG; // pitch rate

    float predictedRoll = rollDeg + gx * dt;
    float predictedPitch = pitchDeg + gy * dt;
    float accelMagnitude = sqrtf(a.acceleration.x * a.acceleration.x +
                                 a.acceleration.y * a.acceleration.y +
                                 a.acceleration.z * a.acceleration.z);
    uint32_t nowMs = millis();

    if (fabsf(accelMagnitude - SENSORS_GRAVITY_STANDARD) > ACCEL_MAGNITUDE_ERROR_THRESHOLD)
        suspendAccelCorrection(nowMs, IMU_MOTION_HOLD_MS);

    bool motionDetected = (int32_t)(accelCorrectionDisabledUntilMs - nowMs) > 0;
    float accelCorrection = motionDetected ? 0.0f : (1.0f - ALPHA);
    rollDeg = predictedRoll + accelCorrection * (accRoll - predictedRoll);
    pitchDeg = predictedPitch + accelCorrection * (accPitch - predictedPitch);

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

const float SPEED_DISPLAY_DEADBAND_KMH = 3.0f;
const float ODOMETER_DEADBAND_KMH = 0.8f;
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

static void formatElevationFeet(float feet, char *text, size_t textSize)
{
    long roundedFeet = lroundf(feet);
    long absoluteFeet = roundedFeet < 0 ? -roundedFeet : roundedFeet;
    if (absoluteFeet >= 1000)
        snprintf(text, textSize, "%s%ld,%03ld ft",
                 roundedFeet < 0 ? "-" : "",
                 absoluteFeet / 1000, absoluteFeet % 1000);
    else
        snprintf(text, textSize, "%ld ft", roundedFeet);
}

static bool loadElevationProfile()
{
    if (!elevationPreferencesOk ||
        elevationPrefs.getBytesLength("profile") != sizeof(ElevationProfileStorage))
        return false;

    ElevationProfileStorage stored;
    if (elevationPrefs.getBytes("profile", &stored, sizeof(stored)) != sizeof(stored))
        return false;

    bool filterInitialized = (stored.flags & 0x01) != 0;
    bool extremesValid = (stored.flags & 0x02) != 0;
    if (stored.version != ELEVATION_PROFILE_VERSION ||
        stored.sampleCount > ELEVATION_PROFILE_CAPACITY ||
        (stored.flags & ~0x03) != 0 ||
        !isfinite(stored.sampleSpacingMiles) || stored.sampleSpacingMiles <= 0 ||
        stored.sampleSpacingMiles > 1000000.0f ||
        !isfinite(stored.nextSampleMiles) || stored.nextSampleMiles < 0 ||
        stored.nextSampleMiles > 10000000.0f ||
        !isfinite(stored.tripDistanceMiles) || stored.tripDistanceMiles < 0 ||
        stored.tripDistanceMiles > 10000000.0f ||
        (stored.sampleCount > 0 && (!filterInitialized || !extremesValid)) ||
        (extremesValid && (!isfinite(stored.minimumFeet) ||
                           !isfinite(stored.maximumFeet) ||
                           stored.minimumFeet < -2000.0f ||
                           stored.minimumFeet > stored.maximumFeet ||
                           stored.maximumFeet > 40000.0f)) ||
        (filterInitialized && (!isfinite(stored.filteredFeet) ||
                               stored.filteredFeet < -2000.0f ||
                               stored.filteredFeet > 40000.0f)))
        return false;

    for (uint8_t i = 0; i < stored.sampleCount; i++)
    {
        if (!isfinite(stored.profile[i]) ||
            stored.profile[i] < -2000.0f || stored.profile[i] > 40000.0f)
            return false;
    }

    elevationProfileCount = stored.sampleCount;
    elevationProfileSpacingMiles = stored.sampleSpacingMiles;
    elevationNextSampleMiles = stored.nextSampleMiles;
    elevationTripDistanceMiles = stored.tripDistanceMiles;
    elevationFilteredFeet = stored.filteredFeet;
    elevationMinimumFeet = stored.minimumFeet;
    elevationMaximumFeet = stored.maximumFeet;
    elevationFilterInitialized = (stored.flags & 0x01) != 0;
    elevationTripExtremesValid = (stored.flags & 0x02) != 0;
    memcpy(elevationProfile, stored.profile, sizeof(elevationProfile));
    elevationCurrentValid = false;
    elevationPreviousLocationValid = false;
    elevationPersistenceDirty = false;
    elevationHasStoredProfile = elevationProfileCount > 0;
    elevationLastSavedDistanceMiles = elevationTripDistanceMiles;
    elevationLastSaveMs = millis();
    elevationLastSaveAttemptMs = elevationLastSaveMs - ELEVATION_SAVE_RETRY_MS;
    elevationChartDirty = true;
    return true;
}

static bool saveElevationProfile(uint32_t now)
{
    if (!elevationPreferencesOk)
    {
        Serial.println("Elevation profile NVS is unavailable; changes are not persistent.");
        return false;
    }

    elevationLastSaveAttemptMs = now;
    ElevationProfileStorage stored = {};
    stored.version = ELEVATION_PROFILE_VERSION;
    stored.sampleCount = elevationProfileCount;
    stored.flags = (elevationFilterInitialized ? 0x01 : 0) |
                   (elevationTripExtremesValid ? 0x02 : 0);
    stored.sampleSpacingMiles = elevationProfileSpacingMiles;
    stored.nextSampleMiles = elevationNextSampleMiles;
    stored.tripDistanceMiles = elevationTripDistanceMiles;
    stored.filteredFeet = elevationFilteredFeet;
    stored.minimumFeet = elevationMinimumFeet;
    stored.maximumFeet = elevationMaximumFeet;
    memcpy(stored.profile, elevationProfile, sizeof(elevationProfile));

    if (elevationPrefs.putBytes("profile", &stored, sizeof(stored)) != sizeof(stored))
    {
        Serial.println("Could not save elevation profile to NVS.");
        return false;
    }

    elevationPersistenceDirty = false;
    elevationHasStoredProfile = elevationProfileCount > 0;
    elevationLastSavedDistanceMiles = elevationTripDistanceMiles;
    elevationLastSaveMs = now;
    Serial.printf("Saved elevation profile to NVS (%u points, %.1f mi).\n",
                  (unsigned)elevationProfileCount,
                  (double)elevationTripDistanceMiles);
    return true;
}

static void persistElevationProfileIfDue(uint32_t now)
{
    if (!elevationPreferencesOk || !elevationPersistenceDirty)
        return;

    bool firstProfileSave = elevationProfileCount > 0 && !elevationHasStoredProfile;
    bool checkpointDue =
        elevationTripDistanceMiles - elevationLastSavedDistanceMiles >=
            ELEVATION_SAVE_DISTANCE_MILES ||
        now - elevationLastSaveMs >= ELEVATION_SAVE_INTERVAL_MS;
    if (!firstProfileSave && !checkpointDue)
        return;
    if (now - elevationLastSaveAttemptMs < ELEVATION_SAVE_RETRY_MS)
        return;

    saveElevationProfile(now);
}

static void updateElevationChart()
{
    if (!elevationChartDirty || !ui_elevationChart || !ui_elevationSeries)
        return;

    uint16_t chartPointCount = elevationProfileCount < 2 ? 2 : elevationProfileCount;
    lv_chart_set_point_count(ui_elevationChart, chartPointCount);

    if (elevationTripExtremesValid)
    {
        float range = elevationMaximumFeet - elevationMinimumFeet;
        float padding = range < 100.0f ? 50.0f : range * 0.1f;
        lv_coord_t minimum = (lv_coord_t)floorf(elevationMinimumFeet - padding);
        lv_coord_t maximum = (lv_coord_t)ceilf(elevationMaximumFeet + padding);
        lv_chart_set_range(ui_elevationChart, LV_CHART_AXIS_PRIMARY_Y, minimum, maximum);
    }
    else
    {
        lv_chart_set_range(ui_elevationChart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    }

    for (uint16_t i = 0; i < chartPointCount; i++)
    {
        lv_coord_t value = i < elevationProfileCount
                               ? (lv_coord_t)lroundf(elevationProfile[i])
                               : LV_CHART_POINT_NONE;
        lv_chart_set_value_by_id(ui_elevationChart, ui_elevationSeries, i, value);
    }
    lv_chart_refresh(ui_elevationChart);
    elevationChartDirty = false;
}

static void updateElevationDisplay()
{
    if (currentScreen != 4 || !ui_elevationCurrent)
        return;

    static char lastCurrentText[24] = "";
    static char lastDistanceText[20] = "";
    static char lastMinimumText[20] = "";
    static char lastMaximumText[20] = "";
    char text[24];

    if (elevationCurrentValid)
        formatElevationFeet(elevationFilteredFeet, text, sizeof(text));
    else
        snprintf(text, sizeof(text), "--- ft");
    if (strcmp(text, lastCurrentText) != 0)
    {
        strcpy(lastCurrentText, text);
        lv_label_set_text(ui_elevationCurrent, text);
    }

    snprintf(text, sizeof(text), "%.1f mi", (double)elevationTripDistanceMiles);
    if (strcmp(text, lastDistanceText) != 0)
    {
        strcpy(lastDistanceText, text);
        lv_label_set_text(ui_elevationDistance, text);
    }

    if (elevationTripExtremesValid)
    {
        formatElevationFeet(elevationMinimumFeet, text, sizeof(text));
        if (strcmp(text, lastMinimumText) != 0)
        {
            strcpy(lastMinimumText, text);
            lv_label_set_text(ui_elevationMinimum, text);
        }
        formatElevationFeet(elevationMaximumFeet, text, sizeof(text));
        if (strcmp(text, lastMaximumText) != 0)
        {
            strcpy(lastMaximumText, text);
            lv_label_set_text(ui_elevationMaximum, text);
        }
    }
    else
    {
        if (strcmp("-- ft", lastMinimumText) != 0)
        {
            strcpy(lastMinimumText, "-- ft");
            lv_label_set_text(ui_elevationMinimum, "-- ft");
        }
        if (strcmp("-- ft", lastMaximumText) != 0)
        {
            strcpy(lastMaximumText, "-- ft");
            lv_label_set_text(ui_elevationMaximum, "-- ft");
        }
    }

    updateElevationChart();
}

static void appendElevationProfilePoint(float distanceMiles)
{
    if (elevationProfileCount == 0)
    {
        elevationProfile[elevationProfileCount++] = elevationFilteredFeet;
        elevationNextSampleMiles = distanceMiles + elevationProfileSpacingMiles;
        elevationChartDirty = true;
        elevationPersistenceDirty = true;
        return;
    }
    if (distanceMiles < elevationNextSampleMiles)
        return;

    if (elevationProfileCount == ELEVATION_PROFILE_CAPACITY)
    {
        for (uint8_t i = 0; i < ELEVATION_PROFILE_CAPACITY / 2; i++)
            elevationProfile[i] = elevationProfile[i * 2];
        elevationProfile[ELEVATION_PROFILE_CAPACITY / 2 - 1] =
            elevationProfile[ELEVATION_PROFILE_CAPACITY - 1];
        elevationProfileCount = ELEVATION_PROFILE_CAPACITY / 2;
        elevationProfileSpacingMiles *= 2.0f;
    }

    elevationProfile[elevationProfileCount++] = elevationFilteredFeet;
    elevationNextSampleMiles = distanceMiles + elevationProfileSpacingMiles;
    elevationChartDirty = true;
    elevationPersistenceDirty = true;
}

static void resetElevationTrip()
{
    memset(elevationProfile, 0, sizeof(elevationProfile));
    elevationProfileCount = 0;
    elevationProfileSpacingMiles = ELEVATION_PROFILE_INITIAL_SPACING_MILES;
    elevationNextSampleMiles = 0;
    elevationTripDistanceMiles = 0;
    elevationTripExtremesValid = false;
    elevationPreviousLocationValid = false;
    lastElevationLocationAge = UINT32_MAX;
    elevationChartDirty = true;
    elevationPersistenceDirty = true;
    uint32_t now = millis();
    elevationLastSaveMs = now - ELEVATION_SAVE_INTERVAL_MS;
    bool saved = saveElevationProfile(now);
    if (!saved)
        Serial.println("Elevation reset is pending an NVS retry.");
    lv_label_set_text(ui_elevationResetText,
                      saved ? "TRIP RESET" : "RESET NOT SAVED");
    lv_obj_clear_flag(ui_elevationResetNotice, LV_OBJ_FLAG_HIDDEN);
    elevationResetNoticeUntilMs = now + 1500;
    updateElevationDisplay();
    Serial.println("Elevation profile reset.");
}

static void serviceElevation()
{
    uint32_t now = millis();
    persistElevationProfileIfDue(now);
    if (elevationResetNoticeUntilMs &&
        (int32_t)(elevationResetNoticeUntilMs - now) <= 0)
    {
        lv_obj_add_flag(ui_elevationResetNotice, LV_OBJ_FLAG_HIDDEN);
        elevationResetNoticeUntilMs = 0;
    }

    if (!gps.location.isValid() || !gps.altitude.isValid())
    {
        elevationCurrentValid = false;
        elevationPreviousLocationValid = false;
        lastElevationLocationAge = UINT32_MAX;
        updateElevationDisplay();
        return;
    }

    uint32_t locationAge = gps.location.age();
    uint32_t altitudeAge = gps.altitude.age();
    if (locationAge >= GPS_TIMEOUT_MS || altitudeAge >= GPS_TIMEOUT_MS)
    {
        elevationCurrentValid = false;
        elevationPreviousLocationValid = false;
        lastElevationLocationAge = locationAge;
        updateElevationDisplay();
        return;
    }
    if (locationAge >= lastElevationLocationAge)
    {
        updateElevationDisplay();
        return;
    }
    lastElevationLocationAge = locationAge;

    double latitude = gps.location.lat();
    double longitude = gps.location.lng();
    float rawFeet = (float)(gps.altitude.meters() * METERS_TO_FEET);
    if (!isfinite(latitude) || !isfinite(longitude) || !isfinite(rawFeet) ||
        rawFeet < -2000.0f || rawFeet > 40000.0f)
    {
        elevationCurrentValid = false;
        elevationPreviousLocationValid = false;
        updateElevationDisplay();
        return;
    }

    if (!elevationFilterInitialized)
    {
        elevationFilteredFeet = rawFeet;
        elevationFilterInitialized = true;
    }
    else if (fabsf(rawFeet - elevationFilteredFeet) <= 250.0f)
    {
        elevationFilteredFeet += ELEVATION_FILTER_ALPHA *
                                 (rawFeet - elevationFilteredFeet);
    }
    elevationCurrentValid = true;
    elevationPersistenceDirty = true;

    if (!elevationTripExtremesValid)
    {
        elevationMinimumFeet = elevationMaximumFeet = elevationFilteredFeet;
        elevationTripExtremesValid = true;
        elevationChartDirty = true;
    }
    else
    {
        if (elevationFilteredFeet < elevationMinimumFeet)
        {
            elevationMinimumFeet = elevationFilteredFeet;
            elevationChartDirty = true;
        }
        if (elevationFilteredFeet > elevationMaximumFeet)
        {
            elevationMaximumFeet = elevationFilteredFeet;
            elevationChartDirty = true;
        }
    }

    if (elevationPreviousLocationValid &&
        gps.speed.isValid() && gps.speed.age() < GPS_TIMEOUT_MS &&
        gps.speed.kmph() >= ELEVATION_MIN_MOVING_SPEED_KMH)
    {
        double segmentMeters = TinyGPSPlus::distanceBetween(
            elevationPreviousLatitude, elevationPreviousLongitude, latitude, longitude);
        if (isfinite(segmentMeters) && segmentMeters > 0 &&
            segmentMeters <= ELEVATION_MAX_SEGMENT_METERS)
        {
            elevationTripDistanceMiles += (float)segmentMeters * METERS_TO_MILES;
            elevationPersistenceDirty = true;
        }
    }
    elevationPreviousLatitude = latitude;
    elevationPreviousLongitude = longitude;
    elevationPreviousLocationValid = true;

    appendElevationProfilePoint(elevationTripDistanceMiles);
    updateElevationDisplay();
}

static void configureGaugeFace()
{
    if (DISPLAY_SPEED_IN_MPH)
        lv_img_set_src(ui_speedgauge, &ui_img_speedgauge_mph_png);
}

// Runs always (odometer keeps counting); labels only touched when Screen2 is shown
static void updateGPS(bool updateLabels)
{
    bool speedOk = gps.speed.isValid() && gps.speed.age() < GPS_TIMEOUT_MS;
    float speedKmh = 0.0f;
    static uint32_t lastOdomSpeedAge = UINT32_MAX;
    static uint32_t odoMotionCandidateMs = 0;
    static uint32_t odoStopCandidateMs = 0;
    static bool odoMoving = false;
    static bool odoMotionCandidate = false;
    static bool odoStopCandidate = false;

    if (speedOk)
    {
        speedKmh = gps.speed.kmph();
        float displaySpeedKmh = speedKmh < SPEED_DISPLAY_DEADBAND_KMH ? 0.0f : speedKmh;
        targetSpeed = DISPLAY_SPEED_IN_MPH ? displaySpeedKmh * KMH_TO_MPH : displaySpeedKmh;

        uint32_t speedAge = gps.speed.age();
        bool newSpeedSample = speedAge < lastOdomSpeedAge;
        lastOdomSpeedAge = speedAge;
        if (newSpeedSample)
        {
            uint32_t sampleMs = millis() - speedAge;
            if (!odoMoving)
            {
                odoStopCandidate = false;
                if (speedKmh >= ODOMETER_START_SPEED_KMH)
                {
                    if (!odoMotionCandidate)
                    {
                        odoMotionCandidate = true;
                        odoMotionCandidateMs = sampleMs;
                    }
                    else if (sampleMs - odoMotionCandidateMs >= ODOMETER_MOTION_CONFIRM_MS)
                    {
                        odoMoving = true;
                        odoMotionCandidate = false;
                    }
                }
                else
                {
                    odoMotionCandidate = false;
                }
            }
            else
            {
                odoMotionCandidate = false;
                if (speedKmh < ODOMETER_STOP_SPEED_KMH)
                {
                    if (!odoStopCandidate)
                    {
                        odoStopCandidate = true;
                        odoStopCandidateMs = sampleMs;
                    }
                    else if (sampleMs - odoStopCandidateMs >= ODOMETER_MOTION_CONFIRM_MS)
                    {
                        odoMoving = false;
                        odoStopCandidate = false;
                    }
                }
                else
                {
                    odoStopCandidate = false;
                }
            }
        }
    }
    else
    {
        targetSpeed = 0.0f;
        lastOdomSpeedAge = UINT32_MAX;
        odoMoving = false;
        odoMotionCandidate = false;
        odoStopCandidate = false;
    }

    // Keep odometer storage and integration metric for compatibility with saved data.
    static uint32_t lastOdoMs = 0;
    uint32_t nowMs = millis();
    float dtH = (nowMs - lastOdoMs) / 3600000.0f;
    lastOdoMs = nowMs;
    if (speedOk && odoMoving && speedKmh >= ODOMETER_DEADBAND_KMH && dtH < 0.001f) // ignore gaps > 3.6 s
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
        {
            float miles = odoKm * KMH_TO_MPH;
            uint32_t wholeMiles = (uint32_t)miles;
            uint32_t tenthsMiles = (uint32_t)((miles - wholeMiles) * 10.0f + 0.5f);
            if (tenthsMiles == 10)
            {
                ++wholeMiles;
                tenthsMiles = 0;
            }
            lv_label_set_text_fmt(ui_mileagelabel, "%lu.%lu mi",
                                  (unsigned long)wholeMiles, (unsigned long)tenthsMiles);
        }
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
    if (s < 1 || s > 4 || (compassCalibrating && s != 3))
        return;

    currentScreen = s;

    // Invalidate caches so the newly shown screen redraws everything
    lastRollAng = lastPitchAng = lastRollIcon = lastPitchIcon = -1;
    lastRollLbl = lastPitchLbl = -1000;
    lastNeedleAngle = -1;
    lastSpeedInt = -2;
    lastSats = -2;
    lastOdoKm = -1;
    lastCompassHeadingDisplay = -2;
    lastCompassDialAngle = -1;
    lastCompassStatusDisplay = -1;

    lv_obj_t *screen = s == 1 ? ui_Screen1 :
                       s == 2 ? ui_Screen2 :
                       s == 3 ? ui_Screen3 : ui_Screen4;
    lv_scr_load(screen);
    updateCompassDisplay(millis());
    elevationChartDirty = true;
    updateElevationDisplay();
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
        if (currentScreen == 2)
        {
            odoKm = 0;
            odoFracKm = 0.0f;
            prefs.putUInt("km", 0);
            lastOdoKm = -1; // force label refresh
        }
        else if (currentScreen == 3)
        {
            startCompassCalibration(millis());
        }
        else
        {
            resetElevationTrip();
        }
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
            showScreen(currentScreen == 4 ? 1 : currentScreen + 1);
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
    compassMountSin = sinf(COMPASS_MOUNT_PITCH_DEG * DEG_TO_RAD);
    compassMountCos = cosf(COMPASS_MOUNT_PITCH_DEG * DEG_TO_RAD);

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
    configureGaugeFace();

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

    compassPreferencesOk = compassPrefs.begin("compass", false);
    if (compassPreferencesOk)
    {
        if (loadCompassCalibration())
            Serial.println("Loaded saved QMC5883L calibration.");
        else
            Serial.println("No saved QMC5883L calibration; hold the button on the compass screen to calibrate.");
    }
    else
    {
        Serial.println("Could not open compass NVS; magnetometer calibration will not persist.");
    }

    elevationPreferencesOk = elevationPrefs.begin("elevation", false);
    if (elevationPreferencesOk)
    {
        if (elevationPrefs.isKey("profile"))
        {
            if (loadElevationProfile())
                Serial.printf("Loaded saved elevation profile (%u points, %.1f mi).\n",
                              (unsigned)elevationProfileCount,
                              (double)elevationTripDistanceMiles);
            else
                Serial.println("Saved elevation profile is invalid; starting a new profile.");
        }
        else
        {
            Serial.println("No saved elevation profile; it will be saved after the first GPS fix.");
            elevationLastSaveMs = millis();
            elevationLastSaveAttemptMs = elevationLastSaveMs - ELEVATION_SAVE_RETRY_MS;
        }
    }
    else
    {
        Serial.println("Could not open elevation NVS; the route profile will not persist.");
    }

    // MPU6050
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
    serviceCompass(now);

    // Inclinometer filter always runs
    if (sensorOk) updateSensor();

    // GPS values / odometer always run, labels only on Screen2
    if (now - lastGpsUpdate >= 100)
    {
        lastGpsUpdate = now;
        updateGPS(currentScreen == 2);
        serviceElevation();
    }

    if (currentScreen == 1)
    {
        if (now - lastIncl >= 20)
        {
            lastIncl = now;
            if (sensorOk) setInclination(pitchDeg * PITCH_SIGN, rollDeg * ROLL_SIGN);
        }
    }
    else if (currentScreen == 2)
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

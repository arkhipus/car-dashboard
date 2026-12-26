# Agent guidance

## Project

This is an Arduino ESP32-S3 sketch for a GC9A01 round display, MPU6050,
QMC5883L magnetometer, and GPS receiver. Read [README.md](README.md) for wiring,
dependencies, operating behavior, limitations, and the original project link.

## Changes

- Keep the sketch directory name and `car-dashboard.ino` filename aligned;
  Arduino builds the `.c` and `.cpp` files in that directory with the sketch.
- Preserve the configured GPIO assignments, sensor mounting/sign conventions,
  screen-specific button gestures, and the `odo` Preferences namespace and
  `km` key unless a change explicitly requires otherwise. The compass shares
  GPIO 3/4 I2C with the MPU6050 and stores its calibration in a separate
  `compass` Preferences namespace.
- IMU calibration is stored in the `odo` NVS namespace as the versioned
  `imu_cal` blob. Load it at startup; only perform calibration on the
  inclinometer's long-press action and persist successful results.
- Keep pitch/roll output gyro-driven without adding display smoothing.
  Accelerometer correction is temporarily gated by inertial residuals and GPS
  motion estimates; preserve this behavior when changing the sensor filter.
- Files with SquareLine Studio headers and the `ui_font_*`/`ui_img_*` assets
  are generated UI code. Avoid unrelated edits or regeneration; no editable
  SquareLine project file is present in this repository.
- Main supports the MPU6050 with WHO_AM_I `0x68` through Adafruit_MPU6050.
  MPU6500 support is maintained separately on the `mpu-6500` branch.
- Keep QMC5883L driver handling on I2C address `0x0D`; do not use QMC5883P
  libraries, calibration constants, or pin assumptions from the reference
  compass project.
- The parallel sensor boards are mounted on the display back with component
  sides forward. The compass is vertical: +X points vehicle-left, +Y points
  upward with the shared 12-degree forward lean, and +Z points vehicle-forward.
  Preserve this fixed mounting transform unless moved. Compass heading is
  intentionally 2D and magnetometer-only: do not add MPU6050 tilt compensation.
  Calibration is performed level in a full horizontal circle and persists
  horizontal hard-iron offsets and independent axis scales in NVS.
- The UI targets LVGL 8.3.11. Ensure the project `lv_conf.h` is applied to
  the LVGL library as well as the sketch; see the README.
- The elevation screen uses approximate GPS altitude in feet and persists its
  distance profile in the separate `elevation` NVS namespace; its reset must
  not alter the persistent odometer.
- Treat sensor/GPS values and the odometer as approximate. Do not imply this
  device is suitable for safety-critical vehicle use.

## Validation

Build the sketch for the intended ESP32-S3 board with the dependencies in the
README. Record exact core and library versions and any build failures. The
repository has no automated test suite or pinned dependency environment. When
hardware is available, check calibration loading after power cycling, the
recalibration splash and NVS save, elevation profile loading/reset, all
screen-specific button gestures, GPS acquisition and loss, odometer
persistence/reset, and display rendering. Do not flash an attached device
without permission.

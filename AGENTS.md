# Agent guidance

## Project

This is an Arduino ESP32-S3 sketch for a GC9A01 round display, MPU6050 or
MPU6500, and GPS receiver. Read [README.md](README.md) for wiring,
dependencies, operating behavior, limitations, and the original project link.

## Changes

- Keep the sketch directory name and `car-dashboard.ino` filename aligned;
  Arduino builds the `.c` and `.cpp` files in that directory with the sketch.
- Preserve the configured GPIO assignments, sensor mounting/sign conventions,
  button gestures, and the `odo` Preferences namespace and `km` key unless a
  change explicitly requires otherwise.
- IMU calibration is stored in the `odo` NVS namespace as the versioned
  `imu_cal` blob. Load it at startup; only perform calibration on the
  inclinometer's long-press action and persist successful results.
- Keep pitch/roll output gyro-driven without adding display smoothing.
  Accelerometer correction is temporarily gated by inertial residuals and GPS
  motion estimates; preserve this behavior when changing the sensor filter.
- Files with SquareLine Studio headers and the `ui_font_*`/`ui_img_*` assets
  are generated UI code. Avoid unrelated edits or regeneration; no editable
  SquareLine project file is present in this repository.
- Preserve auto-detection by `WHO_AM_I`: use Adafruit_MPU6050 for ID `0x68`
  and [Mpu6500Driver.hpp](car-dashboard/Mpu6500Driver.hpp) for ID `0x70`.
- The UI targets LVGL 8.3.11. Ensure the project `lv_conf.h` is applied to
  the LVGL library as well as the sketch; see the README.
- Treat sensor/GPS values and the odometer as approximate. Do not imply this
  device is suitable for safety-critical vehicle use.

## Validation

Build the sketch for the intended ESP32-S3 board with the dependencies in the
README. Record exact core and library versions and any build failures. The
repository has no automated test suite or pinned dependency environment. When
hardware is available, check calibration loading after power cycling, the
recalibration splash and NVS save, both button gestures, GPS acquisition and
loss, odometer persistence/reset, and display rendering. Do not flash an
attached device without permission.

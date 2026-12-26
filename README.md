# ESP32-S3 car dashboard

A DIY inclinometer, GPS speedometer, and magnetic compass for an ESP32-S3
SuperMini and a 240 x 240 GC9A01 round display. This branch supports an
MPU6050 accelerometer/gyroscope module for pitch and roll, a GPS receiver
for speed, satellite count, and an estimated odometer, and a QMC5883L
magnetometer for heading.

![The assembled dashboard showing the inclinometer screen](car-dashboard/assets/dashboard_installed.jpeg)

Based on the original project: [car dashboard esp32 by LazyDays Creation](https://abidcg.blogspot.com/2026/12/car-dashboard-esp32.html).

The included [mini display-U1.3mf](<mini display-U1.3mf>) enclosure is based
on the [Sleek screwless enclosure for ESP32 and GCA01](https://makerworld.com/en/models/1997138-sleek-screwless-enclosure-for-esp32-and-gca01#profileId-2149912).

**For educational use only.** This is not a safety instrument or a
replacement for a vehicle's speedometer. GPS reception, acceleration,
mounting, calibration, and power interruptions can make readings inaccurate.

## Hardware and wiring

- ESP32-S3 SuperMini
- GC9A01 240 x 240 SPI display
- MPU6050 accelerometer/gyroscope (I2C address `0x68`)
- QMC5883L magnetometer (I2C address `0x0D`, optional)
- GPS receiver outputting NMEA at 9600 baud (the original uses a NEO-7M)
- Momentary push button, power supply, and appropriate wiring

See the [circuit diagram](circuit-diagram.png). GPIO assignments in the
firmware are:

| Connection | ESP32-S3 GPIO |
| --- | ---: |
| Display SCLK | 13 |
| Display MOSI (SDA) | 12 |
| Display reset | 11 |
| Display DC | 10 |
| Display CS | 9 |
| Display backlight | 8 |
| MPU6050 SCL | 3 |
| MPU6050 SDA | 4 |
| QMC5883L SCL/SDA | Share GPIO 3 SCL / GPIO 4 SDA with the MPU6050 |
| GPS TX to ESP32 RX | 6 |
| GPS RX to ESP32 TX | 7 |
| Button to ground (internal pull-up) | 5 |

Use a common ground and verify the voltage, charging, and logic-level
requirements of the particular modules and power supply before connecting
them. The display's SDA pin is SPI MOSI, not the I2C SDA. The QMC5883L and
MPU6050 share the same I2C bus; the compass adds no GPIO connections.

The current IMU axis transform assumes the sensor's +X axis points upward
with a 12-degree lean toward the car's front, +Y points to the car's right,
and +Z points toward the front. Adjust the transform in the firmware if the
module is mounted differently.

In the current installation, both sensor boards are parallel on the back of
the display, with their component sides facing the car's front. The QMC5883L
is vertical: +X points to the car's left, +Y points upward with the display's
12-degree forward lean, and +Z points toward the front. The firmware maps
this fixed mounting geometry but does not use the MPU6050 for compass
compensation. The compass is a level-only, 2D magnetometer: pitch or roll can
change the displayed bearing. The displayed bearing is magnetic and is not
corrected for local magnetic declination.

## Build and upload

Follow the included [uploading guide](uploading-guideline.pdf). It specifies
Espressif ESP32 Arduino core **3.3.3** and **ESP32S3 Dev Module**. Its board
settings include USB CDC On Boot enabled, 240 MHz CPU frequency, QIO 80 MHz
flash mode, 4 MB flash, Huge APP partition, PSRAM disabled, and 921600 upload
speed. The guide's additional settings are shown in its final page.

Open [car-dashboard/car-dashboard.ino](car-dashboard/car-dashboard.ino) in
Arduino IDE and install these libraries:

- LVGL **8.3.11** (the generated UI targets this version)
- LovyanGFX
- Adafruit MPU6050, including Adafruit Unified Sensor and Adafruit BusIO
- [TinyGPSPlus-ESP32](https://github.com/TinyuZhao/TinyGPSPlus-ESP32)

The sketch also includes `TinyGPSPlus.h`; install TinyGPSPlus-ESP32, as
listed in the original project's library requirements. Wire and Preferences
are supplied by the ESP32 Arduino core. LVGL must use
the project's [lv_conf.h](car-dashboard/lv_conf.h) for both the sketch and
the LVGL library. For a standard Arduino library installation, place a copy
of it alongside the `lvgl` library directory (usually
`Arduino/libraries/lv_conf.h`); back up any existing configuration first.
It sets 16-bit color, no LVGL byte swap, and a manually updated tick.
It also enables Montserrat 10-, 18-, and 24-pixel fonts for the elevation
screen.

The sketch was compiled for ESP32S3 Dev Module with core 3.3.3, LVGL 8.3.11,
and the settings above. With Adafruit BusIO 1.17.4, the installed core does
not define the `ESP32` macro expected by BusIO. For Arduino CLI builds, add
`-DESP32` to `build.extra_flags` along with the project LVGL config and
include path. This compatibility define was used for the successful build;
it does not require a firmware source change. Dependency versions other than
the specified core and LVGL have not been pinned. After compiling, upload to
the selected board and open the serial monitor at 115200 baud for sensor
diagnostics.

## Operation

The push button navigates and performs the action for the current screen:

- A short press advances through the four screens in order and wraps from
  elevation back to the inclinometer.
- Holding the button for 1.5 seconds performs the action listed for the
  current screen. A long press does not also advance to the next screen.

| Screen | Information shown | Hold button for 1.5 seconds |
| --- | --- | --- |
| Inclinometer | Pitch and roll relative to the saved zero; numeric readings remain visible beyond the pointer/icon range. | Calibrate pitch/roll zero and gyro bias. Keep the dashboard still in its intended zero orientation. `ZEROING / KEEP STILL` is followed by `SUCCESS / ZERO SET` or `ERROR / ZERO FAILED`. Only successful calibration is saved. |
| GPS speedometer | GPS speed, reported satellite count, and estimated odometer. Speed and distance default to mph/miles. | Reset the odometer to zero, including its unsaved fractional distance. The zero is written to the `odo` NVS namespace under the `km` key. |
| Compass | Magnetic heading and compass dial from the QMC5883L; no MPU6050 tilt compensation or magnetic-declination correction. | Start a new magnetometer calibration. Keep the dashboard level and rotate it through a full horizontal circle for 30 seconds. |
| Elevation / trip profile | Smoothed GPS altitude in feet, a rough elevation profile against trip distance, and trip minimum/maximum altitude. | Reset the profile, trip distance, and minimum/maximum without changing the odometer. The reset notice says `TRIP RESET` when saved or `RESET NOT SAVED` if the immediate NVS write fails. |

The last successful IMU calibration is loaded at startup; calibration is not
performed automatically. Until one is saved, inclination is relative to the
sensor's uncalibrated orientation. IMU calibration is stored in the `odo`
namespace as `imu_cal` and survives power loss.

If no valid compass calibration is stored, calibration starts automatically
when the compass screen is shown and the QMC5883L is available. Keep the
dashboard level and rotate it through a full horizontal circle for the full
30-second calibration. It calibrates the two horizontal magnetic axes only,
saving hard-iron offsets and independent axis scales in the `compass` NVS
namespace. A successful calibration is loaded after power loss. A failed
attempt remains reported on screen until another calibration is started.
While calibration is running, the compass screen stays active. A missing
QMC5883L does not disable the other screens.

To erase only the saved compass calibration and start a fresh attempt, send
`R` or `r` in the serial monitor at 115200 baud. This switches to the compass
screen and starts calibration when the sensor and NVS are available. While
the compass screen is open, the serial monitor also prints one diagnostic
line per second with raw and corrected horizontal magnetometer values and
calculated heading. Calibration sample counts and axis spans are printed
when an attempt ends.

The elevation profile is stored separately in the `elevation` NVS namespace.
It is saved after the first GPS fix and checkpointed every 0.5 miles or
5 minutes; a reset is saved immediately. A sudden power loss can discard
changes since the last checkpoint. Profile distance ignores GPS speeds below
3 km/h to reduce stationary position drift. GPS altitude is approximate and
can wander; the display is not a precision altimeter. Resetting the elevation
trip does not reset the odometer, and resetting the odometer does not reset
the elevation profile.

The inclinometer pointers and icons are capped at +/-40 degrees; the numeric
labels are not. Set `DISPLAY_SPEED_IN_MPH` in `car-dashboard.ino` to choose
the speed and distance units; it defaults to `true` for mph and miles. Set it
to `false` for km/h and kilometres, then recompile and upload. The MPH gauge
is labeled 0–120 mph in 20 mph steps; km/h mode is labeled 0–180 km/h in
30 km/h steps. A stale GPS speed displays `--`, while the needle returns
toward zero; the satellite count can remain visible after GPS updates stop.
Displayed speeds below 3 km/h are clamped to zero to suppress stationary GPS
jitter. Odometer counting starts after GPS speed stays at or above 10 km/h for
3 seconds and stops after it stays below 6 km/h for 3 seconds, reducing
mileage from stationary GPS drift. Distance is estimated by integrating GPS
speed and only whole kilometres are saved internally, so the unsaved
fraction is lost on power-off. The dashboard continues estimating distance
while any screen is shown.

Pitch and roll are gyro-driven at about 100 Hz and displayed at about 50 Hz.
The firmware temporarily skips accelerometer correction when acceleration
magnitude indicates vehicle motion or GPS indicates longitudinal/lateral
acceleration while moving at least 18 km/h. Large disagreement between the
accelerometer and gyro alone does not disable correction, so pitch and roll
can recover from gyro drift rather than remaining stuck with an uncorrected
estimate. The compass intentionally does not use this IMU estimate; its
heading is intended for level use only. GPS-based motion detection is limited
by the receiver's update rate.

After changing the IMU axis mapping, perform a new long-press calibration;
the calibration format version is bumped so the previous orientation's
offsets are ignored. If the IMU is not detected or initialized at startup,
the serial monitor reports an error, and calibration will fail. Do not
interpret displayed or retained values as proof that the sensors are
working.

## Project layout

- [car-dashboard/car-dashboard.ino](car-dashboard/car-dashboard.ino): sensor
  processing, GPS, button handling, and display updates.
- [car-dashboard/LGFX_GC9A01.hpp](car-dashboard/LGFX_GC9A01.hpp): display
  bus and panel configuration.
- [car-dashboard/ui_Screen3.c](car-dashboard/ui_Screen3.c): compass screen
  using the dial and airplane assets adapted from the local compass project.
- [car-dashboard/ui_Screen4.c](car-dashboard/ui_Screen4.c): elevation screen
  with the [elevation_screen_v2.png](car-dashboard/assets/elevation_screen_v2.png)
  background and a live GPS profile.
- [car-dashboard/assets/speedgauge_mph.png](car-dashboard/assets/speedgauge_mph.png):
  the 240 x 240 RGBA MPH gauge used by the firmware. It is based on the
  supplied [PNG source](car-dashboard/assets/speedgauge_mph_1.png) and embedded
  as an LVGL RGB565-with-alpha image. The original generated face is retained
  for km/h mode.
- `car-dashboard/ui*`: LVGL screens, helpers, fonts, and embedded image
  assets. Screens 1 and 2 are SquareLine Studio-generated; compass and
  elevation screens are hand-authored.
- [car-dashboard/lv_conf.h](car-dashboard/lv_conf.h): LVGL configuration.

The `mpu-6500` branch adds support for MPU6500 modules that report
`WHO_AM_I` as `0x70`.

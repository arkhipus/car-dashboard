#pragma once

#include <Adafruit_Sensor.h>
#include <Wire.h>

class Mpu6500Driver
{
public:
    static bool readIdentity(TwoWire &wire, uint8_t address, uint8_t &identity)
    {
        wire.beginTransmission(address);
        wire.write(WHO_AM_I);
        if (wire.endTransmission(false) != 0 ||
            wire.requestFrom(static_cast<uint16_t>(address), static_cast<size_t>(1)) != 1)
            return false;

        identity = wire.read();
        return true;
    }

    bool begin(TwoWire &wire, uint8_t address)
    {
        wire_ = &wire;
        address_ = address;

        uint8_t identity;
        if (!readIdentity(wire, address, identity) || identity != MPU6500_ID)
            return false;

        if (!writeRegister(PWR_MGMT_1, 0x80))
            return false;
        delay(100);

        if (!writeRegister(SIGNAL_PATH_RESET, 0x07))
            return false;
        delay(100);

        if (!writeRegister(SMPLRT_DIV, 0x00) ||
            !writeRegister(CONFIG, 0x03) ||        // Gyro DLPF: about 41 Hz
            !writeRegister(GYRO_CONFIG, 0x08) ||   // +/-500 degrees/s
            !writeRegister(ACCEL_CONFIG, 0x00) ||  // +/-2 g
            !writeRegister(ACCEL_CONFIG2, 0x03) || // Accel DLPF: about 41 Hz
            !writeRegister(PWR_MGMT_1, 0x01))
            return false;

        delay(100);
        return true;
    }

    bool getEvent(sensors_event_t *accel, sensors_event_t *gyro, sensors_event_t *temp)
    {
        if (!wire_ || !accel || !gyro || !temp)
            return false;

        uint8_t data[14];
        if (!readRegisters(ACCEL_XOUT_H, data, sizeof(data)))
            return false;

        int16_t rawAccelX = readInt16(data);
        int16_t rawAccelY = readInt16(data + 2);
        int16_t rawAccelZ = readInt16(data + 4);
        int16_t rawTemp = readInt16(data + 6);
        int16_t rawGyroX = readInt16(data + 8);
        int16_t rawGyroY = readInt16(data + 10);
        int16_t rawGyroZ = readInt16(data + 12);
        uint32_t timestamp = millis();

        *accel = {};
        accel->version = sizeof(sensors_event_t);
        accel->timestamp = timestamp;
        accel->type = SENSOR_TYPE_ACCELEROMETER;
        accel->acceleration.x = rawAccelX * ACCEL_SCALE;
        accel->acceleration.y = rawAccelY * ACCEL_SCALE;
        accel->acceleration.z = rawAccelZ * ACCEL_SCALE;

        *gyro = {};
        gyro->version = sizeof(sensors_event_t);
        gyro->timestamp = timestamp;
        gyro->type = SENSOR_TYPE_GYROSCOPE;
        gyro->gyro.x = rawGyroX * GYRO_SCALE;
        gyro->gyro.y = rawGyroY * GYRO_SCALE;
        gyro->gyro.z = rawGyroZ * GYRO_SCALE;

        *temp = {};
        temp->version = sizeof(sensors_event_t);
        temp->timestamp = timestamp;
        temp->type = SENSOR_TYPE_AMBIENT_TEMPERATURE;
        temp->temperature = rawTemp / 333.87f + 21.0f;
        return true;
    }

private:
    static constexpr uint8_t MPU6500_ID = 0x70;
    static constexpr uint8_t WHO_AM_I = 0x75;
    static constexpr uint8_t SMPLRT_DIV = 0x19;
    static constexpr uint8_t CONFIG = 0x1A;
    static constexpr uint8_t GYRO_CONFIG = 0x1B;
    static constexpr uint8_t ACCEL_CONFIG = 0x1C;
    static constexpr uint8_t ACCEL_CONFIG2 = 0x1D;
    static constexpr uint8_t SIGNAL_PATH_RESET = 0x68;
    static constexpr uint8_t PWR_MGMT_1 = 0x6B;
    static constexpr uint8_t ACCEL_XOUT_H = 0x3B;
    static constexpr float ACCEL_SCALE = SENSORS_GRAVITY_STANDARD / 16384.0f;
    static constexpr float GYRO_SCALE = DEG_TO_RAD / 65.5f;

    TwoWire *wire_ = nullptr;
    uint8_t address_ = 0x68;

    static int16_t readInt16(const uint8_t *data)
    {
        return static_cast<int16_t>((static_cast<uint16_t>(data[0]) << 8) | data[1]);
    }

    bool writeRegister(uint8_t reg, uint8_t value)
    {
        wire_->beginTransmission(address_);
        wire_->write(reg);
        wire_->write(value);
        return wire_->endTransmission() == 0;
    }

    bool readRegisters(uint8_t reg, uint8_t *data, size_t length)
    {
        wire_->beginTransmission(address_);
        wire_->write(reg);
        if (wire_->endTransmission(false) != 0 ||
            wire_->requestFrom(static_cast<uint16_t>(address_), length) != length)
            return false;

        for (size_t i = 0; i < length; ++i)
            data[i] = wire_->read();
        return true;
    }
};

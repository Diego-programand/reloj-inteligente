/**
 * @file hal_imu.cpp
 * @brief Implementación del driver I2C y detector de movimiento para QMI8658 (0x6B).
 */

#include "hal_imu.h"

// Registros internos del chip QMI8658
#define QMI8658_REG_WHO_AM_I        0x00
#define QMI8658_REG_CTRL1           0x02
#define QMI8658_REG_CTRL2           0x03
#define QMI8658_REG_CTRL7           0x08
#define QMI8658_REG_STATUS0         0x2E
#define QMI8658_REG_AX_L            0x35

#define QMI8658_WHO_AM_I_VAL        0x05

static TwoWire *imuWire = nullptr;
static uint8_t imuAddr = I2C_ADDR_QMI8658;
static bool imuReady = false;

static bool writeReg(uint8_t reg, uint8_t val) {
    if (!imuWire) return false;
    imuWire->beginTransmission(imuAddr);
    imuWire->write(reg);
    imuWire->write(val);
    return (imuWire->endTransmission(true) == 0);
}

static bool readRegs(uint8_t startReg, uint8_t *buf, size_t len) {
    if (!imuWire) return false;
    imuWire->beginTransmission(imuAddr);
    imuWire->write(startReg);
    if (imuWire->endTransmission(false) != 0) {
        return false;
    }
    size_t readCount = imuWire->requestFrom(imuAddr, (uint8_t)len);
    if (readCount != len) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        buf[i] = imuWire->read();
    }
    return true;
}

bool hal_imu_init(TwoWire &wire) {
    imuWire = &wire;
    imuAddr = I2C_ADDR_QMI8658;

    uint8_t who = 0;
    if (!readRegs(QMI8658_REG_WHO_AM_I, &who, 1) || who != QMI8658_WHO_AM_I_VAL) {
        imuAddr = 0x6A;
        if (!readRegs(QMI8658_REG_WHO_AM_I, &who, 1) || who != QMI8658_WHO_AM_I_VAL) {
            imuReady = false;
            return false;
        }
    }

    // Solo acelerómetro, rango ±8 g y modo de bajo consumo de 21 muestras/s.
    imuReady = writeReg(QMI8658_REG_CTRL7, 0x00);
    delay(10);
    imuReady = imuReady && writeReg(QMI8658_REG_CTRL1, 0x40)
                        && writeReg(QMI8658_REG_CTRL2, 0x2D)
                        && writeReg(QMI8658_REG_CTRL7, 0x01);
    return imuReady;
}

bool hal_imu_read_tilt(float &faceUpG) {
    uint8_t statusAndTs[5];
    uint8_t raw[6];
    if (!imuReady || !readRegs(QMI8658_REG_STATUS0, statusAndTs, sizeof(statusAndTs)) ||
        !readRegs(QMI8658_REG_AX_L, raw, sizeof(raw))) {
        return false;
    }

    // La cara del sensor está invertida respecto al cristal de la pantalla.
    int16_t z = (int16_t)((uint16_t)raw[4] | ((uint16_t)raw[5] << 8));
    faceUpG = -(float)z / 4096.0f;
    return true;
}

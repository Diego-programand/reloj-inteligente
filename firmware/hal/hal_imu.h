#pragma once

#include <Wire.h>
#include "config/pins_config.h"

bool hal_imu_init(TwoWire &wire = Wire);

// Componente de la gravedad perpendicular al cristal (+1 g mirando arriba).
bool hal_imu_read_tilt(float &faceUpG);

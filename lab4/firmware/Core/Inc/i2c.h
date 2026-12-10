#ifndef I2C_H
#define I2C_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f4xx_hal.h"

extern I2C_HandleTypeDef hi2c1;

void MX_I2C1_Init(void);
void I2C_BusMutexInit(void);
uint8_t I2C_BusLock(void);
void I2C_BusUnlock(void);

#ifdef __cplusplus
}
#endif

#endif

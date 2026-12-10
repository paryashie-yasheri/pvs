#include "i2c.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"
#include "main.h"

I2C_HandleTypeDef hi2c1;
static SemaphoreHandle_t i2c_bus_mutex;

void I2C_BusMutexInit(void)
{
  i2c_bus_mutex = xSemaphoreCreateMutex();
  if (i2c_bus_mutex == NULL)
  {
    Error_Handler();
  }
}

uint8_t I2C_BusLock(void)
{
  if (i2c_bus_mutex == NULL ||
      xTaskGetSchedulerState() != taskSCHEDULER_RUNNING)
  {
    return 1U;
  }
  return (uint8_t)(xSemaphoreTake(i2c_bus_mutex, portMAX_DELAY) == pdTRUE);
}

void I2C_BusUnlock(void)
{
  if (i2c_bus_mutex != NULL &&
      xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
  {
    (void)xSemaphoreGive(i2c_bus_mutex);
  }
}

void MX_I2C1_Init(void)
{
  hi2c1.Instance = I2C1;
  hi2c1.Init.ClockSpeed = 400000U;
  hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;
  hi2c1.Init.OwnAddress1 = 0U;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0U;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;

  if (HAL_I2C_Init(&hi2c1) != HAL_OK ||
      HAL_I2CEx_ConfigAnalogFilter(&hi2c1, I2C_ANALOGFILTER_ENABLE) != HAL_OK ||
      HAL_I2CEx_ConfigDigitalFilter(&hi2c1, 0U) != HAL_OK)
  {
    Error_Handler();
  }
}

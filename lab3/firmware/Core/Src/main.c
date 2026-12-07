#include "main.h"

#include "board_io.h"
#include "i2c.h"
#include "lock_app.h"
#include "oled.h"
#include "uart_driver.h"

void SystemClock_Config(void);

int main(void)
{
  uint8_t value;

  HAL_Init();
  SystemClock_Config();
  BoardIO_Init();
  MX_I2C1_Init();
  (void)Oled_Init();

  UartDriver_Init(UART_MODE_INTERRUPT);
  LockApp_Init();

  while (1)
  {
    uint32_t now = HAL_GetTick();
    UartDriver_Poll();

    if (BoardIO_ButtonPressedEvent(now))
    {
      UartMode next_mode = UartDriver_GetMode() == UART_MODE_POLLING ?
                           UART_MODE_INTERRUPT : UART_MODE_POLLING;
      UartDriver_SetMode(next_mode);
      LockApp_OnModeChanged(next_mode);
    }

    while (UartDriver_ReadByte(&value))
    {
      LockApp_OnByte(value, HAL_GetTick());
    }

    LockApp_Poll(HAL_GetTick());
    UartDriver_Poll();
  }
}

void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE3);

  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_NONE;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                                RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_HSI;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_0) != HAL_OK)
  {
    Error_Handler();
  }
}

void Error_Handler(void)
{
  __disable_irq();
  while (1)
  {
  }
}

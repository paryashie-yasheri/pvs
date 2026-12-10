#include "FreeRTOS.h"
#include "task.h"

#include "board_io.h"
#include "i2c.h"
#include "lock_app.h"
#include "main.h"
#include "oled.h"
#include "uart_driver.h"

#define APP_TASK_STACK_WORDS       768U
#define DISPLAY_TASK_STACK_WORDS   512U
#define APP_TASK_PRIORITY          (tskIDLE_PRIORITY + 3U)
#define DISPLAY_TASK_PRIORITY      (tskIDLE_PRIORITY + 2U)
#define APP_POLL_PERIOD_TICKS      1U
#define DISPLAY_PERIOD_TICKS      50U

static void app_task(void *argument)
{
  TickType_t last_wake = xTaskGetTickCount();
  uint8_t value;

  (void)argument;
  for (;;)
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
    vTaskDelayUntil(&last_wake, APP_POLL_PERIOD_TICKS);
  }
}

static void display_task(void *argument)
{
  TickType_t last_wake = xTaskGetTickCount();
  uint8_t frame_number = 0U;
  char caption[8];
  char code[9];
  char status[20];

  (void)argument;
  for (;;)
  {
    /* A short atomic snapshot prevents preemption while app state is copied. */
    taskENTER_CRITICAL();
    LockApp_CopyDisplayState(caption, code, status);
    taskEXIT_CRITICAL();

    if (Oled_ShowState(caption, code, status, frame_number))
    {
      frame_number = (uint8_t)((frame_number + 1U) % 100U);
    }
    vTaskDelayUntil(&last_wake, DISPLAY_PERIOD_TICKS);
  }
}

void FreeRTOS_AppInit(void)
{
  I2C_BusMutexInit();
  if (xTaskCreate(app_task, "lock-app", APP_TASK_STACK_WORDS, NULL,
                  APP_TASK_PRIORITY, NULL) != pdPASS ||
      xTaskCreate(display_task, "oled-20fps", DISPLAY_TASK_STACK_WORDS, NULL,
                  DISPLAY_TASK_PRIORITY, NULL) != pdPASS)
  {
    Error_Handler();
  }
}

#ifndef BOARD_IO_H
#define BOARD_IO_H

#include <stdint.h>

typedef enum
{
  BOARD_LED_GREEN,
  BOARD_LED_RED,
  BOARD_LED_YELLOW
} BoardLed;

void BoardIO_Init(void);
void BoardIO_SetLed(BoardLed led, uint8_t on);
void BoardIO_AllLedsOff(void);
uint8_t BoardIO_ButtonPressedEvent(uint32_t now_ms);

#endif

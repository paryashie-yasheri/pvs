#ifndef UART_DRIVER_H
#define UART_DRIVER_H

#include <stdint.h>

/* Capacities include the reserved ring slot; usable capacities are N - 1. */
#ifndef UART_RX_QUEUE_SIZE
#define UART_RX_QUEUE_SIZE 128U
#endif

#ifndef UART_TX_QUEUE_SIZE
#define UART_TX_QUEUE_SIZE 256U
#endif

typedef enum
{
  UART_MODE_POLLING = 0,
  UART_MODE_INTERRUPT = 1
} UartMode;

void UartDriver_Init(UartMode initial_mode);
void UartDriver_SetMode(UartMode mode);
UartMode UartDriver_GetMode(void);
void UartDriver_Poll(void);
uint8_t UartDriver_ReadByte(uint8_t *value);
uint16_t UartDriver_Write(const uint8_t *data, uint16_t length);
void UartDriver_USART6_IRQHandler(void);

#endif

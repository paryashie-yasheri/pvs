#ifndef LOCK_APP_H
#define LOCK_APP_H

#include <stdint.h>

#include "uart_driver.h"

void LockApp_Init(void);
void LockApp_OnByte(uint8_t value, uint32_t now_ms);
void LockApp_Poll(uint32_t now_ms);
void LockApp_OnModeChanged(UartMode mode);

#endif

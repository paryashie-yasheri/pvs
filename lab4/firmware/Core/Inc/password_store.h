#ifndef PASSWORD_STORE_H
#define PASSWORD_STORE_H

#include <stdint.h>

#define PASSWORD_MAX_LENGTH 8U

uint8_t PasswordStore_Init(uint8_t *password, uint8_t *length);
uint8_t PasswordStore_Save(const uint8_t *password, uint8_t length);

#endif

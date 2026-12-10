#ifndef OLED_H
#define OLED_H

#include <stdint.h>

uint8_t Oled_Init(void);
uint8_t Oled_IsReady(void);
void Oled_Clear(void);
void Oled_Fill(uint8_t on);
void Oled_DrawPixel(uint8_t x, uint8_t y, uint8_t on);
void Oled_DrawChar(uint8_t x, uint8_t y, char value);
void Oled_DrawString(uint8_t x, uint8_t y, const char *text);
uint8_t Oled_Update(void);
uint8_t Oled_ShowState(const char *caption, const char *code,
                       const char *status, uint8_t frame_number);

#endif

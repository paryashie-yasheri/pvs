#include "oled.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "i2c.h"

#define OLED_I2C_ADDRESS       0x78U
#define PCA9538_I2C_ADDRESS    0xE0U
#define PCA9538_REG_OUTPUT     0x01U
#define PCA9538_REG_CONFIG     0x03U
#define OLED_WIDTH             128U
#define OLED_HEIGHT            64U
#define OLED_BUFFER_SIZE       (OLED_WIDTH * OLED_HEIGHT / 8U)
#define OLED_I2C_TIMEOUT_MS    100U
#define PCA_I2C_TIMEOUT_MS     20U

static uint8_t frame_buffer[OLED_BUFFER_SIZE];
static uint8_t transfer_buffer[OLED_BUFFER_SIZE + 1U];
static uint8_t oled_ready;

static const uint8_t font_5x7[36][5] =
{
  {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
  {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31},
  {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39},
  {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03},
  {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E},
  {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36},
  {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C},
  {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01},
  {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F},
  {0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01},
  {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
  {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F},
  {0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x09, 0x09, 0x09, 0x06},
  {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
  {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01},
  {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F},
  {0x3F, 0x40, 0x38, 0x40, 0x3F}, {0x63, 0x14, 0x08, 0x14, 0x63},
  {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43}
};

static HAL_StatusTypeDef write_commands(const uint8_t *commands,
                                        uint16_t length)
{
  uint8_t packet[32];

  if (length > sizeof(packet) - 1U)
  {
    return HAL_ERROR;
  }

  packet[0] = 0x00U;
  memcpy(&packet[1], commands, length);
  return HAL_I2C_Master_Transmit(&hi2c1, OLED_I2C_ADDRESS, packet,
                                 (uint16_t)(length + 1U),
                                 OLED_I2C_TIMEOUT_MS);
}

static HAL_StatusTypeDef pca9538_write(uint8_t reg, uint8_t value)
{
  return HAL_I2C_Mem_Write(&hi2c1, PCA9538_I2C_ADDRESS, reg,
                           I2C_MEMADD_SIZE_8BIT, &value, 1U,
                           PCA_I2C_TIMEOUT_MS);
}

static uint8_t reset_display(void)
{
  /* P0 of PCA9538 at address 0xE0 is the active-low OLED reset. */
  if (pca9538_write(PCA9538_REG_CONFIG, 0xFEU) != HAL_OK ||
      pca9538_write(PCA9538_REG_OUTPUT, 0x01U) != HAL_OK ||
      pca9538_write(PCA9538_REG_OUTPUT, 0x00U) != HAL_OK)
  {
    return 0U;
  }

  HAL_Delay(1U);
  if (pca9538_write(PCA9538_REG_OUTPUT, 0x01U) != HAL_OK)
  {
    return 0U;
  }
  HAL_Delay(1U);
  return 1U;
}

static const uint8_t *glyph_for(char value)
{
  static const uint8_t blank[5] = {0U, 0U, 0U, 0U, 0U};
  static const uint8_t colon[5] = {0U, 0x36U, 0x36U, 0U, 0U};
  static const uint8_t dash[5] = {0x08U, 0x08U, 0x08U, 0x08U, 0x08U};
  static const uint8_t dot[5] = {0U, 0x60U, 0x60U, 0U, 0U};
  static const uint8_t slash[5] = {0x20U, 0x10U, 0x08U, 0x04U, 0x02U};
  static const uint8_t plus[5] = {0x08U, 0x08U, 0x3EU, 0x08U, 0x08U};

  value = (char)toupper((unsigned char)value);
  if (value >= '0' && value <= '9')
  {
    return font_5x7[value - '0'];
  }
  if (value >= 'A' && value <= 'Z')
  {
    return font_5x7[10U + (uint8_t)(value - 'A')];
  }

  switch (value)
  {
    case ':': return colon;
    case '-': return dash;
    case '.': return dot;
    case '/': return slash;
    case '+': return plus;
    default: return blank;
  }
}

uint8_t Oled_Init(void)
{
  static const uint8_t init_sequence[] =
  {
    0xAEU, 0x20U, 0x00U, 0xC8U, 0x40U, 0x81U, 0xFFU,
    0xA1U, 0xA6U, 0xA8U, 0x3FU, 0xA4U, 0xD3U, 0x00U,
    0xD5U, 0xF0U, 0xD9U, 0x22U, 0xDAU, 0x12U, 0xDBU,
    0x20U, 0x8DU, 0x14U, 0xAFU
  };

  oled_ready = 0U;
  if (!reset_display() ||
      write_commands(init_sequence, sizeof(init_sequence)) != HAL_OK)
  {
    return 0U;
  }

  oled_ready = 1U;
  Oled_Clear();
  return Oled_Update();
}

uint8_t Oled_IsReady(void)
{
  return oled_ready;
}

void Oled_Clear(void)
{
  memset(frame_buffer, 0, sizeof(frame_buffer));
}

void Oled_Fill(uint8_t on)
{
  memset(frame_buffer, on ? 0xFF : 0x00, sizeof(frame_buffer));
}

void Oled_DrawPixel(uint8_t x, uint8_t y, uint8_t on)
{
  uint16_t index;
  uint8_t mask;

  if (x >= OLED_WIDTH || y >= OLED_HEIGHT)
  {
    return;
  }

  index = (uint16_t)((y / 8U) * OLED_WIDTH + x);
  mask = (uint8_t)(1U << (y % 8U));
  if (on)
  {
    frame_buffer[index] |= mask;
  }
  else
  {
    frame_buffer[index] &= (uint8_t)~mask;
  }
}

void Oled_DrawChar(uint8_t x, uint8_t y, char value)
{
  const uint8_t *glyph = glyph_for(value);
  uint8_t column;
  uint8_t row;

  for (column = 0U; column < 5U; column++)
  {
    for (row = 0U; row < 7U; row++)
    {
      Oled_DrawPixel((uint8_t)(x + column), (uint8_t)(y + row),
                     (uint8_t)((glyph[column] >> row) & 1U));
    }
  }
}

void Oled_DrawString(uint8_t x, uint8_t y, const char *text)
{
  while (*text != '\0' && x <= OLED_WIDTH - 6U)
  {
    Oled_DrawChar(x, y, *text++);
    x = (uint8_t)(x + 6U);
  }
}

uint8_t Oled_Update(void)
{
  static const uint8_t address_window[] =
  {
    0x21U, 0x00U, 0x7FU, 0x22U, 0x00U, 0x07U
  };

  if (!oled_ready || write_commands(address_window, sizeof(address_window)) != HAL_OK)
  {
    return 0U;
  }

  transfer_buffer[0] = 0x40U;
  memcpy(&transfer_buffer[1], frame_buffer, sizeof(frame_buffer));
  return (uint8_t)(HAL_I2C_Master_Transmit(&hi2c1, OLED_I2C_ADDRESS,
                                           transfer_buffer,
                                           sizeof(transfer_buffer),
                                           OLED_I2C_TIMEOUT_MS) == HAL_OK);
}

uint8_t Oled_ShowState(const char *caption, const char *code,
                       const char *status, uint8_t frame_number)
{
  char frame_text[16];
  uint8_t result;

  if (!oled_ready)
  {
    return 0U;
  }

  if (!I2C_BusLock())
  {
    return 0U;
  }

  (void)snprintf(frame_text, sizeof(frame_text), "FPS20 FRAME:%02u",
                 (unsigned int)(frame_number % 100U));

  Oled_Clear();
  Oled_DrawString(0U, 0U, "CODE LOCK LAB4");
  Oled_DrawString(0U, 16U, caption);
  Oled_DrawString(36U, 16U, code);
  Oled_DrawString(0U, 32U, "STATUS:");
  Oled_DrawString(42U, 32U, status);
  Oled_DrawString(0U, 48U, frame_text);
  result = Oled_Update();
  I2C_BusUnlock();
  return result;
}

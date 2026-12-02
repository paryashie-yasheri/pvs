#include "board_io.h"

#include "io_gpio.h"

#define BUTTON_PIN GPIO_PIN_15
#define GREEN_PIN  GPIO_PIN_13
#define RED_PIN    GPIO_PIN_14
#define YELLOW_PIN GPIO_PIN_15
#define DEBOUNCE_MS 30U

typedef struct
{
  uint8_t raw;
  uint8_t stable;
  uint32_t raw_changed_at;
} ButtonState;

static ButtonState button;

void BoardIO_Init(void)
{
  IO_GPIO_Init(GPIOC, BUTTON_PIN, IO_GPIO_INPUT, IO_GPIO_NO_PULL, 0U);
  IO_GPIO_Init(GPIOD, GREEN_PIN | RED_PIN | YELLOW_PIN, IO_GPIO_OUTPUT,
               IO_GPIO_NO_PULL, RED_PIN | YELLOW_PIN);

  button.raw = IO_GPIO_ReadPin(GPIOC, 15U);
  button.stable = button.raw;
  button.raw_changed_at = 0U;
}

void BoardIO_SetLed(BoardLed led, uint8_t on)
{
  uint16_t pin;
  uint8_t level;

  switch (led)
  {
    case BOARD_LED_GREEN:
      pin = GREEN_PIN;
      level = on;
      break;

    case BOARD_LED_RED:
      pin = RED_PIN;
      level = (uint8_t)!on;
      break;

    case BOARD_LED_YELLOW:
    default:
      pin = YELLOW_PIN;
      level = (uint8_t)!on;
      break;
  }

  IO_GPIO_Write(GPIOD, pin, level ? pin : 0U);
}

void BoardIO_AllLedsOff(void)
{
  BoardIO_SetLed(BOARD_LED_GREEN, 0U);
  BoardIO_SetLed(BOARD_LED_RED, 0U);
  BoardIO_SetLed(BOARD_LED_YELLOW, 0U);
}

uint8_t BoardIO_ButtonPressedEvent(uint32_t now_ms)
{
  uint8_t current = IO_GPIO_ReadPin(GPIOC, 15U);

  if (current != button.raw)
  {
    button.raw = current;
    button.raw_changed_at = now_ms;
  }

  if (current != button.stable &&
      (uint32_t)(now_ms - button.raw_changed_at) >= DEBOUNCE_MS)
  {
    button.stable = current;
    return (uint8_t)(current == 0U);
  }

  return 0U;
}

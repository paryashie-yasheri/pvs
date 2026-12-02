#include "uart_driver.h"

#include "byte_queue.h"
#include "main.h"

#define UART_BAUD_RATE 9600U
#define USART6_TX_PIN  (1U << 6)
#define USART6_RX_PIN  (1U << 7)
#define USART6_PINS    (USART6_TX_PIN | USART6_RX_PIN)
#define USART6_AF      8U

static uint8_t rx_storage[UART_RX_QUEUE_SIZE];
static uint8_t tx_storage[UART_TX_QUEUE_SIZE];
static ByteQueue rx_queue;
static ByteQueue tx_queue;
static volatile UartMode current_mode = UART_MODE_POLLING;
static uint8_t mode_initialized;

static void configure_usart6_pins(void)
{
  uint32_t mask = (3U << (6U * 2U)) | (3U << (7U * 2U));
  uint32_t high_speed = (2U << (6U * 2U)) | (2U << (7U * 2U));
  uint32_t alternate = (USART6_AF << (6U * 4U)) | (USART6_AF << (7U * 4U));

  RCC->AHB1ENR |= RCC_AHB1ENR_GPIOCEN;
  (void)RCC->AHB1ENR;

  GPIOC->MODER = (GPIOC->MODER & ~mask) | high_speed;
  GPIOC->OTYPER &= ~USART6_PINS;
  GPIOC->OSPEEDR = (GPIOC->OSPEEDR & ~mask) | high_speed;
  GPIOC->PUPDR &= ~mask;
  GPIOC->AFR[0] = (GPIOC->AFR[0] & ~((0xFU << 24U) | (0xFU << 28U))) |
                  alternate;
}

static void configure_usart6(void)
{
  uint32_t pclk2_hz = HAL_RCC_GetPCLK2Freq();
  uint32_t divider = (pclk2_hz + (UART_BAUD_RATE / 2U)) / UART_BAUD_RATE;
  volatile uint32_t status;
  volatile uint32_t data;

  RCC->APB2ENR |= RCC_APB2ENR_USART6EN;
  (void)RCC->APB2ENR;

  USART6->CR1 = 0U;
  USART6->CR2 = 0U;
  USART6->CR3 = 0U;
  status = USART6->SR;
  data = USART6->DR;
  (void)status;
  (void)data;
  USART6->BRR = divider;

  /* 8 data bits, no parity, one stop bit, asynchronous, oversampling by 16. */
  USART6->CR1 = USART_CR1_TE | USART_CR1_RE;
  USART6->CR1 |= USART_CR1_UE;
}

void UartDriver_Init(UartMode initial_mode)
{
  ByteQueue_Init(&rx_queue, rx_storage, UART_RX_QUEUE_SIZE);
  ByteQueue_Init(&tx_queue, tx_storage, UART_TX_QUEUE_SIZE);
  mode_initialized = 0U;

  configure_usart6_pins();
  configure_usart6();
  UartDriver_SetMode(initial_mode);
}

void UartDriver_SetMode(UartMode mode)
{
  uint32_t primask;
  volatile uint32_t status;
  volatile uint32_t data;

  if (mode_initialized && mode == current_mode)
  {
    return;
  }

  primask = __get_PRIMASK();
  __disable_irq();

  NVIC_DisableIRQ(USART6_IRQn);
  USART6->CR1 &= ~(USART_CR1_RXNEIE | USART_CR1_TXEIE |
                   USART_CR1_TCIE | USART_CR1_PEIE);
  NVIC_ClearPendingIRQ(USART6_IRQn);

  status = USART6->SR;
  data = USART6->DR;
  (void)status;
  (void)data;

  ByteQueue_Clear(&rx_queue);
  ByteQueue_Clear(&tx_queue);
  current_mode = mode;
  mode_initialized = 1U;

  if (mode == UART_MODE_INTERRUPT)
  {
    NVIC_SetPriority(USART6_IRQn, 5U);
    NVIC_ClearPendingIRQ(USART6_IRQn);
    USART6->CR1 |= USART_CR1_RXNEIE;
    NVIC_EnableIRQ(USART6_IRQn);
  }

  __set_PRIMASK(primask);
}

UartMode UartDriver_GetMode(void)
{
  return current_mode;
}

void UartDriver_Poll(void)
{
  uint8_t attempts;

  if (current_mode != UART_MODE_POLLING)
  {
    return;
  }

  /* Read only while RXNE is set; this loop never waits for a future byte. */
  for (attempts = 0U; attempts < 16U; attempts++)
  {
    uint32_t status = USART6->SR;

    if ((status & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) != 0U)
    {
      volatile uint32_t discarded = USART6->DR;
      (void)discarded;
      continue;
    }

    if ((status & USART_SR_RXNE) == 0U)
    {
      break;
    }

    (void)ByteQueue_Push(&rx_queue, (uint8_t)(USART6->DR & 0xFFU));
  }

  if ((USART6->SR & USART_SR_TXE) != 0U)
  {
    uint8_t value;
    if (ByteQueue_Pop(&tx_queue, &value))
    {
      USART6->DR = value;
    }
  }
}

uint8_t UartDriver_ReadByte(uint8_t *value)
{
  return ByteQueue_Pop(&rx_queue, value);
}

uint16_t UartDriver_Write(const uint8_t *data, uint16_t length)
{
  uint16_t written = 0U;
  uint32_t primask = __get_PRIMASK();

  if (current_mode == UART_MODE_INTERRUPT)
  {
    __disable_irq();
  }

  while (written < length && ByteQueue_Push(&tx_queue, data[written]))
  {
    written++;
  }

  if (current_mode == UART_MODE_INTERRUPT && written > 0U)
  {
    USART6->CR1 |= USART_CR1_TXEIE;
  }

  if (current_mode == UART_MODE_INTERRUPT)
  {
    __set_PRIMASK(primask);
  }

  return written;
}

void UartDriver_USART6_IRQHandler(void)
{
  uint32_t status = USART6->SR;
  uint32_t control = USART6->CR1;

  if (current_mode != UART_MODE_INTERRUPT)
  {
    return;
  }

  if ((status & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) != 0U)
  {
    volatile uint32_t discarded = USART6->DR;
    (void)discarded;
  }
  else if ((status & USART_SR_RXNE) != 0U &&
           (control & USART_CR1_RXNEIE) != 0U)
  {
    (void)ByteQueue_Push(&rx_queue, (uint8_t)(USART6->DR & 0xFFU));
  }

  if ((status & USART_SR_TXE) != 0U &&
      (control & USART_CR1_TXEIE) != 0U)
  {
    uint8_t value;
    if (ByteQueue_Pop(&tx_queue, &value))
    {
      USART6->DR = value;
    }
    else
    {
      USART6->CR1 &= ~USART_CR1_TXEIE;
    }
  }
}

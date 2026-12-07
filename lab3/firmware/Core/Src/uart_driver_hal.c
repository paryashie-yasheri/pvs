#include "uart_driver.h"

#include "byte_queue.h"
#include "main.h"
#include "usart.h"

#define POLLING_TX_TIMEOUT_MS 3U

static uint8_t rx_storage[UART_RX_QUEUE_SIZE];
static uint8_t tx_storage[UART_TX_QUEUE_SIZE];
static ByteQueue rx_queue;
static ByteQueue tx_queue;
static volatile UartMode current_mode = UART_MODE_POLLING;
static uint8_t mode_initialized;
static uint8_t rx_byte;
static uint8_t tx_byte;
static volatile uint8_t rx_armed;
static volatile uint8_t tx_active;

static void arm_receive(void)
{
  if (current_mode == UART_MODE_INTERRUPT && !rx_armed &&
      HAL_UART_Receive_IT(&huart6, &rx_byte, 1U) == HAL_OK)
  {
    rx_armed = 1U;
  }
}

static void start_transmit(void)
{
  if (current_mode != UART_MODE_INTERRUPT || tx_active ||
      !ByteQueue_Peek(&tx_queue, &tx_byte))
  {
    return;
  }

  tx_active = 1U;
  if (HAL_UART_Transmit_IT(&huart6, &tx_byte, 1U) == HAL_OK)
  {
    (void)ByteQueue_Discard(&tx_queue);
  }
  else
  {
    tx_active = 0U;
  }
}

void UartDriver_Init(UartMode initial_mode)
{
  ByteQueue_Init(&rx_queue, rx_storage, UART_RX_QUEUE_SIZE);
  ByteQueue_Init(&tx_queue, tx_storage, UART_TX_QUEUE_SIZE);
  mode_initialized = 0U;
  rx_armed = 0U;
  tx_active = 0U;

  MX_USART6_UART_Init();
  HAL_NVIC_SetPriority(USART6_IRQn, 5U, 0U);
  UartDriver_SetMode(initial_mode);
}

void UartDriver_SetMode(UartMode mode)
{
  uint32_t primask;

  if (mode_initialized && mode == current_mode)
  {
    return;
  }

  primask = __get_PRIMASK();
  __disable_irq();
  HAL_NVIC_DisableIRQ(USART6_IRQn);

  if (mode_initialized && current_mode == UART_MODE_INTERRUPT)
  {
    (void)HAL_UART_Abort(&huart6);
  }

  HAL_NVIC_ClearPendingIRQ(USART6_IRQn);
  __HAL_UART_CLEAR_OREFLAG(&huart6);
  __HAL_UART_CLEAR_FEFLAG(&huart6);
  __HAL_UART_CLEAR_NEFLAG(&huart6);
  __HAL_UART_CLEAR_PEFLAG(&huart6);
  ByteQueue_Clear(&rx_queue);
  ByteQueue_Clear(&tx_queue);
  rx_armed = 0U;
  tx_active = 0U;
  current_mode = mode;
  mode_initialized = 1U;

  if (mode == UART_MODE_INTERRUPT)
  {
    HAL_NVIC_ClearPendingIRQ(USART6_IRQn);
    arm_receive();
    HAL_NVIC_EnableIRQ(USART6_IRQn);
  }

  __set_PRIMASK(primask);
}

UartMode UartDriver_GetMode(void)
{
  return current_mode;
}

void UartDriver_Poll(void)
{
  if (current_mode == UART_MODE_INTERRUPT)
  {
    arm_receive();
    start_transmit();
    return;
  }

  /* HAL_UART_Receive with a zero timeout checks once and returns immediately. */
  for (uint8_t attempts = 0U; attempts < 16U; attempts++)
  {
    uint8_t value;

    if (HAL_UART_Receive(&huart6, &value, 1U, 0U) != HAL_OK)
    {
      break;
    }
    (void)ByteQueue_Push(&rx_queue, value);
  }

  {
    uint8_t value;
    if (ByteQueue_Peek(&tx_queue, &value) &&
        HAL_UART_Transmit(&huart6, &value, 1U, POLLING_TX_TIMEOUT_MS) == HAL_OK)
    {
      (void)ByteQueue_Discard(&tx_queue);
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

  while (written < length && ByteQueue_Push(&tx_queue, data[written]))
  {
    written++;
  }

  if (current_mode == UART_MODE_INTERRUPT && written > 0U)
  {
    start_transmit();
  }

  return written;
}

void UartDriver_USART6_IRQHandler(void)
{
  HAL_UART_IRQHandler(&huart6);
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance == USART6)
  {
    rx_armed = 0U;
    if (current_mode == UART_MODE_INTERRUPT)
    {
      (void)ByteQueue_Push(&rx_queue, rx_byte);
      arm_receive();
    }
  }
}

void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance == USART6)
  {
    tx_active = 0U;
    start_transmit();
  }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
  if (huart->Instance == USART6)
  {
    rx_armed = (uint8_t)(huart->RxState != HAL_UART_STATE_READY);
    if (current_mode == UART_MODE_INTERRUPT)
    {
      arm_receive();
    }
  }
}

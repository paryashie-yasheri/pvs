#include "byte_queue.h"

#include "stm32f4xx.h"

static uint16_t next_index(const ByteQueue *queue, uint16_t index)
{
  index++;
  return index == queue->capacity ? 0U : index;
}

void ByteQueue_Init(ByteQueue *queue, uint8_t *storage, uint16_t capacity)
{
  queue->storage = storage;
  queue->capacity = capacity;
  queue->head = 0U;
  queue->tail = 0U;
}

void ByteQueue_Clear(ByteQueue *queue)
{
  queue->tail = 0U;
  __DMB();
  queue->head = 0U;
}

uint8_t ByteQueue_Push(ByteQueue *queue, uint8_t value)
{
  uint16_t head = queue->head;
  uint16_t next = next_index(queue, head);

  if (next == queue->tail)
  {
    return 0U;
  }

  queue->storage[head] = value;
  __DMB();
  queue->head = next;
  return 1U;
}

uint8_t ByteQueue_Pop(ByteQueue *queue, uint8_t *value)
{
  uint16_t tail = queue->tail;

  if (tail == queue->head)
  {
    return 0U;
  }

  __DMB();
  *value = queue->storage[tail];
  queue->tail = next_index(queue, tail);
  return 1U;
}

uint8_t ByteQueue_Peek(const ByteQueue *queue, uint8_t *value)
{
  uint16_t tail = queue->tail;

  if (tail == queue->head)
  {
    return 0U;
  }

  __DMB();
  *value = queue->storage[tail];
  return 1U;
}

uint8_t ByteQueue_Discard(ByteQueue *queue)
{
  uint16_t tail = queue->tail;

  if (tail == queue->head)
  {
    return 0U;
  }

  queue->tail = next_index(queue, tail);
  return 1U;
}

uint16_t ByteQueue_Count(const ByteQueue *queue)
{
  uint16_t head = queue->head;
  uint16_t tail = queue->tail;

  return head >= tail ? (uint16_t)(head - tail) :
                        (uint16_t)(queue->capacity - tail + head);
}

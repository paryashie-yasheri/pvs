#ifndef BYTE_QUEUE_H
#define BYTE_QUEUE_H

#include <stdint.h>

/* Single-producer/single-consumer FIFO with one reserved slot. */
typedef struct
{
  uint8_t *storage;
  uint16_t capacity;
  volatile uint16_t head;
  volatile uint16_t tail;
} ByteQueue;

void ByteQueue_Init(ByteQueue *queue, uint8_t *storage, uint16_t capacity);
void ByteQueue_Clear(ByteQueue *queue);
uint8_t ByteQueue_Push(ByteQueue *queue, uint8_t value);
uint8_t ByteQueue_Pop(ByteQueue *queue, uint8_t *value);
uint8_t ByteQueue_Peek(const ByteQueue *queue, uint8_t *value);
uint8_t ByteQueue_Discard(ByteQueue *queue);
uint16_t ByteQueue_Count(const ByteQueue *queue);

#endif

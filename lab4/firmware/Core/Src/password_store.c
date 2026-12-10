#include "password_store.h"

#include <string.h>

#include "i2c.h"

#define EEPROM_I2C_ADDRESS        0xAEU
#define EEPROM_USER_BYTES         128U
#define EEPROM_PAGE_SIZE          8U
#define EEPROM_RECORD_SIZE        16U
#define EEPROM_SLOT_COUNT         2U
#define EEPROM_ACK_TRIALS         12U
#define EEPROM_I2C_TIMEOUT_MS     10U
#define EEPROM_WRITE_TIMEOUT_MS   20U

static const uint8_t record_magic[4] = {'P', 'V', 'S', '3'};
static const uint8_t default_password[] = "ITMO2026";
static uint8_t store_ready;
static uint8_t active_slot;
static uint8_t active_generation;

static uint8_t is_alphanumeric(uint8_t value)
{
  return (uint8_t)((value >= '0' && value <= '9') ||
                   (value >= 'A' && value <= 'Z') ||
                   (value >= 'a' && value <= 'z'));
}

static uint8_t checksum(const uint8_t *record)
{
  uint8_t value = 0U;
  uint8_t index;

  for (index = 0U; index < EEPROM_RECORD_SIZE - 1U; index++)
  {
    value ^= record[index];
  }
  return value;
}

static uint8_t record_valid(const uint8_t *record)
{
  uint8_t index;
  uint8_t length = record[6];

  if (memcmp(record, record_magic, sizeof(record_magic)) != 0 ||
      record[4] != 1U || length == 0U || length > PASSWORD_MAX_LENGTH ||
      checksum(record) != record[EEPROM_RECORD_SIZE - 1U])
  {
    return 0U;
  }

  for (index = 0U; index < length; index++)
  {
    if (!is_alphanumeric(record[7U + index]))
    {
      return 0U;
    }
  }
  return 1U;
}

static HAL_StatusTypeDef read_slot(uint8_t slot, uint8_t *record)
{
  uint16_t address = (uint16_t)(slot * EEPROM_RECORD_SIZE);

  if (slot >= EEPROM_SLOT_COUNT ||
      address + EEPROM_RECORD_SIZE > EEPROM_USER_BYTES)
  {
    return HAL_ERROR;
  }

  return HAL_I2C_Mem_Read(&hi2c1, EEPROM_I2C_ADDRESS, address,
                          I2C_MEMADD_SIZE_8BIT, record,
                          EEPROM_RECORD_SIZE, EEPROM_I2C_TIMEOUT_MS);
}

static uint8_t wait_until_ready(void)
{
  uint8_t attempt;

  for (attempt = 0U; attempt < EEPROM_ACK_TRIALS; attempt++)
  {
    if (HAL_I2C_IsDeviceReady(&hi2c1, EEPROM_I2C_ADDRESS, 1U,
                              EEPROM_I2C_TIMEOUT_MS) == HAL_OK)
    {
      return 1U;
    }
    HAL_Delay(1U);
  }

  return 0U;
}

static void make_record(uint8_t *record, const uint8_t *password,
                        uint8_t length, uint8_t generation)
{
  uint8_t index;

  memset(record, 0, EEPROM_RECORD_SIZE);
  memcpy(record, record_magic, sizeof(record_magic));
  record[4] = 1U;
  record[5] = generation;
  record[6] = length;
  for (index = 0U; index < length; index++)
  {
    record[7U + index] = password[index];
  }
  record[EEPROM_RECORD_SIZE - 1U] = checksum(record);
}

static uint8_t write_record(uint8_t slot, const uint8_t *record)
{
  uint8_t offset;
  uint16_t base = (uint16_t)(slot * EEPROM_RECORD_SIZE);

  if (slot >= EEPROM_SLOT_COUNT ||
      base + EEPROM_RECORD_SIZE > EEPROM_USER_BYTES)
  {
    return 0U;
  }

  for (offset = 0U; offset < EEPROM_RECORD_SIZE; offset += EEPROM_PAGE_SIZE)
  {
    if (HAL_I2C_Mem_Write(&hi2c1, EEPROM_I2C_ADDRESS,
                          (uint16_t)(base + offset), I2C_MEMADD_SIZE_8BIT,
                          (uint8_t *)&record[offset], EEPROM_PAGE_SIZE,
                          EEPROM_WRITE_TIMEOUT_MS) != HAL_OK ||
        !wait_until_ready())
    {
      return 0U;
    }
  }

  return 1U;
}

static uint8_t password_is_valid(const uint8_t *password, uint8_t length)
{
  uint8_t index;

  if (length == 0U || length > PASSWORD_MAX_LENGTH)
  {
    return 0U;
  }
  for (index = 0U; index < length; index++)
  {
    if (!is_alphanumeric(password[index]))
    {
      return 0U;
    }
  }
  return 1U;
}

uint8_t PasswordStore_Init(uint8_t *password, uint8_t *length)
{
  uint8_t record0[EEPROM_RECORD_SIZE];
  uint8_t record1[EEPROM_RECORD_SIZE];
  uint8_t valid0;
  uint8_t valid1;
  uint8_t selected;

  store_ready = 0U;
  if (HAL_I2C_IsDeviceReady(&hi2c1, EEPROM_I2C_ADDRESS, 2U,
                            EEPROM_I2C_TIMEOUT_MS) != HAL_OK ||
      read_slot(0U, record0) != HAL_OK || read_slot(1U, record1) != HAL_OK)
  {
    return 0U;
  }

  valid0 = record_valid(record0);
  valid1 = record_valid(record1);
  if (valid0 || valid1)
  {
    if (valid0 && valid1)
    {
      selected = ((int8_t)(record1[5] - record0[5]) > 0) ? 1U : 0U;
    }
    else
    {
      selected = valid1 ? 1U : 0U;
    }

    active_slot = selected;
    active_generation = selected ? record1[5] : record0[5];
    memcpy(password, selected ? &record1[7] : &record0[7],
           selected ? record1[6] : record0[6]);
    *length = selected ? record1[6] : record0[6];
    store_ready = 1U;
    return 1U;
  }

  active_slot = 1U;
  active_generation = 0xFFU;
  store_ready = 1U;
  if (!PasswordStore_Save(default_password,
                          (uint8_t)(sizeof(default_password) - 1U)))
  {
    store_ready = 0U;
    return 0U;
  }
  memcpy(password, default_password, sizeof(default_password) - 1U);
  *length = (uint8_t)(sizeof(default_password) - 1U);
  return 1U;
}

uint8_t PasswordStore_Save(const uint8_t *password, uint8_t length)
{
  uint8_t record[EEPROM_RECORD_SIZE];
  uint8_t verify[EEPROM_RECORD_SIZE];
  uint8_t target_slot;
  uint8_t generation;
  uint8_t result = 0U;

  if (!I2C_BusLock())
  {
    return 0U;
  }
  if (!store_ready || !password_is_valid(password, length))
  {
    goto done;
  }

  target_slot = (uint8_t)(active_slot ^ 1U);
  generation = (uint8_t)(active_generation + 1U);
  make_record(record, password, length, generation);
  if (!write_record(target_slot, record) || read_slot(target_slot, verify) != HAL_OK ||
      !record_valid(verify) || memcmp(record, verify, EEPROM_RECORD_SIZE) != 0)
  {
    goto done;
  }

  active_slot = target_slot;
  active_generation = generation;
  result = 1U;

done:
  I2C_BusUnlock();
  return result;
}

#include "lock_app.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "board_io.h"
#include "oled.h"
#include "password_store.h"

#define INPUT_TIMEOUT_MS       12000U
#define LED_PULSE_MS           180U
#define TIMEOUT_PULSE_MS       1000U
#define ACCESS_TIME_MS         3000U
#define LOCKOUT_TIME_MS        5000U
#define LOCKOUT_BLINK_MS       250U
#define FEEDBACK_QUEUE_SIZE    16U
#define COMMAND_BUFFER_SIZE    48U

typedef enum
{
  APP_READY,
  APP_AUTH_EDIT,
  APP_NEW_EDIT,
  APP_ACCESS_PENDING,
  APP_ACCESS,
  APP_LOCKOUT_PENDING,
  APP_LOCKOUT
} AppState;

typedef struct
{
  BoardLed led;
  uint32_t duration_ms;
} FeedbackEvent;

static uint8_t active_password[PASSWORD_MAX_LENGTH];
static uint8_t active_password_length;
static uint8_t auth_buffer[PASSWORD_MAX_LENGTH];
static uint8_t auth_length;
static uint8_t new_buffer[PASSWORD_MAX_LENGTH];
static uint8_t new_length;
static uint8_t eeprom_ready;
static uint8_t mistakes;
static AppState state;
static uint32_t first_input_at;
static uint32_t state_started_at;
static uint32_t blink_changed_at;
static uint8_t red_is_on;
static uint8_t previous_byte_was_cr;
static uint8_t command_overflow;
static uint8_t command_length;
static char command_buffer[COMMAND_BUFFER_SIZE + 1U];
static FeedbackEvent feedback_queue[FEEDBACK_QUEUE_SIZE];
static uint8_t feedback_head;
static uint8_t feedback_tail;
static FeedbackEvent active_feedback;
static uint8_t feedback_active;
static uint32_t feedback_started_at;
static char screen_status[20] = "STARTING";

static uint8_t next_feedback_index(uint8_t index)
{
  index++;
  return index == FEEDBACK_QUEUE_SIZE ? 0U : index;
}

static uint8_t ascii_upper(uint8_t value)
{
  return (value >= 'a' && value <= 'z') ? (uint8_t)(value - 'a' + 'A') : value;
}

static uint8_t is_alphanumeric(uint8_t value)
{
  return (uint8_t)((value >= '0' && value <= '9') ||
                   (value >= 'A' && value <= 'Z') ||
                   (value >= 'a' && value <= 'z'));
}

static uint8_t valid_text(const char *text, uint8_t allow_empty)
{
  uint8_t length = 0U;

  while (text[length] != '\0')
  {
    if (length >= PASSWORD_MAX_LENGTH ||
        !is_alphanumeric((uint8_t)text[length]))
    {
      return 0U;
    }
    length++;
  }
  return (uint8_t)(allow_empty || length > 0U);
}

static void send_line(const char *line)
{
  uint8_t packet[COMMAND_BUFFER_SIZE + 2U];
  size_t length = strlen(line);

  if (length > COMMAND_BUFFER_SIZE)
  {
    return;
  }
  memcpy(packet, line, length);
  packet[length] = '\r';
  packet[length + 1U] = '\n';
  (void)UartDriver_Write(packet, (uint16_t)(length + 2U));
}

static void send_status(const char *status)
{
  char line[COMMAND_BUFFER_SIZE + 1U];
  (void)snprintf(line, sizeof(line), "STATUS|%s", status);
  send_line(line);
}

static void send_event(const char *event)
{
  char line[COMMAND_BUFFER_SIZE + 1U];
  (void)snprintf(line, sizeof(line), "EVENT|%s", event);
  send_line(line);
}

static void set_screen_status(const char *status)
{
  size_t length = strlen(status);
  if (length >= sizeof(screen_status))
  {
    length = sizeof(screen_status) - 1U;
  }
  memcpy(screen_status, status, length);
  screen_status[length] = '\0';
}

static void update_screen(void)
{
  /* The dedicated display task renders the latest state at a fixed rate. */
}

static void clear_attempt(void)
{
  memset(auth_buffer, 0, sizeof(auth_buffer));
  auth_length = 0U;
  first_input_at = 0U;
}

static void clear_new_code(void)
{
  memset(new_buffer, 0, sizeof(new_buffer));
  new_length = 0U;
}

static void clear_feedback(void)
{
  feedback_head = 0U;
  feedback_tail = 0U;
  feedback_active = 0U;
  BoardIO_AllLedsOff();
}

static uint8_t feedback_is_idle(void)
{
  return (uint8_t)(feedback_active == 0U && feedback_head == feedback_tail);
}

static void queue_feedback(BoardLed led, uint32_t duration_ms)
{
  uint8_t next = next_feedback_index(feedback_head);

  if (next == feedback_tail)
  {
    return;
  }
  feedback_queue[feedback_head].led = led;
  feedback_queue[feedback_head].duration_ms = duration_ms;
  feedback_head = next;
}

static void feedback_poll(uint32_t now_ms)
{
  if (feedback_active &&
      (uint32_t)(now_ms - feedback_started_at) >= active_feedback.duration_ms)
  {
    BoardIO_SetLed(active_feedback.led, 0U);
    feedback_active = 0U;
  }

  if (!feedback_active && feedback_tail != feedback_head)
  {
    active_feedback = feedback_queue[feedback_tail];
    feedback_tail = next_feedback_index(feedback_tail);
    feedback_started_at = now_ms;
    feedback_active = 1U;
    BoardIO_SetLed(active_feedback.led, 1U);
  }
}

static uint8_t parse_edit(const char *line, const char *prefix,
                          const char **value)
{
  size_t prefix_length = strlen(prefix);
  if (strncmp(line, prefix, prefix_length) == 0)
  {
    *value = line + prefix_length;
    return 1U;
  }
  return 0U;
}

static void begin_lockout(uint32_t now_ms)
{
  (void)now_ms;
  state = APP_LOCKOUT_PENDING;
  set_screen_status("TOO MANY ERRORS");
  update_screen();
  send_event("RESET|AUTH");
  send_status("LOCKED");
}

static void reject_symbol(uint32_t now_ms)
{
  mistakes++;
  clear_attempt();
  queue_feedback(BOARD_LED_RED, LED_PULSE_MS);
  if (mistakes >= 3U)
  {
    begin_lockout(now_ms);
  }
  else
  {
    state = APP_READY;
    set_screen_status("WRONG SYMBOL");
    update_screen();
    send_event("RESET|AUTH");
    send_status("SYMBOL_ERROR");
  }
}

static void process_auth_text(const char *text, uint32_t now_ms)
{
  uint8_t requested[PASSWORD_MAX_LENGTH];
  uint8_t requested_length;
  uint8_t old_length = auth_length;
  uint8_t prefix_matches = 1U;
  uint8_t append_only;
  uint8_t index;
  uint8_t same_text;

  if (state == APP_LOCKOUT || state == APP_LOCKOUT_PENDING)
  {
    send_status("LOCKED");
    return;
  }
  if (state == APP_ACCESS || state == APP_ACCESS_PENDING)
  {
    send_status("ACCESS");
    return;
  }
  if (!eeprom_ready)
  {
    set_screen_status("EEPROM ERROR");
    update_screen();
    send_status("EEPROM_ERROR");
    return;
  }
  if (!valid_text(text, 1U))
  {
    send_status("BAD_FORMAT");
    return;
  }

  requested_length = (uint8_t)strlen(text);
  for (index = 0U; index < requested_length; index++)
  {
    requested[index] = ascii_upper((uint8_t)text[index]);
  }

  same_text = (uint8_t)(requested_length == auth_length &&
                        memcmp(requested, auth_buffer, auth_length) == 0);
  if (same_text)
  {
    return;
  }

  append_only = (uint8_t)(requested_length >= auth_length &&
                          memcmp(requested, auth_buffer, auth_length) == 0);
  if (requested_length < auth_length &&
      memcmp(requested, auth_buffer, requested_length) == 0)
  {
    memset(&auth_buffer[requested_length], 0,
           (size_t)(PASSWORD_MAX_LENGTH - requested_length));
    auth_length = requested_length;
    if (auth_length == 0U)
    {
      state = APP_READY;
      first_input_at = 0U;
      set_screen_status("READY");
      send_status("READY");
    }
    else
    {
      state = APP_AUTH_EDIT;
      set_screen_status("TYPE CODE");
      send_status("AUTH_INPUT");
    }
    update_screen();
    return;
  }

  for (index = 0U; index < requested_length && prefix_matches; index++)
  {
    if (index >= active_password_length ||
        requested[index] != ascii_upper(active_password[index]))
    {
      prefix_matches = 0U;
      break;
    }
  }

  if (!prefix_matches)
  {
    reject_symbol(now_ms);
    return;
  }

  if (auth_length == 0U && requested_length > 0U)
  {
    first_input_at = now_ms;
  }
  memcpy(auth_buffer, requested, requested_length);
  auth_length = requested_length;
  state = APP_AUTH_EDIT;

  /* Signal only newly typed correct symbols; edits to an earlier prefix do not
     create extra pulses when the host re-sends the entire text field. */
  if (append_only)
  {
    uint8_t new_chars = (uint8_t)(requested_length - old_length);
    while (new_chars-- > 0U)
    {
      queue_feedback(BOARD_LED_YELLOW, LED_PULSE_MS);
    }
  }
  else
  {
    for (index = 0U; index < requested_length; index++)
    {
      queue_feedback(BOARD_LED_YELLOW, LED_PULSE_MS);
    }
  }

  if (auth_length >= active_password_length)
  {
    set_screen_status("READY TO CHECK");
    send_status("READY_TO_CHECK");
  }
  else
  {
    set_screen_status("TYPE CODE");
    send_status("AUTH_INPUT");
  }
  update_screen();
}

static void process_new_text(const char *text)
{
  uint8_t index;
  uint8_t length = (uint8_t)strlen(text);

  if (state == APP_LOCKOUT || state == APP_LOCKOUT_PENDING ||
      state == APP_ACCESS || state == APP_ACCESS_PENDING)
  {
    send_status("LOCKED");
    return;
  }
  if (!valid_text(text, 1U))
  {
    send_status("BAD_FORMAT");
    return;
  }

  memset(new_buffer, 0, sizeof(new_buffer));
  for (index = 0U; index < length; index++)
  {
    new_buffer[index] = ascii_upper((uint8_t)text[index]);
  }
  new_length = length;
  state = APP_NEW_EDIT;
  set_screen_status(length == 0U ? "NEW CODE" : "NEW CODE READY");
  update_screen();
  send_status("NEW_INPUT");
}

static void process_auth(uint32_t now_ms)
{
  if (state == APP_LOCKOUT || state == APP_LOCKOUT_PENDING)
  {
    send_status("LOCKED");
    return;
  }
  if (!eeprom_ready)
  {
    send_status("EEPROM_ERROR");
    return;
  }
  if (auth_length != active_password_length || state != APP_AUTH_EDIT)
  {
    set_screen_status("INCOMPLETE");
    update_screen();
    send_status("INCOMPLETE");
    return;
  }

  if (memcmp(auth_buffer, active_password, active_password_length) == 0)
  {
    mistakes = 0U;
    state = APP_ACCESS_PENDING;
    state_started_at = now_ms;
    set_screen_status("ACCESS GRANTED");
    update_screen();
    send_status("ACCESS");
  }
  else
  {
    reject_symbol(now_ms);
  }
}

static void process_set(const char *text)
{
  uint8_t password[PASSWORD_MAX_LENGTH];
  uint8_t length = (uint8_t)strlen(text);
  uint8_t index;

  if (state == APP_LOCKOUT || state == APP_LOCKOUT_PENDING ||
      state == APP_ACCESS || state == APP_ACCESS_PENDING)
  {
    send_status("LOCKED");
    return;
  }
  if (!eeprom_ready || !valid_text(text, 0U))
  {
    set_screen_status(eeprom_ready ? "BAD NEW CODE" : "EEPROM ERROR");
    update_screen();
    send_status(eeprom_ready ? "BAD_FORMAT" : "EEPROM_ERROR");
    return;
  }

  for (index = 0U; index < length; index++)
  {
    password[index] = ascii_upper((uint8_t)text[index]);
  }
  set_screen_status("SAVING...");
  update_screen();
  if (!PasswordStore_Save(password, length))
  {
    set_screen_status("EEPROM ERROR");
    update_screen();
    send_status("EEPROM_ERROR");
    return;
  }

  memcpy(active_password, password, length);
  active_password_length = length;
  mistakes = 0U;
  clear_attempt();
  clear_new_code();
  state = APP_READY;
  set_screen_status("SAVED");
  update_screen();
  send_status("SAVED");
  send_event("RESET|AUTH");
  send_event("RESET|NEW");
}

static void process_command(const char *line, uint32_t now_ms)
{
  const char *value;

  if (strcmp(line, "PING") == 0)
  {
    if (eeprom_ready && Oled_IsReady())
    {
      send_line("PONG|1|EEPROM_OK|OLED_OK");
    }
    else if (eeprom_ready)
    {
      send_line("PONG|1|EEPROM_OK|OLED_ERROR");
    }
    else
    {
      send_line("PONG|1|EEPROM_ERROR|OLED_ERROR");
    }
  }
  else if (parse_edit(line, "EDIT|AUTH|", &value))
  {
    process_auth_text(value, now_ms);
  }
  else if (parse_edit(line, "EDIT|NEW|", &value))
  {
    process_new_text(value);
  }
  else if (strcmp(line, "AUTH") == 0)
  {
    process_auth(now_ms);
  }
  else if (parse_edit(line, "SET|", &value))
  {
    process_set(value);
  }
  else if (strcmp(line, "STATUS?") == 0)
  {
    send_status(eeprom_ready ? "READY" : "EEPROM_ERROR");
  }
  else if (line[0] != '\0')
  {
    send_line("ERROR|UNKNOWN_COMMAND");
  }
}

void LockApp_Init(void)
{
  uint8_t index;

  memset(auth_buffer, 0, sizeof(auth_buffer));
  memset(new_buffer, 0, sizeof(new_buffer));
  clear_feedback();
  auth_length = 0U;
  new_length = 0U;
  mistakes = 0U;
  command_length = 0U;
  command_overflow = 0U;
  previous_byte_was_cr = 0U;
  state = APP_READY;

  eeprom_ready = PasswordStore_Init(active_password,
                                    &active_password_length);
  if (!eeprom_ready)
  {
    static const uint8_t fallback[] = "ITMO2026";
    active_password_length = (uint8_t)(sizeof(fallback) - 1U);
    for (index = 0U; index < active_password_length; index++)
    {
      active_password[index] = fallback[index];
    }
    set_screen_status("EEPROM ERROR");
  }
  else
  {
    set_screen_status("READY");
  }

  update_screen();
  if (eeprom_ready && Oled_IsReady())
  {
    send_line("READY|1|EEPROM_OK|OLED_OK");
  }
  else if (eeprom_ready)
  {
    send_line("READY|1|EEPROM_OK|OLED_ERROR");
  }
  else
  {
    send_line("READY|1|EEPROM_ERROR|OLED_ERROR");
  }
}

void LockApp_OnByte(uint8_t value, uint32_t now_ms)
{
  if (value == '\n' && previous_byte_was_cr)
  {
    previous_byte_was_cr = 0U;
    return;
  }
  previous_byte_was_cr = (uint8_t)(value == '\r');

  if (value == '\r' || value == '\n')
  {
    if (!command_overflow)
    {
      command_buffer[command_length] = '\0';
      process_command(command_buffer, now_ms);
    }
    else
    {
      send_line("ERROR|LINE_TOO_LONG");
    }
    command_length = 0U;
    command_overflow = 0U;
    return;
  }

  if (command_length < COMMAND_BUFFER_SIZE)
  {
    command_buffer[command_length++] = (char)value;
  }
  else
  {
    command_overflow = 1U;
  }
}

void LockApp_Poll(uint32_t now_ms)
{
  feedback_poll(now_ms);

  if (state == APP_AUTH_EDIT && auth_length > 0U &&
      (uint32_t)(now_ms - first_input_at) >= INPUT_TIMEOUT_MS)
  {
    clear_attempt();
    state = APP_READY;
    queue_feedback(BOARD_LED_YELLOW, TIMEOUT_PULSE_MS);
    set_screen_status("INPUT TIMEOUT");
    update_screen();
    send_event("RESET|AUTH");
    send_status("TIMEOUT");
  }

  switch (state)
  {
    case APP_ACCESS_PENDING:
      if (feedback_is_idle())
      {
        BoardIO_SetLed(BOARD_LED_GREEN, 1U);
        state_started_at = now_ms;
        state = APP_ACCESS;
      }
      break;

    case APP_ACCESS:
      if ((uint32_t)(now_ms - state_started_at) >= ACCESS_TIME_MS)
      {
        BoardIO_SetLed(BOARD_LED_GREEN, 0U);
        clear_attempt();
        state = APP_READY;
        set_screen_status("READY");
        update_screen();
        send_status("READY");
      }
      break;

    case APP_LOCKOUT_PENDING:
      if (feedback_is_idle())
      {
        state_started_at = now_ms;
        blink_changed_at = now_ms;
        red_is_on = 1U;
        BoardIO_SetLed(BOARD_LED_RED, red_is_on);
        state = APP_LOCKOUT;
        set_screen_status("LOCKED 5 SEC");
        update_screen();
      }
      break;

    case APP_LOCKOUT:
      if ((uint32_t)(now_ms - state_started_at) >= LOCKOUT_TIME_MS)
      {
        BoardIO_SetLed(BOARD_LED_RED, 0U);
        red_is_on = 0U;
        mistakes = 0U;
        clear_attempt();
        state = APP_READY;
        set_screen_status("READY");
        update_screen();
        send_status("READY");
      }
      else if ((uint32_t)(now_ms - blink_changed_at) >= LOCKOUT_BLINK_MS)
      {
        blink_changed_at = now_ms;
        red_is_on = (uint8_t)!red_is_on;
        BoardIO_SetLed(BOARD_LED_RED, red_is_on);
      }
      break;

    case APP_READY:
    case APP_AUTH_EDIT:
    case APP_NEW_EDIT:
    default:
      break;
  }
}

void LockApp_OnModeChanged(UartMode mode)
{
  clear_attempt();
  clear_new_code();
  clear_feedback();
  mistakes = 0U;
  state = APP_READY;
  set_screen_status(mode == UART_MODE_INTERRUPT ? "UART INTERRUPT" :
                                                    "UART POLLING");
  update_screen();
  send_event("RESET|AUTH");
  send_event("RESET|NEW");
  send_status(mode == UART_MODE_INTERRUPT ? "UART_INTERRUPT" :
                                              "UART_POLLING");
}

void LockApp_CopyDisplayState(char caption[8], char code[9], char status[20])
{
  const uint8_t *source = auth_buffer;
  uint8_t length = auth_length;
  uint8_t index;

  if (state == APP_NEW_EDIT)
  {
    memcpy(caption, "NEW:", 5U);
    source = new_buffer;
    length = new_length;
  }
  else
  {
    memcpy(caption, "INPUT:", 7U);
  }

  for (index = 0U; index < length; index++)
  {
    code[index] = (char)source[index];
  }
  code[length] = '\0';
  memcpy(status, screen_status, sizeof(screen_status));
}

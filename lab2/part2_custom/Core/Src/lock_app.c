#include "lock_app.h"

#include "board_io.h"

#define CODE_MAX_LENGTH 8U
#define DEFAULT_CODE "ITMO2026"
#define INPUT_TIMEOUT_MS 12000U
#define FEEDBACK_PULSE_MS 180U
#define TIMEOUT_PULSE_MS 1000U
#define OPEN_TIME_MS 3000U
#define LOCK_TIME_MS 5000U
#define RED_BLINK_MS 250U
#define FEEDBACK_QUEUE_SIZE 16U

typedef enum
{
  APP_INPUT,
  APP_CHANGE_CODE,
  APP_CONFIRM_CODE,
  APP_OPEN_PENDING,
  APP_OPEN,
  APP_LOCKOUT_PENDING,
  APP_LOCKOUT,
  APP_TIMEOUT_PENDING
} AppState;

typedef struct
{
  BoardLed led;
  uint32_t duration_ms;
} FeedbackEvent;

static const uint8_t default_code[] = DEFAULT_CODE;
static uint8_t active_code[CODE_MAX_LENGTH];
static uint8_t active_code_length;
static uint8_t pending_code[CODE_MAX_LENGTH];
static uint8_t pending_code_length;
static uint8_t input_position;
static uint8_t mistakes;
static AppState state;
static uint32_t first_input_at;
static uint32_t state_started_at;
static uint32_t blink_changed_at;
static uint8_t red_is_on;
static FeedbackEvent feedback_queue[FEEDBACK_QUEUE_SIZE];
static uint8_t feedback_head;
static uint8_t feedback_tail;
static FeedbackEvent active_feedback;
static uint8_t feedback_active;
static uint32_t feedback_started_at;
static uint8_t previous_byte_was_cr;
static uint8_t ignore_confirmation_enter;

static uint8_t next_feedback_index(uint8_t index)
{
  index++;
  return index == FEEDBACK_QUEUE_SIZE ? 0U : index;
}

static void write_text(const char *text)
{
  while (*text != '\0')
  {
    uint8_t value = (uint8_t)*text++;
    (void)UartDriver_Write(&value, 1U);
  }
}

static void write_line(const char *text)
{
  write_text("\r\n");
  write_text(text);
  write_text("\r\n");
}

static void show_prompt(void)
{
  write_line("Enter the code. Type '+' to change it.");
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

static uint8_t is_alphanumeric(uint8_t value)
{
  return (uint8_t)((value >= '0' && value <= '9') ||
                   (value >= 'A' && value <= 'Z') ||
                   (value >= 'a' && value <= 'z'));
}

static uint8_t uppercase_ascii(uint8_t value)
{
  return (value >= 'a' && value <= 'z') ? (uint8_t)(value - 'a' + 'A') : value;
}

static void reset_attempt(void)
{
  input_position = 0U;
  first_input_at = 0U;
}

static void reject_symbol(uint32_t now_ms, const char *message)
{
  (void)now_ms;
  reset_attempt();
  mistakes++;
  queue_feedback(BOARD_LED_RED, FEEDBACK_PULSE_MS);
  write_line(message);

  if (mistakes >= 3U)
  {
    state = APP_LOCKOUT_PENDING;
  }
}

static void begin_code_change(void)
{
  reset_attempt();
  pending_code_length = 0U;
  ignore_confirmation_enter = 0U;
  state = APP_CHANGE_CODE;
  write_line("Enter a new code (1 to 8 letters or digits). Press Enter to finish.");
}

static void ask_to_activate(uint8_t reached_maximum)
{
  state = APP_CONFIRM_CODE;
  ignore_confirmation_enter = reached_maximum;
  write_line("Activate the new code? Enter y to confirm; any other key cancels.");
}

static void cancel_code_change(void)
{
  pending_code_length = 0U;
  ignore_confirmation_enter = 0U;
  state = APP_INPUT;
  write_line("Code change cancelled.");
  show_prompt();
}

static void process_code_symbol(uint8_t value, uint32_t now_ms)
{
  uint8_t symbol;

  if (value == '+')
  {
    begin_code_change();
    return;
  }

  if (!is_alphanumeric(value))
  {
    reject_symbol(now_ms, "Use letters, digits, or '+' for a command.");
    return;
  }

  symbol = uppercase_ascii(value);
  if (symbol != active_code[input_position])
  {
    reject_symbol(now_ms, "Wrong code symbol.");
    return;
  }

  if (input_position == 0U)
  {
    first_input_at = now_ms;
  }

  input_position++;
  queue_feedback(BOARD_LED_YELLOW, FEEDBACK_PULSE_MS);

  if (input_position >= active_code_length)
  {
    reset_attempt();
    mistakes = 0U;
    state = APP_OPEN_PENDING;
    write_line("Code accepted.");
  }
}

static void process_change_symbol(uint8_t value)
{
  if (value == '+' || !is_alphanumeric(value))
  {
    write_line("The new code can contain only letters and digits.");
    return;
  }

  if (pending_code_length < CODE_MAX_LENGTH)
  {
    pending_code[pending_code_length++] = uppercase_ascii(value);
  }

  if (pending_code_length == CODE_MAX_LENGTH)
  {
    ask_to_activate(1U);
  }
}

static void process_confirmation(uint8_t value)
{
  uint8_t index;

  if (uppercase_ascii(value) != 'Y')
  {
    cancel_code_change();
    return;
  }

  for (index = 0U; index < pending_code_length; index++)
  {
    active_code[index] = pending_code[index];
  }
  active_code_length = pending_code_length;
  pending_code_length = 0U;
  ignore_confirmation_enter = 0U;
  mistakes = 0U;
  reset_attempt();
  state = APP_INPUT;
  write_line("New code activated.");
  show_prompt();
}

static void process_enter(void)
{
  if (state == APP_CHANGE_CODE)
  {
    if (pending_code_length == 0U)
    {
      cancel_code_change();
    }
    else
    {
      ask_to_activate(0U);
    }
  }
  else if (state == APP_CONFIRM_CODE)
  {
    if (ignore_confirmation_enter)
    {
      ignore_confirmation_enter = 0U;
    }
    else
    {
      cancel_code_change();
    }
  }
}

static void reset_all_state(void)
{
  state = APP_INPUT;
  reset_attempt();
  pending_code_length = 0U;
  mistakes = 0U;
  ignore_confirmation_enter = 0U;
  previous_byte_was_cr = 0U;
  red_is_on = 0U;
  clear_feedback();
}

void LockApp_Init(void)
{
  uint8_t index;

  active_code_length = (uint8_t)(sizeof(default_code) - 1U);
  for (index = 0U; index < active_code_length; index++)
  {
    active_code[index] = default_code[index];
  }

  reset_all_state();
  write_line("Code lock ready. Password is case-insensitive.");
  show_prompt();
}

void LockApp_OnByte(uint8_t value, uint32_t now_ms)
{
  uint8_t echo[3];

  if (value == '\n' && previous_byte_was_cr)
  {
    previous_byte_was_cr = 0U;
    return;
  }

  previous_byte_was_cr = (uint8_t)(value == '\r');

  if (value == '\r' || value == '\n')
  {
    echo[0] = '\r';
    echo[1] = '\n';
    (void)UartDriver_Write(echo, 2U);
    process_enter();
    return;
  }

  if ((value == 0x08U || value == 0x7FU) && state == APP_CHANGE_CODE)
  {
    if (pending_code_length > 0U)
    {
      pending_code_length--;
      echo[0] = '\b';
      echo[1] = ' ';
      echo[2] = '\b';
      (void)UartDriver_Write(echo, 3U);
    }
    return;
  }

  (void)UartDriver_Write(&value, 1U);

  if (state == APP_INPUT)
  {
    process_code_symbol(value, now_ms);
  }
  else if (state == APP_CHANGE_CODE)
  {
    process_change_symbol(value);
  }
  else if (state == APP_CONFIRM_CODE)
  {
    ignore_confirmation_enter = 0U;
    process_confirmation(value);
  }
}

void LockApp_Poll(uint32_t now_ms)
{
  feedback_poll(now_ms);

  if (state == APP_INPUT && input_position > 0U &&
      (uint32_t)(now_ms - first_input_at) >= INPUT_TIMEOUT_MS)
  {
    reset_attempt();
    queue_feedback(BOARD_LED_YELLOW, TIMEOUT_PULSE_MS);
    state = APP_TIMEOUT_PENDING;
  }

  switch (state)
  {
    case APP_OPEN_PENDING:
      if (feedback_is_idle())
      {
        BoardIO_SetLed(BOARD_LED_GREEN, 1U);
        state_started_at = now_ms;
        state = APP_OPEN;
      }
      break;

    case APP_OPEN:
      if ((uint32_t)(now_ms - state_started_at) >= OPEN_TIME_MS)
      {
        BoardIO_SetLed(BOARD_LED_GREEN, 0U);
        mistakes = 0U;
        state = APP_INPUT;
        write_line("Lock ready.");
        show_prompt();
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
        write_line("Three wrong symbols. Locked for 5 seconds.");
      }
      break;

    case APP_LOCKOUT:
      if ((uint32_t)(now_ms - state_started_at) >= LOCK_TIME_MS)
      {
        BoardIO_SetLed(BOARD_LED_RED, 0U);
        red_is_on = 0U;
        mistakes = 0U;
        state = APP_INPUT;
        write_line("Lock ready.");
        show_prompt();
      }
      else if ((uint32_t)(now_ms - blink_changed_at) >= RED_BLINK_MS)
      {
        blink_changed_at = now_ms;
        red_is_on = (uint8_t)!red_is_on;
        BoardIO_SetLed(BOARD_LED_RED, red_is_on);
      }
      break;

    case APP_TIMEOUT_PENDING:
      if (feedback_is_idle())
      {
        state = APP_INPUT;
        write_line("Input timed out. Start again.");
      }
      break;

    case APP_INPUT:
    case APP_CHANGE_CODE:
    case APP_CONFIRM_CODE:
    default:
      break;
  }
}

void LockApp_OnModeChanged(UartMode mode)
{
  reset_all_state();
  write_line(mode == UART_MODE_INTERRUPT ?
             "UART mode: interrupts." : "UART mode: polling.");
  show_prompt();
}

#include "app.h"
#include "main.h"
#include "tim.h"
#include "usart.h"
#include "clock_protocol.h"
#include "dashboard.h"
#include "dht11.h"
#include "seven_seg.h"
#include "telemetry.h"

#define KEY_DEBOUNCE_MS 25U
#define RX_BUDGET 8U

/* 256 slots; 8-bit head/tail wrap naturally. Leave one slot empty.
   USART1 ISR is the only writer of head; main is the only writer of tail. */
static volatile uint8_t rx_head, rx_tail, rx_queue[256];
static volatile bool rx_fault;
static bool probe_required;
static uint32_t sample_sequence;
static uint8_t rx_byte;
static ClockProtocol protocol;
static volatile ClockDate clock_state = {0U, 1U, 1U, 6U, 0U, 0U, 0U};

typedef struct {
  uint32_t changed_ms;
  bool raw_down, stable_down;
} KeyState;
static KeyState keys[3];

static uint32_t lock_irq(void)
{
  const uint32_t saved = __get_PRIMASK();
  __disable_irq();
  return saved;
}

static ClockDate clock_snapshot(void)
{
  const uint32_t saved = lock_irq();
  const ClockDate snapshot = clock_state;
  __set_PRIMASK(saved);
  return snapshot;
}

static bool commit_packet(const ClockDate *candidate)
{
  const uint32_t saved = lock_irq();
  const bool can_commit = !rx_fault && !probe_required;
  if (can_commit) {
    clock_state = *candidate;
    /* The new second starts at this write, not at the previous clock phase. */
    __HAL_TIM_SET_COUNTER(&htim6, 0U);
    __HAL_TIM_CLEAR_FLAG(&htim6, TIM_FLAG_UPDATE);
  }
  __set_PRIMASK(saved);
  return can_commit;
}

static void poll_uart(void)
{
  Telemetry_Poll();
  const uint32_t saved = lock_irq();
  if (rx_fault) {
    rx_tail = rx_head;
    protocol.position = 0U;
    probe_required = true;
    rx_fault = false;
  }
  __set_PRIMASK(saved);
  for (unsigned n = 0U; n < RX_BUDGET && Telemetry_CanReply(); ++n) {
    const uint8_t tail = rx_tail;
    if (tail == rx_head || rx_fault) break;
    const uint8_t byte = rx_queue[tail];
    rx_tail = (uint8_t)(tail + 1U);
    ClockDate candidate;
    ClockPacketResult result = ClockProtocol_Push(&protocol, byte, &candidate);
    if (result == CLOCK_REJECTED && byte == 0xffU) probe_required = false;
    if (result == CLOCK_ACCEPTED && !commit_packet(&candidate)) result = CLOCK_REJECTED;
    Telemetry_Clock(protocol.ack, protocol.position, result, &candidate);
  }
  Telemetry_Poll();
}

static void poll_keys(void)
{
  static GPIO_TypeDef *const ports[] = {KEY_HOUR_GPIO_Port, KEY_MINUTE_GPIO_Port, KEY_SECOND_GPIO_Port};
  static const uint16_t pins[] = {KEY_HOUR_Pin, KEY_MINUTE_Pin, KEY_SECOND_Pin};
  const uint32_t now = HAL_GetTick();
  for (unsigned i = 0U; i < 3U; ++i) {
    const bool down = HAL_GPIO_ReadPin(ports[i], pins[i]) == GPIO_PIN_RESET;
    KeyState *key = &keys[i];
    if (down != key->raw_down) {
      key->raw_down = down;
      key->changed_ms = now;
    } else if (down != key->stable_down && (uint32_t)(now - key->changed_ms) >= KEY_DEBOUNCE_MS) {
      key->stable_down = down;
      if (down) {
        const uint32_t saved = lock_irq();
        ClockDate adjusted = clock_state;
        Clock_Adjust(&adjusted, i);
        clock_state = adjusted;
        __set_PRIMASK(saved);
      }
    }
  }
}

void App_Init(void)
{
  DHT11_Init();
  __HAL_TIM_CLEAR_FLAG(&htim6, TIM_FLAG_UPDATE);
  __HAL_TIM_CLEAR_FLAG(&htim7, TIM_FLAG_UPDATE);
  if (HAL_TIM_Base_Start_IT(&htim6) != HAL_OK || HAL_TIM_Base_Start_IT(&htim7) != HAL_OK) {
    Error_Handler();
  }
  Dashboard_Init();
  const ClockDate snapshot = clock_snapshot();
  Dashboard_UpdateClock(&snapshot);
  Dashboard_UpdateSensor(DHT11_GetReading());
  if (HAL_UART_Receive_IT(&huart1, &rx_byte, 1U) != HAL_OK) Error_Handler();
}

void App_Poll(void)
{
  poll_uart();
  poll_keys();
  if (DHT11_Poll()) {
    const DhtReading *reading = DHT11_GetReading();
    Telemetry_Sample(++sample_sequence, reading);
    Dashboard_UpdateSensor(reading);
  }
  const ClockDate snapshot = clock_snapshot();
  Dashboard_UpdateClock(&snapshot);
  Telemetry_Poll();
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *uart)
{
  if (uart != &huart1) return;
  /* HAL calls its error callback after this one in the error path. Do not
     rearm here in that case: Receive_IT would clear the pending HAL error. */
  if (uart->ErrorCode != HAL_UART_ERROR_NONE) return;
  const uint8_t head = rx_head;
  const uint8_t next = (uint8_t)(head + 1U);
  if (next != rx_tail) {
    rx_queue[head] = rx_byte;
    rx_head = next;
  } else {
    rx_fault = true;
  }
  if (HAL_UART_Receive_IT(uart, &rx_byte, 1U) != HAL_OK) rx_fault = true;
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *uart)
{
  if (uart != &huart1) return;
  /* After a UART fault the foreground discards the partial frame and
     requires a frame ending in the invalid 0xff alignment byte. */
  rx_fault = true;
  if (uart->RxState == HAL_UART_STATE_READY) {
    (void)HAL_UART_Receive_IT(uart, &rx_byte, 1U);
  }
}

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *tim)
{
  if (tim->Instance == TIM6) {
    ClockDate next = clock_state;
    Clock_NextSecond(&next);
    clock_state = next;
  } else if (tim->Instance == TIM7) {
    const ClockDate snapshot = clock_snapshot();
    SevenSeg_Scan(&snapshot);
  }
}

void HAL_GPIO_EXTI_Callback(uint16_t pin)
{
  if (pin == DHT11_DATA_Pin) DHT11_OnEdge();
}

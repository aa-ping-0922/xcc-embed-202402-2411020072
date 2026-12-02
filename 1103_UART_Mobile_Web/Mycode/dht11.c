#include "dht11.h"
#include "main.h"

#define SAMPLE_GAP_MS 2100U
#define START_LOW_MS 20U
#define CAPTURE_TIMEOUT_US 8000U
#define DATA_MODE_MASK GPIO_MODER_MODER13
#define DATA_OUTPUT_MODE GPIO_MODER_MODER13_0

#ifndef DHT11_TEST_FAIL_AFTER_FIRST_SAMPLE
#define DHT11_TEST_FAIL_AFTER_FIRST_SAMPLE 0
#endif

typedef enum { IDLE, START_LOW, CAPTURE, TIMER_UNAVAILABLE } Phase;
static Phase phase;
static DhtReading reading;
static uint32_t phase_ms, release_cycles, cycles_per_us;
static volatile uint32_t edge_cycles[DHT11_EDGE_COUNT];
static volatile uint8_t edge_count;
static volatile bool edge_error;

static void mask_exti(void)
{
  EXTI->IMR &= ~(uint32_t)DHT11_DATA_Pin;
  __HAL_GPIO_EXTI_CLEAR_IT(DHT11_DATA_Pin);
}

void DHT11_Init(void)
{
  mask_exti();
  /* PC13 is input with both-edge EXTI from CubeMX. Set the output type
     now so changing MODER cannot ever drive the sensor line high. */
  DHT11_DATA_GPIO_Port->OTYPER |= DHT11_DATA_Pin;
  DHT11_DATA_GPIO_Port->BSRR = DHT11_DATA_Pin;
  phase_ms = HAL_GetTick();
  phase = IDLE;
  reading = (DhtReading){.status = DHT11_WAITING};

  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  const uint32_t before = DWT->CYCCNT;
  __NOP(); __NOP(); __NOP();
  cycles_per_us = SystemCoreClock / 1000000U;
  if (DWT->CYCCNT == before || cycles_per_us == 0U) {
    phase = TIMER_UNAVAILABLE;
    DHT11_Apply(&reading, DHT11_TIMER_ERROR, 0);
  }
}

void DHT11_OnEdge(void)
{
  const uint32_t now = DWT->CYCCNT;
  const bool high = (DHT11_DATA_GPIO_Port->IDR & DHT11_DATA_Pin) != 0U;
  const uint8_t i = edge_count;
  if (i == 0U && high) return;  /* Our own open-drain release edge. */
  if (i >= DHT11_EDGE_COUNT) return;
  if (high != ((i & 1U) != 0U)) {
    mask_exti();
    edge_error = true;
    return;
  }
  edge_cycles[i] = now;
  edge_count = i + 1U;
  if (i + 1U == DHT11_EDGE_COUNT) mask_exti();
}

const DhtReading *DHT11_GetReading(void)
{
  return &reading;
}

bool DHT11_Poll(void)
{
  const uint32_t ms = HAL_GetTick();
  if (phase == TIMER_UNAVAILABLE && (uint32_t)(ms - phase_ms) >= SAMPLE_GAP_MS) {
    phase_ms = ms;
    return true;
  }
  if (phase == IDLE && (uint32_t)(ms - phase_ms) >= SAMPLE_GAP_MS) {
    /* Prepare ODR low before switching the pin to open-drain output. */
    DHT11_DATA_GPIO_Port->BSRR = (uint32_t)DHT11_DATA_Pin << 16U;
    MODIFY_REG(DHT11_DATA_GPIO_Port->MODER, DATA_MODE_MASK, DATA_OUTPUT_MODE);
    phase_ms = HAL_GetTick();
    phase = START_LOW;
  } else if (phase == START_LOW && (uint32_t)(ms - phase_ms) >= START_LOW_MS) {
    edge_count = 0U;
    edge_error = false;
    __HAL_GPIO_EXTI_CLEAR_IT(DHT11_DATA_Pin);
    release_cycles = DWT->CYCCNT;
    EXTI->IMR |= DHT11_DATA_Pin;
    DHT11_DATA_GPIO_Port->BSRR = DHT11_DATA_Pin;
    CLEAR_BIT(DHT11_DATA_GPIO_Port->MODER, DATA_MODE_MASK);
    phase = CAPTURE;
  } else if (phase == CAPTURE) {
    const bool timed_out = (uint32_t)(DWT->CYCCNT - release_cycles) >=
                           CAPTURE_TIMEOUT_US * cycles_per_us;
    if (!timed_out && !edge_error && edge_count < DHT11_EDGE_COUNT) return false;
    mask_exti();
    DhtSample sample = {.temperature_tenths = 0, .humidity_tenths = 0};
    DhtStatus status = DHT11_TIMEOUT;
    if (edge_error) {
      status = DHT11_PULSE_ERROR;
    } else if (edge_count == DHT11_EDGE_COUNT) {
      /* Use capture timestamps, not foreground dispatch time, for the deadline. */
      if ((uint32_t)(edge_cycles[DHT11_EDGE_COUNT - 1U] - release_cycles) <
          CAPTURE_TIMEOUT_US * cycles_per_us) {
        status = DHT11_Decode(edge_cycles, cycles_per_us, &sample);
      }
    }
    if (DHT11_TEST_FAIL_AFTER_FIRST_SAMPLE && reading.has_sample) {
      status = DHT11_CHECKSUM_ERROR;
    }
    DHT11_Apply(&reading, status, &sample);
    phase_ms = HAL_GetTick();  /* Start the next 2.1 s wait after this transaction. */
    phase = IDLE;
    return true;
  }
  return false;
}

#include "telemetry.h"
#include "usart.h"
#include <inttypes.h>
#include <stdio.h>

/* Only the foreground writes TX. The USART interrupt owns RX. */
static char queue[256];
static uint8_t head, tail;

static unsigned room(void)
{
  return (uint8_t)(tail - head - 1U);
}

static void append(const char *line, int length)
{
  if (length <= 0 || length >= 64 || (unsigned)length > room()) return;
  for (int i = 0; i < length; ++i) queue[head++] = line[i];
}

void Telemetry_Poll(void)
{
  while (tail != head && __HAL_UART_GET_FLAG(&huart1, UART_FLAG_TXE)) {
    huart1.Instance->DR = (uint8_t)queue[tail++];
  }
}

bool Telemetry_CanReply(void)
{
  /* Preserve a separate slot for the next sample even during clock traffic. */
  return room() >= 128U;
}

void Telemetry_Clock(uint8_t ack, uint8_t position, ClockPacketResult result, const ClockDate *date)
{
  char line[64];
  int n = snprintf(line, sizeof(line), "ACK,%u,%u\n", (unsigned)ack, (unsigned)position);
  append(line, n);
  if (result == CLOCK_ACCEPTED) {
    n = snprintf(line, sizeof(line), "TIME,%u,OK,%02X%02X%02X%02X%02X%02X%02X\n",
                 (unsigned)ack, (unsigned)date->year, (unsigned)date->month,
                 (unsigned)date->day, (unsigned)date->weekday, (unsigned)date->hour,
                 (unsigned)date->minute, (unsigned)date->second);
    append(line, n);
  } else if (result == CLOCK_REJECTED) {
    n = snprintf(line, sizeof(line), "TIME,%u,INVALID\n", (unsigned)ack);
    append(line, n);
  }
}

void Telemetry_Sample(uint32_t sequence, const DhtReading *reading)
{
  char line[64];
  int n;
  if (reading->status == DHT11_OK) {
    n = snprintf(line, sizeof(line), "ENV,%" PRIu32 ",%d,%u\n", sequence,
                 (int)reading->last.temperature_tenths, (unsigned)reading->last.humidity_tenths);
  } else {
    static const char *const reasons[] = {
      "WAITING", "OK", "TIMEOUT", "PULSE", "CHECKSUM", "DATA", "TIMER"
    };
    n = snprintf(line, sizeof(line), "ERR,%" PRIu32 ",%s\n", sequence, reasons[reading->status]);
  }
  append(line, n);
}

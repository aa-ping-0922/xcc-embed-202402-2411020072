#include "clock_protocol.h"

static uint8_t month_days(uint8_t year, uint8_t month)
{
  static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  /* In 2000–2099, every year divisible by four is a leap year. */
  return (uint8_t)(days[month - 1U] + ((month == 2U && year % 4U == 0U) ? 1U : 0U));
}

ClockPacketResult ClockProtocol_Push(ClockProtocol *rx, uint8_t byte, ClockDate *candidate)
{
  rx->ack = (uint8_t)(rx->ack + 1U);
  rx->packet[rx->position++] = byte;
  if (rx->position < CLOCK_PACKET_SIZE) {
    return CLOCK_INCOMPLETE;
  }
  rx->position = 0U;
  const uint8_t *p = rx->packet;
  if (p[0] > 99U || p[1] < 1U || p[1] > 12U || p[2] < 1U ||
      p[2] > month_days(p[0], p[1]) || p[3] < 1U || p[3] > 7U ||
      p[4] > 23U || p[5] > 59U || p[6] > 59U) {
    return CLOCK_REJECTED;
  }
  *candidate = (ClockDate){p[0], p[1], p[2], p[3], p[4], p[5], p[6]};
  return CLOCK_ACCEPTED;
}

void Clock_NextSecond(ClockDate *clock)
{
  if (++clock->second < 60U) return;
  clock->second = 0U;
  if (++clock->minute < 60U) return;
  clock->minute = 0U;
  if (++clock->hour < 24U) return;
  clock->hour = 0U;
  clock->weekday = (uint8_t)(clock->weekday % 7U + 1U);
  if (++clock->day <= month_days(clock->year, clock->month)) return;
  clock->day = 1U;
  if (++clock->month <= 12U) return;
  clock->month = 1U;
  clock->year = (uint8_t)((clock->year + 1U) % 100U);
}

void Clock_Adjust(ClockDate *clock, unsigned field)
{
  if (field == 0U) clock->hour = (uint8_t)((clock->hour + 1U) % 24U);
  if (field == 1U) clock->minute = (uint8_t)((clock->minute + 1U) % 60U);
  if (field == 2U) clock->second = (uint8_t)((clock->second + 1U) % 60U);
}

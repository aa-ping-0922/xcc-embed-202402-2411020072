#include "clock_protocol.h"
#include "dashboard.h"
#include "dht11_codec.h"
#include "lcd.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static ClockPacketResult feed(ClockProtocol *rx, const uint8_t packet[7], ClockDate *clock)
{
  for (unsigned i = 0U; i < 6U; ++i) {
    assert(ClockProtocol_Push(rx, packet[i], clock) == CLOCK_INCOMPLETE);
  }
  return ClockProtocol_Push(rx, packet[6], clock);
}

static void test_clock(void)
{
  const uint8_t packet[] = {0x1a, 0x0b, 0x1c, 0x06, 0x09, 0x29, 0x21};
  const uint8_t invalid[][7] = {
    {26, 13, 28, 6, 9, 41, 33}, {26, 2, 30, 1, 9, 41, 33},
    {26, 11, 28, 0, 9, 41, 33}, {26, 11, 28, 8, 9, 41, 33},
    {26, 11, 28, 6, 24, 0, 0}, {26, 11, 28, 6, 9, 60, 0},
    {26, 11, 28, 6, 9, 41, 60}, {100, 11, 28, 6, 9, 41, 33},
    {26, 0, 1, 1, 0, 0, 0}, {26, 11, 0, 1, 0, 0, 0}, {26, 2, 29, 7, 0, 0, 0}
  };
  ClockProtocol rx = {0};
  ClockDate clock = {0, 1, 1, 6, 0, 0, 0};
  for (unsigned i = 0U; i < 280U; ++i) {
    const ClockPacketResult result = ClockProtocol_Push(&rx, packet[i % 7U], &clock);
    assert(result == (i % 7U == 6U ? CLOCK_ACCEPTED : CLOCK_INCOMPLETE));
    assert(rx.ack == (uint8_t)(i + 1U));
    if (i < 6U) assert(clock.year == 0U);
  }
  assert(rx.ack == 0x18 && rx.position == 0U);
  assert(clock.year == 26U && clock.month == 11U && clock.day == 28U &&
         clock.weekday == 6U && clock.hour == 9U && clock.minute == 41U && clock.second == 33U);
  const ClockDate good = clock;
  for (unsigned k = 0U; k < sizeof(invalid) / sizeof(invalid[0]); ++k) {
    const uint8_t before = rx.ack;
    assert(feed(&rx, invalid[k], &clock) == CLOCK_REJECTED);
    assert(rx.ack == (uint8_t)(before + 7U));
    assert(memcmp(&good, &clock, sizeof(good)) == 0);
  }
  const uint8_t leap[] = {24, 2, 29, 7, 23, 59, 59};
  assert(feed(&rx, leap, &clock) == CLOCK_ACCEPTED);
  Clock_NextSecond(&clock);
  assert(clock.year == 24 && clock.month == 3 && clock.day == 1 && clock.weekday == 1 &&
         clock.hour == 0 && clock.minute == 0 && clock.second == 0);
  clock = (ClockDate){99, 12, 31, 7, 23, 59, 59};
  Clock_NextSecond(&clock);
  assert(clock.year == 0 && clock.month == 1 && clock.day == 1 && clock.weekday == 1);
  clock = (ClockDate){26, 11, 28, 3, 23, 59, 59};
  for (unsigned i = 0; i < 3; ++i) Clock_Adjust(&clock, i);
  assert(clock.day == 28 && clock.weekday == 3 && clock.hour == 0 && clock.minute == 0 && clock.second == 0);
  puts("PASS clock: atomic 7-byte frame, invalid frames, 280 ACKs/FF-00, calendar and field adjustment");
}

static void pulse_trace(uint32_t t[84], const uint8_t data[5])
{
  t[0] = UINT32_MAX - 4200U; /* Cross CYCCNT rollover during the test. */
  t[1] = t[0] + 80U * 168U;
  t[2] = t[1] + 80U * 168U;
  for (unsigned i = 0; i < 40; ++i) {
    const unsigned j = 3U + 2U * i;
    t[j] = t[j - 1] + 50U * 168U;
    t[j + 1] = t[j] + ((data[i / 8U] & (0x80U >> (i % 8U))) ? 70U : 28U) * 168U;
  }
  t[83] = t[82] + 50U * 168U;
}

static void test_sensor(void)
{
  uint32_t t[DHT11_EDGE_COUNT];
  uint8_t data[] = {53, 0, 16, 1, 70};
  DhtSample sample = {0};
  DhtReading reading = {.status = DHT11_WAITING};
  DHT11_Apply(&reading, DHT11_TIMEOUT, NULL);
  assert(reading.status == DHT11_TIMEOUT && !reading.has_sample);
  pulse_trace(t, data);
  assert(DHT11_Decode(t, 168, &sample) == DHT11_OK);
  assert(sample.humidity_tenths == 530 && sample.temperature_tenths == 161);
  DHT11_Apply(&reading, DHT11_OK, &sample);
  data[4] ^= 1U;
  pulse_trace(t, data);
  assert(DHT11_Decode(t, 168, &sample) == DHT11_CHECKSUM_ERROR);
  DHT11_Apply(&reading, DHT11_CHECKSUM_ERROR, NULL);
  assert(reading.status == DHT11_CHECKSUM_ERROR && reading.has_sample &&
         reading.last.humidity_tenths == 530 && reading.last.temperature_tenths == 161);
  t[4] = t[3] + 46U * 168U;
  assert(DHT11_Decode(t, 168, &sample) == DHT11_PULSE_ERROR);
  data[3] = 0x81;
  data[4] = (uint8_t)(data[0] + data[1] + data[2] + data[3]);
  pulse_trace(t, data);
  assert(DHT11_Decode(t, 168, &sample) == DHT11_OK && sample.temperature_tenths == -161);
  assert(DHT11_Decode(t, 0, &sample) == DHT11_TIMER_ERROR);
  puts("PASS DHT11: synthetic 40-bit frame, DWT wrap, bad pulse/checksum, last valid sample retained");
}

static bool cleared;
static unsigned date_draws;
static char date_text[32];
void LCD_Init(void) {}
void LCD_FillRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
  if (x == 0 && y == 101 && w == LCD_WIDTH && h == 18 && color == 0xffff) cleared = true;
}
void LCD_DrawText(uint16_t x, uint16_t y, const char *text, uint8_t scale,
                  uint16_t foreground, uint16_t background)
{
  (void)foreground;
  (void)background;
  if (y == 102) {
    assert(cleared && 2U * x + strlen(text) * scale * 8U == LCD_WIDTH);
    (void)snprintf(date_text, sizeof(date_text), "%s", text);
    cleared = false;
    ++date_draws;
  }
}
static void test_dashboard(void)
{
  ClockDate clock = {26, 11, 28, 3, 9, 41, 33};
  Dashboard_Init();
  Dashboard_UpdateClock(&clock);
  assert(!strcmp(date_text, "2026-11-28  Wednesday"));
  clock.weekday = 1;
  Dashboard_UpdateClock(&clock);
  assert(!strcmp(date_text, "2026-11-28  Monday"));
  ++clock.second;
  Dashboard_UpdateClock(&clock);
  assert(date_draws == 2);
  puts("PASS LCD call sequence: clear full date row then center Wednesday/Monday; no redundant date redraw");
}

int main(void)
{
  test_clock();
  test_sensor();
  test_dashboard();
  return 0;
}

#include "dashboard.h"
#include "lcd.h"
#include <stdio.h>
#include <string.h>

#define WHITE 0xffffU
#define INK LCD_RGB(20, 30, 68)
#define BLUE LCD_RGB(8, 53, 210)
#define GREEN LCD_RGB(145, 236, 129)
#define RED LCD_RGB(126, 29, 19)

static const char *const weekdays[] = {
  "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"
};
static ClockDate shown;
static bool clock_drawn;
static DhtReading shown_sensor;
static bool sensor_drawn;

static void centered(uint16_t y, const char *text, uint8_t scale,
                     uint16_t foreground, uint16_t background)
{
  const size_t width = strlen(text) * scale * 8U;
  if (width > LCD_WIDTH) return;
  LCD_DrawText((uint16_t)((LCD_WIDTH - width) / 2U), y, text, scale, foreground, background);
}

void Dashboard_Init(void)
{
  LCD_Init();
  LCD_FillRect(0U, 120U, LCD_WIDTH, 120U, BLUE);
  LCD_FillRect(56U, 47U, 208U, 50U, GREEN);
  centered(22U, "USART Clock + DHT11 Monitor", 1U, INK, WHITE);
  clock_drawn = false;
  sensor_drawn = false;
}

void Dashboard_UpdateClock(const ClockDate *now)
{
  char text[32];
  if (!clock_drawn || shown.hour != now->hour || shown.minute != now->minute ||
      shown.second != now->second) {
    (void)snprintf(text, sizeof(text), "%02u:%02u:%02u", (unsigned)now->hour,
                   (unsigned)now->minute, (unsigned)now->second);
    centered(48U, text, 3U, RED, GREEN);
  }
  if (!clock_drawn || shown.year != now->year || shown.month != now->month ||
      shown.day != now->day || shown.weekday != now->weekday) {
    const char *day = now->weekday >= 1U && now->weekday <= 7U ? weekdays[now->weekday - 1U] : "?";
    (void)snprintf(text, sizeof(text), "%04u-%02u-%02u  %s", 2000U + now->year,
                   (unsigned)now->month, (unsigned)now->day, day);
    LCD_FillRect(0U, 101U, LCD_WIDTH, 18U, WHITE);
    centered(102U, text, 1U, INK, WHITE);
  }
  shown = *now;
  clock_drawn = true;
}

void Dashboard_UpdateSensor(const DhtReading *reading)
{
  if (sensor_drawn && shown_sensor.status == reading->status &&
      shown_sensor.has_sample == reading->has_sample &&
      shown_sensor.last.temperature_tenths == reading->last.temperature_tenths &&
      shown_sensor.last.humidity_tenths == reading->last.humidity_tenths) return;
  shown_sensor = *reading;
  sensor_drawn = true;
  char temp[24] = "Temp: --.- C";
  char hum[24] = "Humi: --.- %RH";
  if (reading->has_sample) {
    const int t = reading->last.temperature_tenths;
    const unsigned mag = (unsigned)(t < 0 ? -t : t), h = reading->last.humidity_tenths;
    (void)snprintf(temp, sizeof(temp), "Temp: %s%u.%u C", t < 0 ? "-" : "", mag / 10U, mag % 10U);
    (void)snprintf(hum, sizeof(hum), "Humi: %u.%u %%RH", h / 10U, h % 10U);
  }
  const char *status = "DHT11: READ ERROR";
  const char *reason = "";
  switch (reading->status) {
    case DHT11_WAITING: status = "DHT11: WAITING"; break;
    case DHT11_OK: status = "DHT11: OK"; break;
    case DHT11_TIMEOUT: reason = "Timeout"; break;
    case DHT11_PULSE_ERROR: reason = "Pulse width / edge"; break;
    case DHT11_CHECKSUM_ERROR: reason = "Checksum"; break;
    case DHT11_DATA_ERROR: reason = "Invalid data"; break;
    case DHT11_TIMER_ERROR: reason = "DWT timer"; break;
  }
  LCD_FillRect(12U, 124U, 296U, 116U, BLUE);
  LCD_DrawText(14U, 124U, temp, 2U, WHITE, BLUE);
  LCD_DrawText(14U, 158U, hum, 2U, WHITE, BLUE);
  LCD_DrawText(14U, 198U, status, 1U, WHITE, BLUE);
  LCD_DrawText(14U, 218U, reason, 1U, WHITE, BLUE);
}

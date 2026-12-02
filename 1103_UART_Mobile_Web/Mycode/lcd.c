#include "lcd.h"
#include "main.h"
#include "lcd_font_8x16.h"

/* NE4 + (A6 << 1) for data on a 16-bit bus; A6 low for commands. */
#define LCD_COMMAND (*(volatile uint16_t *)0x6C00007EUL)
#define LCD_DATA    (*(volatile uint16_t *)0x6C000080UL)

typedef struct
{
  uint8_t command;
  uint8_t length;
  uint8_t data[15];
} LCD_Setting;

/* RGB565 initialization; MADCTL 0x68 is the board example's landscape orientation. */
static const LCD_Setting settings[] = {
  {0xcf, 3, {0x00, 0xc1, 0x30}},
  {0xed, 4, {0x64, 0x03, 0x12, 0x81}},
  {0xe8, 3, {0x85, 0x10, 0x7a}},
  {0xcb, 5, {0x39, 0x2c, 0x00, 0x34, 0x02}},
  {0xf7, 1, {0x20}},
  {0xea, 2, {0x00, 0x00}},
  {0xc0, 1, {0x1b}},
  {0xc1, 1, {0x01}},
  {0xc5, 2, {0x30, 0x30}},
  {0xc7, 1, {0xb7}},
  {0x36, 1, {0x68}},
  {0x3a, 1, {0x55}},
  {0xb1, 2, {0x00, 0x1a}},
  {0xb6, 2, {0x0a, 0xa2}},
  {0xf2, 1, {0x00}},
  {0x26, 1, {0x01}},
  {0xe0, 15, {0x0f, 0x2a, 0x28, 0x08, 0x0e, 0x08, 0x54, 0xa9,
              0x43, 0x0a, 0x0f, 0x00, 0x00, 0x00, 0x00}},
  {0xe1, 15, {0x00, 0x15, 0x17, 0x07, 0x11, 0x06, 0x2b, 0x56,
              0x3c, 0x05, 0x10, 0x0f, 0x3f, 0x3f, 0x0f}},
};

static void window(uint16_t x, uint16_t y, uint16_t x1, uint16_t y1)
{
  LCD_COMMAND = 0x2aU;
  LCD_DATA = x >> 8U;  LCD_DATA = x & 0xffU;
  LCD_DATA = x1 >> 8U; LCD_DATA = x1 & 0xffU;
  LCD_COMMAND = 0x2bU;
  LCD_DATA = y >> 8U;  LCD_DATA = y & 0xffU;
  LCD_DATA = y1 >> 8U; LCD_DATA = y1 & 0xffU;
  LCD_COMMAND = 0x2cU;
}

void LCD_Init(void)
{
  HAL_Delay(50U);
  LCD_COMMAND = 0x01U;
  HAL_Delay(120U);
  for (unsigned i = 0U; i < sizeof(settings) / sizeof(settings[0]); ++i) {
    LCD_COMMAND = settings[i].command;
    for (unsigned j = 0U; j < settings[i].length; ++j) LCD_DATA = settings[i].data[j];
  }
  LCD_COMMAND = 0x11U;
  HAL_Delay(120U);
  LCD_FillRect(0U, 0U, LCD_WIDTH, LCD_HEIGHT, 0xffffU);
  LCD_COMMAND = 0x29U;
}

void LCD_FillRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
  if (x >= LCD_WIDTH || y >= LCD_HEIGHT || !w || !h) return;
  if (w > LCD_WIDTH - x) w = (uint16_t)(LCD_WIDTH - x);
  if (h > LCD_HEIGHT - y) h = (uint16_t)(LCD_HEIGHT - y);
  window(x, y, (uint16_t)(x + w - 1U), (uint16_t)(y + h - 1U));
  for (uint32_t remaining = (uint32_t)w * h; remaining; --remaining) LCD_DATA = color;
}

void LCD_DrawText(uint16_t x, uint16_t y, const char *text, uint8_t scale,
                  uint16_t foreground, uint16_t background)
{
  if (!scale || y + 16U * scale > LCD_HEIGHT) return;
  const uint16_t width = (uint16_t)(8U * scale);
  for (; *text && x + width <= LCD_WIDTH; ++text, x = (uint16_t)(x + width)) {
    unsigned ch = (unsigned char)*text;
    if (ch < 32U || ch > 126U) ch = 32U;
    const uint8_t *glyph = lcd_font_8x16[ch - 32U];
    window(x, y, (uint16_t)(x + width - 1U), (uint16_t)(y + 16U * scale - 1U));
    for (unsigned row = 0U; row < 16U; ++row) {
      for (unsigned sy = 0U; sy < scale; ++sy) {
        for (unsigned col = 0U; col < 8U; ++col) {
          const uint16_t color = (glyph[row] & (1U << col)) ? foreground : background;
          for (unsigned sx = 0U; sx < scale; ++sx) LCD_DATA = color;
        }
      }
    }
  }
}

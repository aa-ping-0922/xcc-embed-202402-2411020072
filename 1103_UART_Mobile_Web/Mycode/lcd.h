#ifndef LCD_H
#define LCD_H

#include <stdint.h>

#define LCD_WIDTH 320U
#define LCD_HEIGHT 240U
#define LCD_RGB(r,g,b) ((uint16_t)((((r) & 0xf8U) << 8U) | (((g) & 0xfcU) << 3U) | ((b) >> 3U)))

void LCD_Init(void);
void LCD_FillRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void LCD_DrawText(uint16_t x, uint16_t y, const char *text, uint8_t scale,
                  uint16_t foreground, uint16_t background);

#endif

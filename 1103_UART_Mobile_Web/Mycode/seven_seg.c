#include "seven_seg.h"

/* Board FSMC NE3, 16-bit word: high byte selects position, low byte sets segments. */
#define SEG_PORT (*(volatile uint16_t *)0x68000000UL)

void SevenSeg_Scan(const ClockDate *new_frame)
{
  static const uint8_t digits[] = {0xc0,0xf9,0xa4,0xb0,0x99,0x92,0x82,0xf8,0x80,0x90};
  static const uint8_t select[] = {0xfe,0xfd,0xfb,0xf7,0xef,0xdf};
  static uint8_t slot;
  static uint8_t frame[6];
  if (slot == 0U) {
    frame[0] = new_frame->hour / 10U;   frame[1] = new_frame->hour % 10U;
    frame[2] = new_frame->minute / 10U; frame[3] = new_frame->minute % 10U;
    frame[4] = new_frame->second / 10U; frame[5] = new_frame->second % 10U;
  }
  uint8_t segments = digits[frame[slot]];
  if (slot == 1U || slot == 3U) segments &= 0x7fU;
  SEG_PORT = 0xffffU;  /* Blank before selecting the next digit. */
  SEG_PORT = (uint16_t)(((uint16_t)select[slot] << 8U) | segments);
  slot = (uint8_t)((slot + 1U) % 6U);
}

#ifndef CLOCK_PROTOCOL_H
#define CLOCK_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>

#define CLOCK_PACKET_SIZE 7U

typedef struct {
  uint8_t year, month, day, weekday, hour, minute, second;
} ClockDate;

typedef struct {
  uint8_t packet[CLOCK_PACKET_SIZE];
  uint8_t position;
  uint8_t ack;
} ClockProtocol;

typedef enum { CLOCK_INCOMPLETE, CLOCK_REJECTED, CLOCK_ACCEPTED } ClockPacketResult;

ClockPacketResult ClockProtocol_Push(ClockProtocol *rx, uint8_t byte, ClockDate *candidate);
void Clock_NextSecond(ClockDate *clock);
void Clock_Adjust(ClockDate *clock, unsigned field);

#endif

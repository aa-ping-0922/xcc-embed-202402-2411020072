#ifndef TELEMETRY_H
#define TELEMETRY_H
#include "clock_protocol.h"
#include "dht11_codec.h"

void Telemetry_Poll(void);
bool Telemetry_CanReply(void);
void Telemetry_Clock(uint8_t ack, uint8_t position, ClockPacketResult result, const ClockDate *date);
void Telemetry_Sample(uint32_t sequence, const DhtReading *reading);
#endif

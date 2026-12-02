#ifndef DASHBOARD_H
#define DASHBOARD_H

#include "clock_protocol.h"
#include "dht11_codec.h"

void Dashboard_Init(void);
void Dashboard_UpdateClock(const ClockDate *now);
void Dashboard_UpdateSensor(const DhtReading *reading);

#endif

#ifndef DHT11_H
#define DHT11_H

#include "dht11_codec.h"

void DHT11_Init(void);
/* Called often from the main loop; true means a new acquisition result is ready. */
bool DHT11_Poll(void);
const DhtReading *DHT11_GetReading(void);
void DHT11_OnEdge(void);

#endif

#ifndef DHT11_CODEC_H
#define DHT11_CODEC_H

#include <stdbool.h>
#include <stdint.h>

/* Response falling/rising/falling, 40 rising/falling pairs, final release. */
#define DHT11_EDGE_COUNT 84U

typedef enum {
  DHT11_WAITING, DHT11_OK, DHT11_TIMEOUT, DHT11_PULSE_ERROR,
  DHT11_CHECKSUM_ERROR, DHT11_DATA_ERROR, DHT11_TIMER_ERROR
} DhtStatus;

typedef struct {
  int16_t temperature_tenths;
  uint16_t humidity_tenths;
} DhtSample;

typedef struct {
  DhtSample last;
  DhtStatus status;
  bool has_sample;
} DhtReading;

DhtStatus DHT11_Decode(const volatile uint32_t edges[DHT11_EDGE_COUNT],
                       uint32_t cycles_per_us, DhtSample *sample);
void DHT11_Apply(DhtReading *reading, DhtStatus status, const DhtSample *sample);

#endif

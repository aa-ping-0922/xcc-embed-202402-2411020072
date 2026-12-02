#include "dht11_codec.h"

static bool in_range(uint32_t width, unsigned minimum, unsigned maximum,
                     uint32_t cycles)
{
  return width >= minimum * cycles && width <= maximum * cycles;
}

DhtStatus DHT11_Decode(const volatile uint32_t edges[DHT11_EDGE_COUNT],
                       uint32_t cycles, DhtSample *sample)
{
  uint8_t data[5] = {0};
  if (cycles == 0U) return DHT11_TIMER_ERROR;
  if (!in_range(edges[1] - edges[0], 45U, 115U, cycles) ||
      !in_range(edges[2] - edges[1], 45U, 115U, cycles) ||
      !in_range(edges[83] - edges[82], 18U, 105U, cycles)) {
    return DHT11_PULSE_ERROR;
  }
  for (unsigned i = 0U; i < 40U; ++i) {
    const unsigned j = 3U + i * 2U;
    const uint32_t low = edges[j] - edges[j - 1U];
    const uint32_t high = edges[j + 1U] - edges[j];
    if (!in_range(low, 20U, 90U, cycles)) return DHT11_PULSE_ERROR;
    const bool one = in_range(high, 49U, 104U, cycles);
    if (!one && !in_range(high, 12U, 43U, cycles)) return DHT11_PULSE_ERROR;
    data[i / 8U] = (uint8_t)((data[i / 8U] << 1U) | (one ? 1U : 0U));
  }
  if ((uint8_t)(data[0] + data[1] + data[2] + data[3]) != data[4]) {
    return DHT11_CHECKSUM_ERROR;
  }
  if (data[0] > 100U || data[1] > 9U || (data[0] == 100U && data[1] != 0U) ||
      (data[3] & 0x7fU) > 9U) {
    return DHT11_DATA_ERROR;
  }
  sample->humidity_tenths = (uint16_t)(data[0] * 10U + data[1]);
  const int16_t temperature = (int16_t)(data[2] * 10U + (data[3] & 0x7fU));
  sample->temperature_tenths = ((data[3] & 0x80U) != 0U) ? -temperature : temperature;
  return DHT11_OK;
}

void DHT11_Apply(DhtReading *reading, DhtStatus status, const DhtSample *sample)
{
  reading->status = status;
  if (status == DHT11_OK) {
    reading->last = *sample;
    reading->has_sample = true;
  }
}

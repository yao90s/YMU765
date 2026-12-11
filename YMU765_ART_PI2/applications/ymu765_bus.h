#ifndef YMU765_BUS_H
#define YMU765_BUS_H

#include <stdbool.h>
#include <stdint.h>

void ymu_bus_write(unsigned a0, uint8_t data);
void ymu_bus_write_pcm(const uint8_t *data, uint16_t length);
uint8_t ymu_bus_read(unsigned a0);
void ymu_bus_reset(bool high);

#endif

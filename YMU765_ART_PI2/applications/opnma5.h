#ifndef OPNMA5_H
#define OPNMA5_H

#include "ymu765.h"

ymu_status_t opnma5_init(uint32_t clock_hz, bool opna, bool adpcm);
void opnma5_enable_defeated_fm6(void);
void opnma5_write(uint16_t address, uint8_t value, uint64_t ticks);
ymu_status_t opnma5_flush(uint64_t ticks, uint32_t wait_ticks);
void opnma5_stop(void);

#endif

#ifndef OPL3MA5_H
#define OPL3MA5_H

#include "ymu765.h"

ymu_status_t opl3ma5_init(uint32_t clock_hz);
ymu_status_t opl3ma5_init_dual_opl2(uint32_t clock_hz, bool stereo);
ymu_status_t opl3ma5_write(uint16_t address, uint8_t value);
ymu_status_t opl3ma5_flush(void);
void opl3ma5_stop(void);

#endif

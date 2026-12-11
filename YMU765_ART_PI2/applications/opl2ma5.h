#ifndef OPL2MA5_H
#define OPL2MA5_H

#include "ymu765.h"

#ifndef YMU765_OPL2_PCM_DRUMS
#define YMU765_OPL2_PCM_DRUMS 1
#endif

#ifndef YMU765_OPL2_ADAPTIVE_CY
#define YMU765_OPL2_ADAPTIVE_CY 1
#endif

typedef struct {
    uint32_t time_ms;
    uint8_t address;
    uint8_t value;
} opl2_vgm_event_t;

/* 调用 ymu_init(48000) 后初始化。clock_hz 为 VGM 头的 YM3812 输入时钟。 */
ymu_status_t opl2ma5_init(uint32_t clock_hz);
/* 换曲时复位 OPL 寄存器、静音 FM / WT 槽，复用已下载的参考采样。 */
ymu_status_t opl2ma5_next_track(uint32_t clock_hz);
/* 同一时刻的写入必须保持原顺序。KEY 和节奏触发边沿在 write 中处理。 */
ymu_status_t opl2ma5_write(uint8_t address, uint8_t value);
/* 同一时刻的一组写入后提交音高和音色更新。 */
ymu_status_t opl2ma5_flush(void);
void opl2ma5_stop(void);

#endif

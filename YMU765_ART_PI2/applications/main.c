#include <rtthread.h>
#include "stm32h7rsxx.h"
#include "stm32h7rsxx_hal.h"
#include "psram_port.h"
#include "ymu765.h"
#include "ymu765_bus.h"

void music_shell_init(void);

/* The ART-Pi2 bootloader maps external flash before jumping to this image. */
static int vtor_config(void)
{
    SCB->VTOR = XSPI2_BASE;
    return 0;
}
INIT_BOARD_EXPORT(vtor_config);

static int protect_unused_gfxmmu(void)
{
    /* ES0596 §2.2.17: a speculative access here can lock up the system bus. */
    MPU_Region_InitTypeDef region = {
        .Enable = MPU_REGION_ENABLE,
        .Number = MPU_REGION_NUMBER6,
        .BaseAddress = 0x25000000u,
        .Size = MPU_REGION_SIZE_16MB,
        .AccessPermission = MPU_REGION_NO_ACCESS,
        .DisableExec = MPU_INSTRUCTION_ACCESS_DISABLE,
        .TypeExtField = MPU_TEX_LEVEL0,
        .IsShareable = MPU_ACCESS_SHAREABLE,
        .IsCacheable = MPU_ACCESS_NOT_CACHEABLE,
        .IsBufferable = MPU_ACCESS_BUFFERABLE
    };

    const rt_base_t level = rt_hw_interrupt_disable();
    const uint32_t control = MPU->CTRL;
    HAL_MPU_Disable();
    HAL_MPU_ConfigRegion(&region);
    HAL_MPU_Enable(control);
    rt_hw_interrupt_enable(level);
    return RT_EOK;
}
/* Run after the BSP configures its MPU regions and before device/app init. */
INIT_PREV_EXPORT(protect_unused_gfxmmu);

static int init_music_heap(void)
{
    static struct rt_memheap music_heap;
    /* The ART-Pi2 bootloader maps PSRAM. The RT-Thread system heap can
       fall back here when a track fills the internal SRAM with samples. */
    return rt_memheap_init(&music_heap, "music", (void *)PSRAM_BANK_ADDR, 512u * 1024u);
}
INIT_PREV_EXPORT(init_music_heap);

int main(void)
{
    rt_kprintf("YMU765 on ART-Pi2, 8-bit GPIO bus\n");
    ymu_board_init();
    ymu_status_t result = ymu_init(YMU765_SCORE_RATE_HZ);
    if (result != YMU_OK)
    {
        rt_kprintf("YMU765 READBACK FAIL: rc=%d status=0x%02x errors=%u\n",
                   (int)result, (unsigned)ymu_read_status(), (unsigned)ymu_err_count);
        ymu_bus_reset(false);
        return -RT_ERROR;
    }

    const uint8_t pll1 = ymu_ireg_read(YMU_IMD_PLL_SETTING1);
    const uint8_t pll2 = ymu_ireg_read(YMU_IMD_PLL_SETTING2);
    rt_kprintf("YMU765 READBACK PASS: PLL=%02x/%02x\n", (unsigned)pll1, (unsigned)pll2);
    rt_kprintf("YMU765 CLKI=%u Hz, sample rate=%u Hz\n", (unsigned)YMU765_CLKI_HZ,
               (unsigned)ymu_sample_rate_hz());

    static const uint8_t notes[] = {60u, 64u, 67u, 72u};
    ymu_set_volume(18u, 18u);
    for (unsigned i = 0; i < sizeof(notes) / sizeof(notes[0]); ++i)
    {
        ymu_note_on(0u, 0u, ymu_melody_voice(0u), notes[i], 100u);
        ymu_delay_ms(250u);
        ymu_note_off(0u, 0u);
        ymu_delay_ms(75u);
    }

    rt_kprintf("YMU765 tone test finished: errors=%u\n", (unsigned)ymu_err_count);
    if (ymu_err_count == 0u) { music_shell_init(); }
    return ymu_err_count == 0u ? RT_EOK : -RT_ERROR;
}

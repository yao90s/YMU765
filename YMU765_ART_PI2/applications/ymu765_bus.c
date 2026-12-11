#include <rthw.h>
#include <rtthread.h>
#include "stm32h7rsxx_hal.h"
#include "ymu765.h"
#include "ymu765_bus.h"

/* Base A: PE0..PE7 connect to YMU765 D0..D7 in order. */
#define DATA_MASK          0x00FFu
#define DATA_FIELDS_MASK   0xFFFFu
#define DATA_MODE_OUT      0x5555u
#define DATA_SPEED_MEDIUM  0x5555u

#define PIN_A0          GPIO_PIN_5   /* PF5, P1-28 */
#define PIN_CS          GPIO_PIN_6   /* PF6, P1-24 */
#define PIN_WR          GPIO_PIN_7   /* PF7, P1-23 */
#define PIN_RD          GPIO_PIN_8   /* PF8, P1-32 */
#define PIN_RST         GPIO_PIN_12  /* PF12, P1-10 */
#define PIN_IRQ         GPIO_PIN_13  /* PF13, P1-8, optional */
#define PIN_STROBES     (PIN_CS | PIN_WR | PIN_RD)

static void control_write(uint32_t pin, bool high)
{
    GPIOF->BSRR = high ? pin : (pin << 16u);
}

static void bus_delay(void)
{
    /* Measure from the GPIO write at any BSP clock frequency. */
    __DSB();
    rt_hw_us_delay(1u);
}

void ymu_board_init(void)
{
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();

    /* Set inactive strobes and keep the chip in reset before enabling outputs. */
    GPIOF->BSRR = PIN_STROBES | ((uint32_t)(PIN_A0 | PIN_RST) << 16u);
    GPIO_InitTypeDef gpio = {0};
    gpio.Pin = PIN_A0 | PIN_STROBES | PIN_RST;
    gpio.Mode = GPIO_MODE_OUTPUT_PP;
    gpio.Speed = GPIO_SPEED_FREQ_MEDIUM;
    HAL_GPIO_Init(GPIOF, &gpio);

    gpio.Mode = GPIO_MODE_INPUT;
    gpio.Pin = PIN_IRQ;
    HAL_GPIO_Init(GPIOF, &gpio);
    gpio.Pin = DATA_MASK;
    HAL_GPIO_Init(GPIOE, &gpio);
    GPIOE->OTYPER &= ~DATA_MASK;
    GPIOE->OSPEEDR = (GPIOE->OSPEEDR & ~DATA_FIELDS_MASK) | DATA_SPEED_MEDIUM;
}

void ymu_bus_write(unsigned a0, uint8_t data)
{
    control_write(PIN_A0, a0 != 0u);
    GPIOE->BSRR = (uint32_t)data | ((DATA_MASK & ~(uint32_t)data) << 16u);
    GPIOE->MODER = (GPIOE->MODER & ~DATA_FIELDS_MASK) | DATA_MODE_OUT;
    control_write(PIN_CS, false);
    bus_delay();
    control_write(PIN_WR, false);
    bus_delay();
    control_write(PIN_WR, true);
    bus_delay();
    control_write(PIN_CS, true);
    bus_delay();
}

static void pcm_bus_delay(uint32_t reload, uint32_t cycles)
{
    __DSB();
    const uint32_t start = SysTick->VAL;
    uint32_t elapsed;
    do {
        const uint32_t now = SysTick->VAL;
        elapsed = now <= start ? start - now : reload - now + start;
    } while (elapsed < cycles);
}

void ymu_bus_write_pcm(const uint8_t *data, uint16_t length)
{
    /* Allow at least 250 ns for each bus phase, including the write pulse. */
    const uint32_t reload = SysTick->LOAD + 1u;
    const uint32_t cycles = (reload * RT_TICK_PER_SECOND + 3999999u) / 4000000u;
    control_write(PIN_A0, true);
    GPIOE->MODER = (GPIOE->MODER & ~DATA_FIELDS_MASK) | DATA_MODE_OUT;
    while (length--) {
        const uint32_t byte = *data++;
        GPIOE->BSRR = byte | ((DATA_MASK & ~byte) << 16u);
        control_write(PIN_CS, false);
        pcm_bus_delay(reload, cycles);
        control_write(PIN_WR, false);
        pcm_bus_delay(reload, cycles);
        control_write(PIN_WR | PIN_CS, true);
        pcm_bus_delay(reload, cycles);
    }
}

uint8_t ymu_bus_read(unsigned a0)
{
    GPIOE->MODER &= ~DATA_FIELDS_MASK;
    control_write(PIN_A0, a0 != 0u);
    control_write(PIN_CS, false);
    bus_delay();
    control_write(PIN_RD, false);
    bus_delay();
    uint8_t data = (uint8_t)(GPIOE->IDR & DATA_MASK);
    control_write(PIN_RD | PIN_CS, true);
    bus_delay();
    return data;
}

void ymu_bus_reset(bool high)
{
    control_write(PIN_RST, high);
}

void ymu_delay_ms(uint32_t ms)
{
    rt_thread_mdelay(ms);
}

void ymu_delay_us(uint32_t us)
{
    rt_hw_us_delay(us);
}

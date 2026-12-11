/**
 * @file    ymu765.c
 * @brief   Yamaha YMU765 (MA-5) 驱动实现
 *
 * 字节级协议依据（与三星 SGH-D500 固件同源的 Yamaha MA Sound MiddleWare）：
 *   - 中间寄存器访问:  A0=0 写编号 -> A0=1 写/读数据
 *   - 控制寄存器写入:  A0=0 写 0x02（立即写），A0=1 送包
 *                     包 = [addr&0x7F] [(addr>>7)|0x80] [d0] ... [dn|0x80]
 *   - RAM 写入:        包 = [addr 3x7bit, 最后一个|0x80] [len, 最后一个|0x80] [原始数据]
 *   - 每个音符 = 6 字节声部块 + 通道号
 */

#include "ymu765.h"
#include "ymu765_bus.h"
#include <stddef.h>

#define YMU765_FM_GAIN 0x78u

enum { YMU_IRQ_ENABLE = 0x80u, YMU_TIMEOUT_LOOPS = 4000u };
uint32_t ymu_err_count;

/* 成功写入并读回 PLL 后的实际采样率，四舍五入到 Hz。 */
static uint32_t g_fs = YMU765_SCORE_RATE_HZ;

/* =====================================================================
 * 2. 基本寄存器/状态访问
 * ===================================================================== */
uint8_t ymu_read_status(void)
{
    return ymu_bus_read(0);                   /* A0=0 读 = 状态字节 */
}

static bool wait_status(uint8_t mask, uint32_t timeout_loops)
{
    while (timeout_loops--) {
        uint8_t status = ymu_read_status();
        if (status != 0xFFu && (status & mask) != 0u) { return true; }
    }
    ymu_err_count++;
    return false;
}

bool ymu_wait_fifo_empty(uint32_t timeout_loops)
{
    return wait_status(YMU_ST_EMP_W, timeout_loops);
}

void ymu_ireg_write(uint8_t id, uint8_t data)
{
    ymu_bus_write(0, (uint8_t)(id & 0x3Fu));
    ymu_bus_write(1, data);
    ymu_delay_us(1u);
    ymu_bus_write(0, YMU_IRQ_ENABLE);
}

uint8_t ymu_ireg_read(uint8_t id)
{
    ymu_bus_write(0, (uint8_t)(id & 0x3Fu));
    uint8_t value = ymu_bus_read(1);
    ymu_bus_write(0, YMU_IRQ_ENABLE);
    return value;
}

/* =====================================================================
 * 3. 控制寄存器 / RAM 访问
 * ===================================================================== */
static void send_addr_packet(uint16_t reg, const uint8_t *data, uint8_t n)
{
    uint8_t i;

    ymu_bus_write(0, YMU_IMD_INSTANT_WRITE);
    if (!ymu_wait_fifo_empty(YMU_TIMEOUT_LOOPS)) {
        ymu_bus_write(0, YMU_IRQ_ENABLE);
        return;
    }

    /* 地址组：低 7 位在前，最后一个字节 bit7=1 表示地址组结束 */
    ymu_bus_write(1, (uint8_t)(reg & 0x7Fu));
    ymu_bus_write(1, (uint8_t)(((reg >> 7) & 0x7Fu) | 0x80u));

    /* 数据组：最后一个数据字节 bit7=1 */
    for (i = 0; i + 1u < n; i++)
        ymu_bus_write(1, data[i]);
    ymu_bus_write(1, (uint8_t)(data[n - 1u] | 0x80u));
    ymu_bus_write(0, YMU_IRQ_ENABLE);
}

void ymu_ctl_write(uint16_t reg, uint8_t data)
{
    send_addr_packet(reg, &data, 1);
}

void ymu_ctl_write_n(uint16_t reg, const uint8_t *data, uint8_t n)
{
    if (n == 0u || data == NULL) return;
    send_addr_packet(reg, data, n);
}

ymu_status_t ymu_ctl_read(uint16_t reg, uint8_t *out)
{
    if (out == NULL) { return YMU_ERR_PARAM; }
    if (!ymu_wait_fifo_empty(YMU_TIMEOUT_LOOPS)) { return YMU_ERR_TIMEOUT; }

    ymu_bus_write(0, YMU_IMD_INSTANT_READ);
    if (reg >= 0x4000u) {
        ymu_bus_write(1, (uint8_t)(reg & 0x7Fu));
        reg >>= 7;
        ymu_bus_write(1, (uint8_t)(reg & 0x7Fu));
        reg >>= 7;
    } else if (reg >= 0x80u) {
        ymu_bus_write(1, (uint8_t)(reg & 0x7Fu));
        reg >>= 7;
    }
    ymu_bus_write(1, (uint8_t)((reg & 0x7Fu) | 0x80u));
    ymu_bus_write(1, 0x80u);                     /* 读缓冲 0 */

    if (!wait_status(YMU_ST_VALID_R, YMU_TIMEOUT_LOOPS)) {
        ymu_bus_write(0, YMU_IRQ_ENABLE);
        return YMU_ERR_TIMEOUT;
    }
    ymu_bus_write(0, 0x41u);                    /* 选择有效读缓冲 0 */
    *out = ymu_bus_read(1);
    ymu_bus_write(0, YMU_IRQ_ENABLE);
    return YMU_OK;
}

static ymu_status_t send_ram_chunk(uint16_t addr, const uint8_t *buf, uint16_t len, bool pcm)
{
    uint16_t i;

    ymu_bus_write(0, YMU_IMD_INSTANT_WRITE);
    if (!ymu_wait_fifo_empty(YMU_TIMEOUT_LOOPS)) {
        ymu_bus_write(0, YMU_IRQ_ENABLE);
        return YMU_ERR_TIMEOUT;
    }

    /* 地址组 21 位，3 个 7 位字节，最后一个带 0x80 */
    ymu_bus_write(1, (uint8_t)(addr & 0x7Fu));
    ymu_bus_write(1, (uint8_t)((addr >> 7) & 0x7Fu));
    ymu_bus_write(1, (uint8_t)(((addr >> 14) & 0x7Fu) | 0x80u));

    /* 长度组 */
    if (len < 0x80u) {
        ymu_bus_write(1, (uint8_t)(len | 0x80u));
    } else {
        ymu_bus_write(1, (uint8_t)(len & 0x7Fu));
        ymu_bus_write(1, (uint8_t)(((len >> 7) & 0x7Fu) | 0x80u));
    }

    /* 数据本体（不带结束标志，长度已经告诉芯片了） */
    if (pcm) {
        ymu_bus_write_pcm(buf, len);
    } else {
        for (i = 0; i < len; i++) { ymu_bus_write(1, buf[i]); }
    }

    ymu_bus_write(0, YMU_IRQ_ENABLE);
    return YMU_OK;
}

ymu_status_t ymu_ram_write(uint16_t addr, const uint8_t *buf, uint16_t len)
{
    const uint16_t chunk = 32;      /* 每包 32 字节，稳一点（FIFO 只有 64 字节） */

    while (len) {
        uint16_t n = (len > chunk) ? chunk : len;
        ymu_status_t result = send_ram_chunk(addr, buf, n, false);
        if (result != YMU_OK) { return result; }
        addr = (uint16_t)(addr + n);
        buf  += n;
        len  = (uint16_t)(len - n);
        if (!ymu_wait_fifo_empty(YMU_TIMEOUT_LOOPS)) { return YMU_ERR_TIMEOUT; }
    }
    return YMU_OK;
}

ymu_status_t ymu_ram_read(uint16_t addr, uint8_t *buf, uint16_t len)
{
    while (len--) {
        ymu_status_t st = ymu_ctl_read(addr++, buf);
        if (st != YMU_OK)
            return st;
        buf++;
    }
    return YMU_OK;
}

ymu_status_t ymu_seq_send(const uint8_t *stream, uint16_t len)
{
    uint16_t i = 0;

    ymu_bus_write(0, YMU_IMD_DELAYED_WRITE);      /* 延时写：进音序器 FIFO（512B） */
    while (i < len) {
        if (ymu_read_status() & YMU_ST_FULL_DW) {
            (void)ymu_wait_fifo_empty(20000);
            continue;
        }
        ymu_bus_write(1, stream[i++]);
        if ((i & 0x3Fu) == 0u)
            (void)ymu_wait_fifo_empty(20000);
    }
    return YMU_OK;
}

/* =====================================================================
 * 4. 复位 / 上电时序
 * ===================================================================== */
void ymu_hw_reset(void)
{
    ymu_bus_reset(false);
    ymu_delay_ms(5u);
    ymu_bus_reset(true);
    ymu_delay_ms(2u);
}

uint32_t ymu_sample_rate_hz(void)
{
    return g_fs;
}

void ymu_power_down(void)
{
    ymu_ireg_write(YMU_IMD_BASIC_SETTING, 0x00);
    ymu_ireg_write(YMU_IMD_PWR_DIGITAL, YMU_DP3 | YMU_DP2 | YMU_DP1);   /* DP0 -> 1 */
    ymu_ireg_write(YMU_IMD_PWR_ANALOG,
                   YMU_PLLPD | YMU_AP4R | YMU_AP4L | YMU_AP3 | YMU_AP2 | YMU_AP1);
    ymu_ireg_write(YMU_IMD_PWR_DIGITAL, YMU_DP3 | YMU_DP2 | YMU_DP1 | YMU_DP0);
}

static ymu_status_t verify_panpot(uint8_t channel)
{
    uint8_t value;
    ymu_status_t result = ymu_ctl_read(YMU_CH_PANPOT(channel), &value);
    if (result != YMU_OK) { return result; }
    return value == 0x3Cu ? YMU_OK : YMU_ERR_VERIFY;
}

ymu_status_t ymu_init(uint32_t fs_hz)
{
    uint8_t i;
    if (fs_hz < 8000u || fs_hz > YMU765_OPL2_RATE_HZ) { return YMU_ERR_PARAM; }
    /* 14.31 MHz yields 48015.32 Hz with 13/67, and 49687.50 Hz with 12/64. */
    const uint8_t pll1 = fs_hz == YMU765_OPL2_RATE_HZ ? 12u : 13u;
    const uint32_t divider = 1536u * pll1;
    const uint64_t multiplier = ((uint64_t)fs_hz * divider + YMU765_CLKI_HZ / 2u) / YMU765_CLKI_HZ;
    if (multiplier == 0 || multiplier > UINT8_MAX) { return YMU_ERR_PARAM; }
    const uint8_t pll2 = (uint8_t)multiplier;
    ymu_status_t result = YMU_ERR_VERIFY;

    ymu_hw_reset();
    ymu_ireg_write(YMU_IMD_BASIC_SETTING, 0u);
    ymu_ireg_write(YMU_IMD_HPVOL_L, 0x05u);
    uint8_t volume_first = ymu_ireg_read(YMU_IMD_HPVOL_L);
    ymu_ireg_write(YMU_IMD_HPVOL_L, 0x11u);
    uint8_t volume_second = ymu_ireg_read(YMU_IMD_HPVOL_L);
    ymu_ireg_write(YMU_IMD_HPVOL_L, 0u);
    if (volume_first != 0x05u || volume_second != 0x11u) { return result; }

    for (i = 7u; i <= 15u; i++) { ymu_ireg_write(i, 0u); }
    ymu_ireg_write(63u, 0u);

    /* PLL 在 bank 0，先明确选 bank 再写寄存器。 */
    ymu_ireg_write(YMU_IMD_BASIC_SETTING, 0u);
    ymu_ireg_write(YMU_IMD_PLL_SETTING1, pll1);
    ymu_ireg_write(YMU_IMD_PLL_SETTING2, pll2);
    ymu_delay_ms(5u);

    ymu_ireg_write(YMU_IMD_BASIC_SETTING, 0u);
    ymu_ireg_write(YMU_IMD_PWR_DIGITAL, 0x0Eu);
    ymu_delay_ms(2u);
    ymu_ireg_write(YMU_IMD_PWR_ANALOG, 0x3Eu);
    ymu_delay_ms(10u);
    ymu_ireg_write(YMU_IMD_PWR_DIGITAL, 0x0Cu);
    ymu_ireg_write(YMU_IMD_PWR_DIGITAL, 0x08u);

    /* FIFO 空只代表可以发包。两个声像默认值读回正确才判定初始化成功。 */
    for (i = 0u; i < 3u; i++) {
        ymu_ireg_write(YMU_IMD_BASIC_SETTING, YMU_BS_RST);
        ymu_delay_us(1u);
        ymu_ireg_write(YMU_IMD_BASIC_SETTING, 0u);
        ymu_delay_ms(3u);

        result = verify_panpot(0u);
        if (result == YMU_OK) { result = verify_panpot(15u); }
        if (result == YMU_OK) { break; }
    }
    if (result != YMU_OK) { return result; }
    if (ymu_ireg_read(YMU_IMD_PLL_SETTING1) != pll1 ||
        ymu_ireg_read(YMU_IMD_PLL_SETTING2) != pll2) { return YMU_ERR_VERIFY; }
    g_fs = (uint32_t)(((uint64_t)YMU765_CLKI_HZ * pll2 + divider / 2u) / divider);

    ymu_delay_us(42u);
    ymu_ireg_write(YMU_IMD_PWR_DIGITAL, 0u);
    ymu_ireg_write(YMU_IMD_PWR_ANALOG, 0x06u);
    ymu_ireg_write(YMU_IMD_PWR_ANALOG, 0x04u);
    ymu_delay_us(10u);
    ymu_ireg_write(YMU_IMD_PWR_ANALOG, 0u);

    ymu_ireg_write(YMU_IMD_BASIC_SETTING, 0x28u);
    ymu_ireg_write(YMU_IMD_BASIC_SETTING, 0u);
    ymu_ireg_write(YMU_IMD_EQVOL, 31u);
    ymu_set_volume(31u, 31u);
    ymu_ireg_write(YMU_IMD_MASTER_VOL_L, 0xF1u);
    ymu_ireg_write(YMU_IMD_MASTER_VOL_R, 0xF1u);
    ymu_ireg_write(YMU_IMD_FM_VOL, YMU765_FM_GAIN);
    ymu_ireg_write(YMU_IMD_STM_VOL, 0x78u);

    /* 保留延时音序器和 PCM API 原有的默认模式。 */
    ymu_ireg_write(YMU_IMD_SEQ_CNT_H, 0u);
    ymu_ireg_write(YMU_IMD_SEQ_CNT_M, (uint8_t)(10u << 2));
    ymu_ireg_write(YMU_IMD_SEQ_CNT_L, 1u);
    ymu_ireg_write(46u, 9u);
    ymu_ireg_write(47u, 16u);
    ymu_ireg_write(YMU_IMD_SYNTH_MODE, YMU_SYNTH_STREAM);
    ymu_ireg_write(YMU_IMD_STREAM_INT, 0x20u);

    uint32_t initial_errors = ymu_err_count;
    for (i = 0u; i < 16u; i++) {
        ymu_set_channel_volume(i, 0x7Cu);
        ymu_set_channel_panpot(i, 0x3Cu);
        ymu_set_channel_bend(i, YMU_BEND_UNITY);
    }

    return ymu_err_count == initial_errors ? YMU_OK : YMU_ERR_TIMEOUT;
}

/* =====================================================================
 * 5. 音量 / 通道
 * ===================================================================== */
void ymu_set_volume(uint8_t left, uint8_t right)
{
    if (left > 31u)  left = 31u;
    if (right > 31u) right = 31u;
    ymu_ireg_write(YMU_IMD_HPVOL_L, left);
    ymu_ireg_write(YMU_IMD_HPVOL_R, right);
    ymu_ireg_write(YMU_IMD_SPVOL, left);
}

void ymu_set_channel_volume(uint8_t ch, uint8_t vol)
{
    ymu_ctl_write(YMU_CH_VOLUME(ch), (uint8_t)(vol & 0x7C));
}

void ymu_set_channel_panpot(uint8_t ch, uint8_t pan)
{
    ymu_ctl_write(YMU_CH_PANPOT(ch), (uint8_t)(pan & 0x7C));
}

void ymu_set_channel_bend(uint8_t ch, uint16_t bend)
{
    uint8_t d[2];
    d[0] = (uint8_t)((bend >> 7) & 0x7F);
    d[1] = (uint8_t)(bend & 0x7F);
    ymu_ctl_write_n(YMU_CH_BEND(ch), d, 2);
}

/* =====================================================================
 * 6. 发声
 * ===================================================================== */
uint16_t ymu_note_to_pitch(uint8_t midi_note)
{
    /* fnum = f * 2^(20-block) / fs，A4 = 440 Hz。 */
    static const uint32_t rel[12] = {
        38968u, 41285u, 43740u, 46341u, 49097u, 52016u,
        55109u, 58386u, 61858u, 65536u, 69433u, 73562u
    };
    uint8_t key = midi_note > 114u ? 114u : midi_note;
    /* Keep seven fractional bits until the hardware block has been chosen. */
    const uint64_t numerator = ((uint64_t)440u * rel[key % 12u]) << (key / 12u + 6u);
    const uint32_t scaled = (uint32_t)((numerator + g_fs / 2u) / g_fs);
    unsigned block = 0;
    uint32_t fnum = (scaled + 64u) >> 7;
    while (block < 7u && fnum > 1023u) {
        ++block;
        fnum = (scaled + (64u << block)) >> (7u + block);
    }
    if (fnum == 0u) { fnum = 1u; }
    if (fnum > 1023u) { fnum = 1023u; }

    /* MA-5 高字节：BLOCK[5:3]，FNUM 高三位[2:0]。 */
    return (uint16_t)(((uint16_t)block << 10) | fnum);
}

uint16_t ymu_melody_voice(uint8_t program)
{
    return (uint16_t)((YMU_VOICE_ROM_NORMAL + (program & 0x7Fu) * 16u) >> 1);
}

uint16_t ymu_drum_voice(uint8_t key)
{
    if (key < 24u) { key = 24u; }
    if (key > 84u) { key = 84u; }
    return (uint16_t)((YMU_VOICE_ROM_DRUM + (key - 24u) * 16u) >> 1);
}

static void note_on(uint16_t base, uint8_t ch, uint16_t voice_id, uint16_t pitch, uint8_t vol)
{
    uint8_t data[6] = {
        (uint8_t)((voice_id >> 7) & 0x7Fu),
        (uint8_t)(voice_id & 0x7Fu),
        (uint8_t)(vol & 0x7Cu),
        (uint8_t)((pitch >> 7) & 0x7Fu),
        (uint8_t)(pitch & 0x7Fu),
        (uint8_t)(0x40u | (ch & 0x0Fu))
    };
    ymu_ctl_write(YMU_NOP_REG, 0u);
    ymu_ctl_write((uint16_t)(base + 5u), (uint8_t)(0x10u | (ch & 0x0Fu)));
    ymu_ctl_write(YMU_NOP_REG, 0u);
    ymu_ctl_write_n(base, data, sizeof data);
}

void ymu_note_on(uint8_t slot, uint8_t ch, uint16_t voice_id,
                 uint8_t midi_note, uint8_t vol)
{
    ymu_note_on_pitch(slot, ch, voice_id, ymu_note_to_pitch(midi_note), vol);
}

void ymu_note_on_pitch(uint8_t slot, uint8_t ch, uint16_t voice_id, uint16_t pitch, uint8_t vol)
{
    if (slot < 32u) { note_on(YMU_FM_VOICE(slot), ch, voice_id, pitch, vol); }
}

static uint16_t wt_pitch(uint16_t pitch)
{
    /* WT phase increment is proportional to (1024 + FNUM) * 2^BLOCK. */
    const uint32_t reference = (1024u + (pitch & 1023u)) << ((pitch >> 10u) & 7u);
    const uint32_t scaled = (uint32_t)(((uint64_t)reference * YMU765_SCORE_RATE_HZ + g_fs / 2u) / g_fs);
    unsigned block = 0;
    uint32_t significand = scaled;
    while (block < 7u && significand > 2047u) {
        ++block;
        significand = (scaled + (1u << (block - 1u))) >> block;
    }
    if (significand < 1024u) { significand = 1024u; }
    if (significand > 2047u) { significand = 2047u; }
    return (uint16_t)((block << 10u) | (significand - 1024u));
}

void ymu_wt_note_on(uint8_t slot, uint8_t ch, uint16_t voice_id, uint16_t pitch, uint8_t vol)
{
    if (slot < 32u) { note_on(YMU_WT_VOICE(slot + 32u), ch, voice_id, wt_pitch(pitch), vol); }
}

void ymu_wt_note_pitch(uint8_t slot, uint16_t pitch)
{
    if (slot >= 32u) { return; }
    const uint16_t calibrated = wt_pitch(pitch);
    const uint8_t data[] = {(uint8_t)(calibrated >> 7), (uint8_t)(calibrated & 0x7Fu)};
    ymu_ctl_write_n((uint16_t)(YMU_WT_VOICE(slot + 32u) + 3u), data, sizeof data);
}

void ymu_wt_note_off(uint8_t slot, uint8_t ch)
{
    if (slot < 32u) { ymu_ctl_write((uint16_t)(YMU_WT_VOICE(slot + 32u) + 5u), ch & 0x0Fu); }
}

void ymu_note_pitch(uint8_t slot, uint8_t ch, uint16_t pitch)
{
    uint8_t d[2];
    d[0] = (uint8_t)((pitch >> 7) & 0x7F);
    d[1] = (uint8_t)(pitch & 0x7F);
    (void)ch;
    ymu_ctl_write_n((uint16_t)(YMU_FM_VOICE(slot) + 3), d, 2);
}

void ymu_note_off(uint8_t slot, uint8_t ch)
{
    if (slot < 32u) { ymu_ctl_write((uint16_t)(YMU_FM_VOICE(slot) + 5u), ch & 0x0Fu); }
}

void ymu_all_notes_off(void)
{
    uint8_t s, ch;
    for (ch = 0; ch < 16u; ch++)
        for (s = 0; s < 32u; s++)
            ymu_note_off(s, ch);
}

/* =====================================================================
 * 7. PCM / WT 播放
 * ===================================================================== */
ymu_status_t ymu_pcm_upload(uint16_t addr, const int16_t *pcm, uint16_t nsamples)
{
    uint8_t  buf[48];                 /* Leave space for the RAM packet header in the 64-byte FIFO. */
    uint16_t i = 0, k;

    while (i < nsamples) {
        uint16_t n = (uint16_t)(nsamples - i);
        if (n > sizeof buf / 2u) n = sizeof buf / 2u;
        for (k = 0; k < n; k++) {
            int16_t s = pcm[i + k];
            buf[2 * k]     = (uint8_t)((uint16_t)s & 0xFFu);
            buf[2 * k + 1] = (uint8_t)(((uint16_t)s >> 8) & 0xFFu);
        }
        ymu_status_t result = send_ram_chunk((uint16_t)(addr + i * 2u), buf, (uint16_t)(n * 2u), true);
        if (result != YMU_OK) { return result; }
        if (!ymu_wait_fifo_empty(YMU_TIMEOUT_LOOPS)) { return YMU_ERR_TIMEOUT; }
        i = (uint16_t)(i + n);
    }
    return YMU_OK;
}

ymu_status_t ymu_pcm_write_descriptor(uint16_t addr, uint16_t start,
                                      uint16_t loop_end, uint8_t pan, bool pcm16)
{
    uint8_t d[13];

    d[0]  = (uint8_t)(((pan & 0x1Fu) << 3) | 0x02u);   /* PANPOT | STM=1 | PE=0 */
    d[1]  = pcm16 ? 0x01u : 0x03u;                     /* MODE: 16bit/8bit PCM */
    d[2]  = 0x00u;                                     /* SR/XOF/SUS */
    d[3]  = 0xF0u;                                     /* RR=0xF, DR=0 */
    d[4]  = 0xF0u;                                     /* AR=0xF, SL=0 */
    d[5]  = 0x00u;                                     /* TL */
    d[6]  = 0x00u;                                     /* DAM/EAM/DVB/EVB */
    d[7]  = (uint8_t)((start >> 8) & 0x7Fu);
    d[8]  = (uint8_t)(start & 0xFFu);
    d[9]  = 0x00u;
    d[10] = 0x00u;
    d[11] = (uint8_t)((loop_end >> 8) & 0x7Fu);
    d[12] = (uint8_t)(loop_end & 0xFFu);

    return ymu_ram_write(addr, d, 13);
}

void ymu_pcm_start(uint8_t ch, uint16_t desc_addr, uint8_t panpot,
                   uint16_t start_addr, uint16_t loop_end)
{
    (void)start_addr;
    (void)loop_end;
    ymu_pcm_start_pitch(ch, ch & 0x01u, desc_addr, panpot, 0x1400u);
}

void ymu_pcm_start_pitch(uint8_t stream, uint8_t channel, uint16_t desc_addr, uint8_t gain, uint16_t pitch)
{
    uint8_t d[2];
    const uint16_t reg = YMU_REG_STREAM_CH(stream & 0x01u);

    /* 0:1 = 描述块地址（低字节以 2 字节为单位） */
    d[0] = (uint8_t)((desc_addr >> 8) & 0x7F);
    d[1] = (uint8_t)((desc_addr >> 1) & 0x7F);
    ymu_ctl_write_n(reg, d, 2);

    ymu_ctl_write((uint16_t)(reg + 2), gain);

    /* 3,4 = 音高：0x28,0x00 = 1.0 倍速（与参考驱动一致） */
    d[0] = (uint8_t)((pitch >> 7) & 0x7Fu);
    d[1] = (uint8_t)(pitch & 0x7Fu);
    ymu_ctl_write_n((uint16_t)(reg + 3), d, 2);

    /* 5 = 控制：0x40|ch 启动 */
    ymu_ctl_write((uint16_t)(reg + 5), (uint8_t)(0x40u | (channel & 0x0Fu)));
}

void ymu_pcm_stop(uint8_t ch)
{
    ymu_pcm_stop_channel(ch, ch & 0x01u);
}

void ymu_pcm_stop_channel(uint8_t stream, uint8_t channel)
{
    const uint16_t reg = YMU_REG_STREAM_CH(stream & 0x01u);
    ymu_ctl_write((uint16_t)(reg + 5), channel & 0x0Fu);
}

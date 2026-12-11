/**
 * @file    ymu765.h
 * @brief   Yamaha YMU765 ("MA-5") audio / synthesizer LSI driver for STM32
 *
 * 硬件接口（与三星 SGH-D500 相同）：
 *   - 8 位并行总线: D0..D7, A0, /CS, /RD, /WR
 *   - A0 = 0 -> "接口寄存器" 命令/状态口
 *   - A0 = 1 -> "接口寄存器" 数据口
 *   - /IRQ 输出（开漏/推挽，低有效），/RST 输入
 *   - CLKI 外部时钟由 YMU765_CLKI_HZ 指定
 *   - 音频输出: HPOUT-L/R（耳机）与 SPOUT1/2（内部 580mW 功放，BTL）
 *
 * 协议要点（来自 Yamaha MA Sound MiddleWare 源码，与 D500 固件同源）：
 *   写寄存器 = 选中间寄存器 #2，然后送一个"包":
 *      [地址低7位] [地址高7位|0x80] [数据... 最后一个数据|0x80]
 *   地址/数据组都靠最高位 0x80 作为"本组结束"标志。
 *
 * @note   本驱动只依赖 ymu765_conf.h 里的 6 个总线宏，可移植到任意 MCU。
 */
#ifndef YMU765_H
#define YMU765_H

#include <stdint.h>
#include <stdbool.h>

#define YMU765_CLKI_HZ           14310000u
#define YMU765_SCORE_RATE_HZ       48000u
#define YMU765_OPL2_RATE_HZ        49716u  /* 3.579545 MHz / 72 */

#ifdef __cplusplus
extern "C" {
#endif

/* =====================================================================
 * 1. 中间寄存器（用 A0=0 口先选中，再用 A0=1 口读写）
 * ===================================================================== */
#define YMU_IMD_INT_FLAG1        0x00u  /* 中断标志 (1)                     */
#define YMU_IMD_DELAYED_WRITE    0x01u  /* 延时写（送音序器 FIFO, 512 字节）*/
#define YMU_IMD_INSTANT_WRITE    0x02u  /* 立即写（直接写控制寄存器/RAM）   */
#define YMU_IMD_INSTANT_READ     0x03u  /* 立即读                           */
#define YMU_IMD_BASIC_SETTING    0x04u  /* 基本设置（bit7 = 软复位）        */
#define YMU_IMD_PWR_DIGITAL      0x05u  /* 数字电源管理 DP0..DP3            */
#define YMU_IMD_PWR_ANALOG       0x06u  /* 模拟电源管理 PLLPD/AP0..AP4      */
#define YMU_IMD_EQVOL            0x07u  /* 均衡器音量                       */
#define YMU_IMD_HPVOL_L          0x08u  /* 耳机左音量                       */
#define YMU_IMD_HPVOL_R          0x09u  /* 耳机右音量                       */
#define YMU_IMD_SPVOL            0x0Au  /* 扬声器音量 + VSEL                */
#define YMU_IMD_INT_FLAG2        0x10u
#define YMU_IMD_INT_MASK1        0x11u
#define YMU_IMD_INT_MASK2        0x12u
#define YMU_IMD_STREAM_PG0       0x19u  /* 流播放位置读出                   */
#define YMU_IMD_STREAM_PG1       0x1Au
#define YMU_IMD_PLL_SETTING1     0x1Eu  /* PLL 分频 (ADJUST1)               */
#define YMU_IMD_PLL_SETTING2     0x1Fu  /* PLL 倍频 (ADJUST2)               */
#define YMU_IMD_SEQ_CNT_H        0x20u
#define YMU_IMD_SEQ_CNT_M        0x21u
#define YMU_IMD_SEQ_CNT_L        0x22u
#define YMU_IMD_MASTER_VOL_L     0x27u
#define YMU_IMD_MASTER_VOL_R     0x28u
#define YMU_IMD_FM_VOL           0x29u
#define YMU_IMD_WT_VOL           0x2Au
#define YMU_IMD_STM_VOL          0x2Bu
#define YMU_IMD_SYNTH_MODE       0x38u
#define YMU_SYNTH_FM16_WT        0x00u
#define YMU_SYNTH_FM32_WT        0x01u
#define YMU_SYNTH_STREAM         0x02u
#define YMU_IMD_STREAM_INT       0x39u
#define YMU_IMD_STREAM_INT2      0x3Au

/* 中间寄存器位定义 */
#define YMU_BS_RST               0x80u  /* 软复位                           */
#define YMU_DP0                  0x01u
#define YMU_DP1                  0x02u
#define YMU_DP2                  0x04u
#define YMU_DP3                  0x08u
#define YMU_PLLPD                0x80u
#define YMU_AP0                  0x01u
#define YMU_AP1                  0x02u
#define YMU_AP2                  0x04u
#define YMU_AP3                  0x08u
#define YMU_AP4L                 0x10u
#define YMU_AP4R                 0x20u

/* =====================================================================
 * 2. 状态字节（A0=0 口读）
 * ===================================================================== */
#define YMU_ST_IRQ               0x80u
#define YMU_ST_BUSY              0x80u
#define YMU_ST_VALID_R           0x40u  /* 立即读: 数据有效                 */
#define YMU_ST_FULL_DW           0x08u  /* 延时写 FIFO 满                   */
#define YMU_ST_FULL_W            0x04u  /* 立即写 FIFO 满                   */
#define YMU_ST_EMP_DW            0x02u  /* 延时写 FIFO 空                   */
#define YMU_ST_EMP_W             0x01u  /* 立即写 FIFO 空                   */

/* =====================================================================
 * 3. 控制寄存器地址（16 位空间）
 * ===================================================================== */
/* 声部 6 字节: [voice_H][voice_L][vol][pitch_H][pitch_L][ctrl]
 * ctrl: 0x40|ch 按下，0x00|ch 松开，0x10|ch 复位包络，0x20|ch 静音。 */
#define YMU_FM_VOICE(n)          ((uint16_t)((n) < 16u ? (n) * 6u : 272u + ((n) - 16u) * 6u))
#define YMU_WT_VOICE(n)          ((uint16_t)((n) < 48u ? 96u + ((n) - 32u) * 6u : 368u + ((n) - 48u) * 6u))
#define YMU_CH_VOLUME(ch)        ((uint16_t)(192u + (ch)))
#define YMU_CH_PANPOT(ch)        ((uint16_t)(208u + (ch)))
#define YMU_CH_SUSTAIN(ch)       ((uint16_t)(224u + (ch)))
#define YMU_CH_BEND(ch)          ((uint16_t)(240u + (ch) * 2u))
#define YMU_BEND_UNITY           0x0400u
/* 下列旧地址来自 MA-3 表，仅保留符号供原调用方迁移。 */
#define YMU_EXTWAVE_15           320u
#define YMU_EXTWAVE_23           322u
#define YMU_EXTWAVE_31           324u
#define YMU_LED_CTRL             326u
#define YMU_MOTOR_CTRL           327u   /* 振动马达 (MTR 引脚)              */
#define YMU_WT_PG(n)             ((uint16_t)(330 + (n)))
#define YMU_TIMER_MS             338u
#define YMU_TIMER_0_COUNT        339u
#define YMU_TIMER_0_TIME         340u
#define YMU_TIMER_0_CTRL         341u
#define YMU_SOFTINT_CTRL         345u
#define YMU_SOFTINT_RAM          346u
#define YMU_SEQUENCE             350u
#define YMU_INT_SETTING          354u
#define YMU_NOP_REG              478u   /* MA-5 NOP_2 */

/* MA-5 的 WT/PCM "流通道"（参考实机 MA-5 驱动使用 25/26 号 WT 声部）
 * 每通道 6 字节: [desc_addr_H][desc_addr_L>>1][pan][pitch_H][pitch_L][ctrl]
 */
#define YMU_REG_STREAM_CH(n)     ((uint16_t)(422 + (n) * 6))

/* 内部存储器 */
#define YMU_ROM_BASE             0x0000u
#define YMU_RAM_BASE             0x4000u   /* MA-3: 8KB ; MA-5 更大         */
#define YMU_RAM_END              0x7FFFu
#define YMU_VOICE_ROM_NORMAL     0x0800u   /* GM 旋律音色 ROM 起始          */
#define YMU_VOICE_ROM_DRUM       0x1000u   /* 鼓音色 ROM 起始               */

/* =====================================================================
 * 4. 驱动 API
 * ===================================================================== */
typedef enum {
    YMU_OK = 0,
    YMU_ERR_TIMEOUT,
    YMU_ERR_PARAM,
    YMU_ERR_VERIFY
} ymu_status_t;

/* 初始化 ------------------------------------------------------------- */
/** 配置 MCU 侧总线。FSMC 模式可选配置 F407 的 NE1 时序。 */
void         ymu_board_init(void);

/** 硬件复位、上电、PLL 和两路通道声像读回校验，通过后配置音量和音序器。
 *  @param fs_hz 目标采样率。实际值由晶振和整数 PLL 参数决定。 */
ymu_status_t ymu_init(uint32_t fs_hz);
uint32_t     ymu_sample_rate_hz(void);

/** 只做硬件复位并等待时钟稳定，不做寄存器初始化。 */
void         ymu_hw_reset(void);

/** 掉电（进 DP0/AP0 全关状态，功耗 ~0.5uA）。 */
void         ymu_power_down(void);

/* 底层访问 ----------------------------------------------------------- */
uint8_t      ymu_read_status(void);
bool         ymu_wait_fifo_empty(uint32_t timeout_loops);
extern uint32_t ymu_err_count;      /* FIFO / 读数据有效位超时计数 */

/** 中间寄存器访问：A0=0 送编号，A0=1 读写数据，最后释放命令口。 */
void         ymu_ireg_write(uint8_t id, uint8_t data);
uint8_t      ymu_ireg_read(uint8_t id);

/** 写一个控制寄存器（带 1~n 字节数据的包）。 */
void         ymu_ctl_write(uint16_t reg, uint8_t data);
void         ymu_ctl_write_n(uint16_t reg, const uint8_t *data, uint8_t n);
/** 读一个控制寄存器（用立即读通道，速度慢，主要做自检）。 */
ymu_status_t ymu_ctl_read(uint16_t reg, uint8_t *out);

/** 写内部 RAM（下载 PCM / WT 波形 / 音色描述块），自动按 64 字节分块。 */
ymu_status_t ymu_ram_write(uint16_t addr, const uint8_t *buf, uint16_t len);
ymu_status_t ymu_ram_read(uint16_t addr, uint8_t *buf, uint16_t len);

/** 把一串"音序器流"字节送进延时写 FIFO（512 字节），用于播放 SMAF 序列。 */
ymu_status_t ymu_seq_send(const uint8_t *stream, uint16_t len);

/* 音量 / 通道 -------------------------------------------------------- */
/** 设置耳机与扬声器音量，v = 0(静音) .. 31(最大)，左/右可分开。 */
void         ymu_set_volume(uint8_t left, uint8_t right);
/** 通道音量，0..127（硬件只用 bit2..6，即 0x7C 掩码）。 */
void         ymu_set_channel_volume(uint8_t ch, uint8_t vol);
/** 通道声像，0x00 最左，0x3C/0x40 居中，0x7C 最右。 */
void         ymu_set_channel_panpot(uint8_t ch, uint8_t pan);
/** 以两个 7 位字段写入 MA-5 弯音倍率，YMU_BEND_UNITY = 1.0 倍。 */
void         ymu_set_channel_bend(uint8_t ch, uint16_t bend);

/* 发声 --------------------------------------------------------------- */
/** 由 MIDI 音符号取 MA 的 block/fnum 音高值（14 位，bit10..12=block）。 */
uint16_t     ymu_note_to_pitch(uint8_t midi_note);
/** MIDI program / drum note -> 声部包使用的 ROM 字地址。 */
uint16_t     ymu_melody_voice(uint8_t program);
uint16_t     ymu_drum_voice(uint8_t key);

/** 按下一个音符。
 *  @param slot     声部槽 0..31（0..15 主区, 16..31 扩展区）
 *  @param ch       通道 0..15（决定通道音量/声像/弯音归属）
 *  @param voice_id 声部包使用的字地址，GM 旋律音色用 ymu_melody_voice(program)
 *  @param midi_note 0..127
 *  @param vol      0..127 */
void         ymu_note_on(uint8_t slot, uint8_t ch, uint16_t voice_id,
                         uint8_t midi_note, uint8_t vol);
/** FM 音符，直接提供 MA-5 BLOCK/FNUM 字段。 */
void         ymu_note_on_pitch(uint8_t slot, uint8_t ch, uint16_t voice_id,
                               uint16_t pitch, uint8_t vol);
/** WT 音符，slot 为 WT 槽 0..31，pitch 为 48 kHz 基准下编码的波表速率。 */
void         ymu_wt_note_on(uint8_t slot, uint8_t ch, uint16_t voice_id,
                           uint16_t pitch, uint8_t vol);
void         ymu_wt_note_off(uint8_t slot, uint8_t ch);
void         ymu_wt_note_pitch(uint8_t slot, uint16_t pitch);
/** 改变已按下音符的音高（不重新触发包络）。 */
void         ymu_note_pitch(uint8_t slot, uint8_t ch, uint16_t pitch);
/** 松开音符。 */
void         ymu_note_off(uint8_t slot, uint8_t ch);
/** 全部音符关闭（向所有槽发送 key-off）。 */
void         ymu_all_notes_off(void);

/* PCM / WT 波形播放 --------------------------------------------------- */
/** 把 16 位有符号 PCM 写进内部 RAM（addr 为字节地址，自动转成小端字节流）。 */
ymu_status_t ymu_pcm_upload(uint16_t addr, const int16_t *pcm, uint16_t nsamples);
/** 写一个 13 字节的 WT/PCM 声部描述块到 RAM。
 *  @param addr     描述块地址（参考驱动用 0x5C00 左 / 0x5800 右）
 *  @param start    采样数据起始地址（如 0x4000）
 *  @param loop_end 循环结束（以 16 位样点为单位，如 0x0400 = 1024 点）
 *  @param pan      0x00 左 .. 0x1F 右（5 位）
 *  @param pcm16    true = 16 位 PCM，false = 8 位 */
ymu_status_t ymu_pcm_write_descriptor(uint16_t addr, uint16_t start,
                                      uint16_t loop_end, uint8_t pan, bool pcm16);
/** 启动 PCM 流通道：ch=0/1，desc_addr 为描述块地址。 */
void         ymu_pcm_start(uint8_t ch, uint16_t desc_addr, uint8_t panpot,
                           uint16_t start_addr, uint16_t loop_end);
/** 启动 PCM 流通道，pitch=0x1400 为原速，0x1000 为半速。 */
void         ymu_pcm_start_pitch(uint8_t stream, uint8_t channel, uint16_t desc_addr,
                                 uint8_t gain, uint16_t pitch);
void         ymu_pcm_stop_channel(uint8_t stream, uint8_t channel);
void         ymu_pcm_stop(uint8_t ch);

/** 全片上电/掉电时用的小延时（毫秒）。可在 conf 里重定义为 HAL_Delay。 */
void         ymu_delay_ms(uint32_t ms);
void         ymu_delay_us(uint32_t us);

/** 示例入口，由已完成 HAL、系统时钟和板级外设配置的 main 调用。 */
void         ymu765_demo(void);

#ifdef __cplusplus
}
#endif

#endif /* YMU765_H */

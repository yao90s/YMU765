# Yamaha YMU765 (MA-5) Unofficial Programming Manual

[简体中文](YMU765_非官方编程手册.md) · English · [English PDF](../output/pdf/YMU765_Programming_Manual_EN.pdf)

**Version 0.1 · 2026-12-11**

**Attribution** [yao90s](https://github.com/yao90s) · [Documentation license CC BY 4.0](LICENSE.md)

This manual is for developers writing MCU drivers, porting players, or debugging the bus with a logic analyzer. The current target is ART-Pi2. STM32F407 results document earlier experiments. References to local archives point to test materials or build artifacts kept outside this repository.

The manual draws on Yamaha chip documentation, Samsung SGH-D500 schematics, reference drivers, captures from Yamaha tools, and tests on STM32 hardware. Yamaha rates the MA-5 for up to 32 FM and 32 wavetable voices at once. The available slots depend on the synthesis mode. Use the register sequences documented here and preserve the values of unlisted addresses and bits. [Yamaha MA-5 product introduction](https://www.yamaha.com/en/ir/library/presentations/pdf/2003/pres-030512e.pdf#page=37) · [YMU765 datasheet index](https://lb-pub.se.aws.datasheetarchive.com/?q=ymu765)

- [1 Wiring and timing](#1-wiring-and-timing)
- [2 Bus transactions and byte packets](#2-bus-transactions-and-byte-packets)
- [3 Initialization and clocking](#3-initialization-and-clocking)
- [4 Register reference](#4-register-reference)
- [5 FM and ordinary wavetable playback](#5-fm-and-ordinary-wavetable-playback)
- [6 PCM streaming and ring buffers](#6-pcm-streaming-and-ring-buffers)
- [7 Hardware sequencer, AL, and HV](#7-hardware-sequencer-al-and-hv)
- [8 OPL, OPN, and OPNA translation](#8-opl-opn-and-opna-translation)
- [9 Board bring-up and troubleshooting](#9-board-bring-up-and-troubleshooting)

## 1 Wiring and timing

The YMU765 uses an 8-bit asynchronous parallel bus. The host selects and accesses intermediate registers through two ports. The intermediate registers also provide access to control registers and on-chip memory.

```text
Host bus: D0-D7, A0, /CS, /WR, /RD
  A0=0  Command port (write) / status port (read)
  A0=1  Data port
          -> Intermediate registers
             - Power, PLL, volume, status, and mode
             - Instant-write FIFO (64 bytes) / instant read
               -> Control registers, ROM, and RAM
             - Delayed-write FIFO (512 bytes) -> Hardware sequencer
```

Pin numbers follow the QFN top view and pin table on pages 2-3 of the Yamaha documentation. When reusing a salvaged board, verify the ground pad and signals against the board and its schematic.

| Signal | Chip pin | Connection |
| --- | --- | --- |
| `D0-D7` | 27-20 | Bidirectional. Release the host data lines before reading. |
| `/WR`, `/CS`, `A0`, `/RD` | 28, 29, 30, 31 | Host outputs. The three strobe or select signals are active low. |
| `/RST`, `/IRQ` | 4, 3 | Active-low reset input and interrupt output. `/IRQ` can be left disconnected when polling. |
| `CLKI`, `PLLC` | 1, 6 | Board CMOS clock. The reference PLLC circuit uses 1 nF in series with 3.3 kΩ to VSS. |
| `VDD`, `IOVDD`, `VSS` | 7, 32, 8 | `VDD` is 2.65-3.30 V. `IOVDD` ranges from 1.65 V to `VDD`. Match the host logic levels. |
| `VREF`, `SPVDD`, `SPVSS` | 9, 15, 16 | Decouple VREF as in the reference circuit. Maintain `VDD ≤ SPVDD ≤ 4.50 V`. |
| `HPOUT-L/MONO`, `HPOUT-R` | 10, 11 | For the first audio check, connect each output through a 100 nF capacitor to a high-impedance input. Share the board ground. |
| `EQ1-EQ3` | 12-14 | Connect the speaker equalization network as in the reference circuit. |
| `SPOUT1`, `SPOUT2` | 17, 18 | Mono bridge-tied speaker output. Connect the speaker across both pins and leave both pins floating relative to ground. |
| `LED`, `MTR`, `N.C.` | 2, 19, 5 | External LED and motor control outputs are untested in this project. Leave pin 5 disconnected. |

Hold `/RST` low during power-up. When powering the rails separately, bring up VDD first and IOVDD within 3 ms. Yamaha specifies a minimum reset pulse of 100 µs. Both board drivers hold reset low for 5 ms and wait another 2 ms after release.

| Parameter | `VDD=IOVDD=2.65-3.30 V`, 50 pF load |
| --- | ---: |
| Write address setup and chip select setup | At least 50 ns each |
| `/WR` low pulse width | At least 50 ns |
| Write data setup | At least 30 ns |
| Read data valid after `/RD`, `/CS`, or `A0` | At most 70 ns each |
| High impedance after `/RD` is released | At most 30 ns |

For GPIO writes, set `A0`, the data, and the data direction first. Assert `/CS`, wait for setup, then assert `/WR`. For reads, switch the data lines to inputs before selecting the port and wait for the data to settle. Verify timing at the pins with a logic analyzer. Page 12 of the datasheet gives separate timings for IOVDD from 1.65 V to below 2.65 V.

| Platform | Host connections used in testing |
| --- | --- |
| STM32F407 | 8-bit FSMC NE1. YMU765 `A0` goes to PD11/A16 and `/RST` to PB11. The command port is `0x60000000` and the data port is `0x60010000`. See [F407 wiring and timing](D500_YMU765_逆向分析报告.md#71-早期-stm32f407-接线与时钟) for the 150 MHz HCLK configuration. |
| ART-Pi2 Base A V1.0 | `PE0-PE7` connect to `D0-D7`. `PF5-PF8` connect to `A0`, `/CS`, `/WR`, and `/RD`, respectively. `PF12` connects to `/RST`. See [ART-Pi2 wiring](../YMU765_ART_PI2/README.md#接线) for header pin numbers. |

## 2 Bus transactions and byte packets

All bytes below are hexadecimal. `W0` and `W1` write one byte with `A0=0` and `A0=1` respectively. `R0` and `R1` read from the corresponding ports. The driver writes `80` to the command port to end an access. Keep each transaction serialized from register selection to the end of the packet. Under an RTOS, give the player exclusive bus ownership or lock the entire transaction.

### 2.1 Intermediate registers and status byte

| Operation | Bus sequence |
| --- | --- |
| Write `08=05` | `W0 08 → W1 05 → W0 80`. The driver allows 1 µs after the data write. |
| Read register `08` | `W0 08 → R1 → W0 80` |
| Read global status | `R0`. No register selection is needed. |

| Status bit | Mask | Meaning |
| ---: | --- | --- |
| 0 | `01` | Instant-write FIFO empty. Wait for this bit before requesting an instant read or sending the next write packet. |
| 1 | `02` | Delayed-write FIFO empty. |
| 2 | `04` | Instant-write FIFO full. |
| 3 | `08` | Delayed-write FIFO full. |
| 6 | `40` | Valid data in the instant-read buffer. |
| 7 | `80` | Interrupt pending. |

Treat `FF` as a bus fault. The instant-write FIFO empty flag indicates that a packet can be attempted. Confirm communication by comparing the actual readback with the expected values.

### 2.2 Writing control registers

Select instant write with `W0 02` and wait for status bit 0. Send the control address in two groups with the low seven bits first. Set bit 7 on the last byte of the address group and on the last byte of the data group. Each data byte carries seven payload bits.

```text
W1 [addr & 7F] [((addr >> 7) & 7F) | 80] [d0] ... [d_last | 80]
W0 80
```

To set the pan of mixer channel 0 at `0x00D0` (208) to `0x3C`, send `50 81 BC` to the data port. One packet can write consecutive fields starting at the given address. Count both header and payload against the 64-byte FIFO limit and keep transfers within the tested short-packet sizes.

### 2.3 Instant reads from control registers and RAM

Wait for the instant-write FIFO to empty, then send `W0 03`. Send the address in seven-bit groups, low group first, with bit 7 set in the last group. The driver uses one group for control addresses below `0x80`, two for higher control addresses, and three for RAM addresses starting at `0x4000`. Send `W1 80` to select read buffer 0. Wait for status bit 6, then issue `W0 41 → R1 → W0 80`.

```text
Read control address 0x00D0   W0 03   W1 50 81 80
Read RAM byte address 0x4000  W0 03   W1 00 00 81 80
```

Use a finite polling timeout. If the read buffer never becomes valid, end the transaction and return an error. `ymu_ram_read()` uses this protocol one byte at a time. It is useful for checking descriptors, patches, and test samples.

### 2.4 Writing on-chip RAM

Send `W0 02` and wait for the instant-write FIFO to empty. Send the RAM address in three groups, followed by the length group and exactly that many raw bytes. The data bytes retain all eight bits, including values such as `80`, `F0`, and `FF`. Finish with `W0 80`.

```text
Write 13 bytes to 0x4000
W0 02 -> wait for FIFO empty -> W1 00 00 81 8D
      -> W1 [13 raw data bytes] -> W0 80
```

General RAM uploads use 32 payload bytes per packet. ART-Pi2's `ymu_pcm_upload()` uses up to 48 and waits for FIFO empty after each packet. The STM32 project allocates RAM within **`0x4000-0x5FFF` (8 KiB)**. The legacy header's `YMU_RAM_END=0x7FFF` does not establish RAM capacity. Allocate FM patches, wavetable descriptors, samples, and ring buffers together within the verified window, and check each range for overlaps. For a patch or descriptor pointer in a voice packet, use the **word address**, computed by shifting its even RAM byte address right by one.

## 3 Initialization and clocking

New ports can reuse `ymu_init()`. This sequence is common to both boards. All numbers in the operation column are intermediate register IDs unless explicitly identified as control addresses.

| Step | Operation | Delay or check |
| ---: | --- | --- |
| 1 | Configure the bus, perform a hardware reset, and write `04 ← 00` to select bank 0. | Hold `/RST` low for 5 ms. Wait 2 ms after releasing it. |
| 2 | Write `05` and `11` to register `08` in turn and read each back. Restore `00` and clear `07-0F` and `3F`. | Both values must match. |
| 3 | Write `1E` and `1F` in bank 0 for PLL1 and PLL2. | Wait 5 ms. |
| 4 | Write `05 ← 0E`, `06 ← 3E`, then `05 ← 0C → 08`. | Wait 2 ms after `0E` and 10 ms after `3E`. |
| 5 | Write `04 ← 80`. After at least 1 µs, write `04 ← 00`. | Wait 3 ms. Control addresses `0x00D0` and `0x00DF` should both read `3C`. Retry the soft reset as needed, up to three attempts. Read back and compare both PLL bytes. |
| 6 | After verification, wait 42 µs. Write `05 ← 00`, `06 ← 06 → 04 → 00`, and `04 ← 28 → 00`. | Allow 10 µs between the last two analog-power writes. |
| 7 | Set the analog outputs, master volume, FM/WT/stream gains, synthesis mode, and mixer channels. | Before the first test note, lower the output level from the default set by `ymu_init()`. |

```text
Fs = CLKI * PLL2 / (1536 * PLL1)
```

| Configuration | CLKI | PLL1 / PLL2 (hex) | Fs at nominal CLKI |
| --- | ---: | --- | ---: |
| STM32F407, 48 kHz | 12.288 MHz | `0C / 48` | 48,000.00 Hz |
| ART-Pi2 MIDI, MMF, and digital audio | 14.31 MHz | `0D / 43` | 48,015.32 Hz |
| ART-Pi2 VGM | 14.31 MHz | `0C / 40` | 49,687.50 Hz |

Compute FM pitch, WT playback rate, and buffer refill timing from the actual CLKI and the verified PLL values. The ART-Pi2 driver exposes `ymu_sample_rate_hz()` for this calculation. Yamaha specifies a CMOS CLKI range of 1.5-20 MHz. The D500 schematic shows 26 MHz, and its PLL settings remain unconfirmed. [ART-Pi2 clock calibration](../YMU765_ART_PI2/README.md#1431-mhz-时钟校准) · [D500 schematic, sheet 7](https://www.lost-manuals.com/pdf/samsung--sgh-d500--service--ID1094.pdf#page=34)

The old F407 driver used the requested sample rate for its software conversions. Integer PLL divisors can put the nominal hardware rate slightly off target. For example, the `0C / 42` settings used for a 44,100 Hz request yield 44,000 Hz at the nominal clock. Track the hardware sample rate and the input file's sample rate separately when porting.

## 4 Register reference

Use intermediate register IDs with `ymu_ireg_*()` and control register addresses with `ymu_ctl_*()`. The two namespaces are independent. `ch` is mixer channel `0-15`. `s` is voice slot `0-31` within either the FM or WT engine.

### 4.1 Intermediate registers

| ID | Name | Known use and values |
| --- | --- | --- |
| `00`, `10-12` | `INT_FLAG1/2`, `INT_MASK1/2` | Interrupt flags and masks. The current player polls on its critical paths. |
| `01`, `02`, `03` | `DELAYED_WRITE`, `INSTANT_WRITE`, `INSTANT_READ` | Delayed write, instant write, and instant read. |
| `04` | `BASIC_SETTING` | `00` selects bank 0. `80 → 00` performs a soft reset. |
| `05`, `06` | `PWR_DIGITAL`, `PWR_ANALOG` | Digital and analog power. Follow the initialization sequence. |
| `07-0A` | `EQVOL`, `HPVOL_L/R`, `SPVOL` | Analog volume. The driver uses `0-31`. For the SPVOL VSEL field, see the datasheet. |
| `19`, `1A` | `STREAM_PG0/1` | Current stream position. See Section 6 for PCM16. |
| `1E`, `1F` | `PLL1/2` | Set in bank 0 and verify by readback. |
| `20-22` | `SEQ_CNT_H/M/L` | Sequencer counter settings in the reference driver. |
| `27`, `28` | `MASTER_VOL_L/R` | Left and right master volume. `F1` is used in the driver's initialization example. |
| `29-2B` | `FM_VOL`, `WT_VOL`, `STM_VOL` | FM, ordinary WT, and stream gains. `78` has been used in tests. |
| `36` | HV control | In captures, `01` starts HV and `00` stops it. |
| `38` | `SYNTH_MODE` | The driver uses `00` for FM16 + ordinary WT, `01` for FM32 + ordinary WT, and `02` for streaming. The HV test switches from `02` to `06`. |
| `39`, `3A` | `STREAM_INT/INT2` | Stream configuration. The project uses `39=20` for PCM16 streaming. |

### 4.2 Control registers

| Base address | Object | Use |
| --- | --- | --- |
| `0x000 + 6*s`, `s=0-15` | Primary FM slots | Six bytes per slot. |
| `0x110 + 6*(s-16)`, `s=16-31` | Extended FM slots | Requires a mode that enables the extended slots. |
| `0x060 + 6*s`, `s=0-15` | Primary WT slots | Six bytes per slot. |
| `0x170 + 6*(s-16)`, `s=16-31` | Extended WT slots | `YMU_WT_VOICE()` uses the combined index `s+32`. Pass `s=0-31` to `ymu_wt_note_on()`. |
| `0x0C0 + ch` | Channel volume | Mask `0x7C`. |
| `0x0D0 + ch` | Channel pan | `00` is hard left, `3C` center, and `7C` hard right. |
| `0x0E0 + ch` | Channel sustain | Reference mapping. The full bit layout is unverified. |
| `0x0F0 + 2*ch` | Channel pitch bend | High seven bits first. `0x0400` is unity. |
| `0x1A6`, `0x1AC` | Stream voices 0 and 1 | Overlap ordinary WT slots 25 and 26. Reserve the addresses for streaming while streams are active. |
| `0x1DE` | `NOP_2` | Separates writes during key-on. |
| `0x1F4`, `0x1FC` | HV parameters | Initial syllable parameters and updates within the utterance were captured and retested. |
| `0x219` | AL parameters | Filter envelope settings were captured and retested. |

## 5 FM and ordinary wavetable playback

### 5.1 Key-on, key-off, and pitch

FM and ordinary WT share the same six-byte slot format. The slot determines the engine and hardware address. The mixer channel sets volume, pan, and pitch bend. Several slots can share one mixer channel.

| Offset | Contents |
| --- | --- |
| `+0/+1` | Patch word address, high seven bits then low seven bits. The ROM piano is at word address `0x0400`, corresponding to byte address `0x0800`. |
| `+2` | Voice volume, `vol & 0x7C`. |
| `+3/+4` | Pitch, high seven bits then low seven bits. |
| `+5` | `0x40 \| ch` for key-on, `ch` for release, `0x10 \| ch` for envelope reset. Set bit 7 on the final byte of the bus packet. |

The driver writes `NOP_2`, writes `+5` to reset the envelope, writes `NOP_2` again, then writes all six bytes to start the note. To change pitch while a note is held, update `+3/+4` to preserve the envelope. Compute FM pitch using the actual sample rate.

```text
f     = 440 * 2^((MIDI note number - 69) / 12)
FNUM ~= f * 2^(20 - BLOCK) / Fs
pitch = (BLOCK << 10) | FNUM
```

`BLOCK` ranges from `0-7` and `FNUM` is ten bits. If the rounded `FNUM` exceeds ten bits, increase `BLOCK` and recalculate. Split the packed pitch into two seven-bit groups for transfer. At 48,000 Hz, C4 is `0x0ECA`, A4 is `0x1258`, and C5 is `0x12CA`. C4 is useful for detecting swapped `BLOCK` and upper `FNUM` bits.

The following packets play a piano C4 at 48,000 Hz. For each row, send `W0 02` and wait for FIFO empty, then send the listed bytes and finish with `W0 80`.

| Operation | Data port bytes |
| --- | --- |
| `NOP_2` | `5E 83 80` |
| Reset slot 0 envelope | `05 80 90` |
| `NOP_2` | `5E 83 80` |
| Key on slot 0, channel 0, volume 100 | `00 80 08 00 64 1D 4A C0` |
| Release slot 0, channel 0 | `05 80 80` |

### 5.2 Minimal FM example

Run after the MCU clock and board peripherals are configured. Run each C example independently while the player is idle. Initialization resets all active voices and the chip configuration.

```c
#include "ymu765.h"

ymu_status_t ma5_check_fm(void)
{
    ymu_board_init();
    ymu_status_t rc = ymu_init(48000u);
    if (rc != YMU_OK) { return rc; }
    const uint32_t errors_before = ymu_err_count;

    ymu_set_volume(10u, 10u);
    ymu_ireg_write(YMU_IMD_SYNTH_MODE, YMU_SYNTH_FM16_WT);
    ymu_set_channel_volume(0u, 0x7Cu);
    ymu_set_channel_panpot(0u, 0x3Cu);
    ymu_set_channel_bend(0u, YMU_BEND_UNITY);
    ymu_note_on(0u, 0u, ymu_melody_voice(0u), 60u, 100u);
    ymu_delay_ms(300u);
    ymu_note_off(0u, 0u);
    return ymu_wait_fifo_empty(4000u) && ymu_err_count == errors_before
           ? YMU_OK : YMU_ERR_TIMEOUT;
}
```

Most voice-write APIs return `void`. This example uses `ymu_err_count` to detect communication timeouts. Check the patch and audio output by reading back the data and listening to the result.

### 5.3 Custom FM patches and ordinary WT

- `win.mmf` uses 30-byte Yamaha VM35 patches. The tested loader writes the original patch bytes at 32-byte-aligned addresses starting at `0x4000` and verifies them by readback. Pass `ram_addr >> 1` to `ymu_note_on()`. Patch arrays are in the local archive. [ART-Pi2 MMF parser](../YMU765_ART_PI2/applications/music_mmf.c)
- OPN translation also uploads 30-byte four-operator patches. The hardware latches the patch at key-on. During a held note, slot volume and pitch can be changed directly. For envelope, algorithm, and patch changes, decide when to retrigger by listening to the result. [Patch update code](../YMU765_ART_PI2/applications/opnma5.c)
- Ordinary WT can use ROM wavetables or RAM containing a custom descriptor and samples. Enable ordinary WT mode and set `WT_VOL`, then use `ymu_wt_note_on()` on the selected slot. The phase increment is proportional to `(1024 + FNUM) * 2^BLOCK`. The ART-Pi2 WT API accepts `pitch` referenced to 48 kHz and compensates for the actual Fs. Use `ymu_wt_note_off()` to release the slot.
- Check analog output volume first, then left and right master volumes, the relevant `FM_VOL`, `WT_VOL`, or `STM_VOL`, mixer channel volume, voice volume, and the patch's internal TL. The current `ymu_all_notes_off()` implementation handles FM slots. Callers stop WT slots and PCM streams separately.

## 6 PCM streaming and ring buffers

The chip reads samples from its own RAM. Set `SYNTH_MODE=0x02` and configure `STM_VOL`, write the descriptor, prefill the PCM buffer, and then start the stream voice. PCM16 samples are signed and little-endian. Keep the descriptor's sample count separate from the byte addresses used on the RAM bus.

### 6.1 Descriptor and stream start

`ymu_pcm_write_descriptor()` produces the following 13-byte descriptor. The example uses a left-panned PCM16 stream starting at `0x4000` with a loop of 1,024 samples.

| Offset | Field | Example |
| --- | --- | --- |
| `00` | Five-bit pan shifted left three bits, plus stream flag `0x02` | `02`. Use `FA` for hard right. |
| `01` | Sample format | `01`. The current driver also defines `03` for PCM8. |
| `02` | SR / XOF / SUS | `00` |
| `03` | RR / DR | `F0` |
| `04` | AR / SL | `F0` |
| `05` | TL | `00` |
| `06` | Amplitude modulation and vibrato fields | `00` |
| `07-08` | Sample start byte address, high byte first | `40 00` |
| `09-0A` | Loop start | `00 00` |
| `0B-0C` | Loop end in PCM16 samples, high byte first | `04 00` |

For a descriptor at byte address `0x5C00`, use `0x1A6` as the base for stream 0. Write `5C 00` to `+0/+1`, which is word address `0x2E00` split into two seven-bit groups. Write `0x7C` to `+2` and `28 00` to `+3/+4` for normal speed (`pitch=0x1400`). Finally, write `0x40 | ch` to `+5`. These are register values. During transfer, set bit 7 in the final byte of each packet group. Use `pitch=0x1000` (`20 00`) for half speed. To stop, write the mixer channel `ch` to `+5`. Both the descriptor and mixer routing affect pan. ART-Pi2 stereo streaming pans the two mixer channels fully left and right.

### 6.2 Minimal PCM16 example

The example uploads a low-amplitude, 1,024-sample triangle wave containing 16 cycles. At normal speed the tone is about 750 Hz. The stream loops over the same RAM without refills and stops after 300 ms.

```c
#include "ymu765.h"

ymu_status_t ma5_check_pcm(void)
{
    enum { FRAMES = 1024, WAVE = 0x4000, DESC = 0x5C00 };
    static int16_t pcm[FRAMES];

    ymu_board_init();
    ymu_status_t rc = ymu_init(48000u);
    if (rc != YMU_OK) { return rc; }
    const uint32_t errors_before = ymu_err_count;

    ymu_set_volume(10u, 10u);
    ymu_ireg_write(YMU_IMD_SYNTH_MODE, YMU_SYNTH_STREAM);
    ymu_set_channel_volume(0u, 0x7Cu);
    ymu_set_channel_panpot(0u, 0x3Cu);
    for (unsigned i = 0; i < FRAMES; ++i) {
        int phase = (int)(i % 64u);
        int triangle = phase < 32 ? phase : 64 - phase;
        pcm[i] = (int16_t)((triangle - 16) * 128);
    }
    rc = ymu_pcm_upload(WAVE, pcm, FRAMES);
    if (rc != YMU_OK) { return rc; }
    rc = ymu_pcm_write_descriptor(DESC, WAVE, FRAMES, 15u, true);
    if (rc != YMU_OK) { return rc; }

    ymu_pcm_start(0u, DESC, 0x7Cu, WAVE, FRAMES);
    ymu_delay_ms(300u);
    ymu_pcm_stop(0u);
    return ymu_wait_fifo_empty(4000u) && ymu_err_count == errors_before
           ? YMU_OK : YMU_ERR_TIMEOUT;
}
```

### 6.3 Continuous playback

ART-Pi2 digital audio uses one 1,024-frame PCM16 buffer per side at RAM addresses `0x4000` and `0x4800`. The descriptors are at `0x5C00` and `0x5800`. Refill 256 frames at a time. Compute the sample position by multiplying `PG0/PG1 & 0x3F` by 16, then track wraparound using the ring length. At 48 kHz a full ring takes about 21.3 ms and 256 frames take about 5.3 ms. Sample the read pointers often enough to distinguish a full wrap from a stalled pointer.

Use the slower channel to decide whether a region is safe to overwrite. Use the faster channel to determine when it will catch up to the data already queued. Prefill before starting. Stop the streams and log an error on a stalled position, read timeout, or underrun. At end of file, pad with zeros and wait for the read pointer to reach the last valid sample. The MCU handles file decoding, low-pass resampling, and read-ahead. [Ring-buffer implementation](../YMU765_ART_PI2/applications/music_pcm.c)

## 7 Hardware sequencer, AL, and HV

| Feature | Observed behavior | Validation limits |
| --- | --- | --- |
| Hardware sequencer | Select `0x01` and place encoded chip events in the 512-byte delayed-write FIFO. The sequencer advances time and writes to control addresses. | `ymu_seq_send()` accepts a chip byte stream. Parse MMF patches and events first. Ordinary ART-Pi2 MMF playback is scheduled by the STM32. The AL experiment tested the hardware sequencer separately. |
| AL (Analog Lite) | With the same A4 note and FM patch, write 27 bytes to `0x0219` before key-on. The first byte is `0x50` and the last is `0x6A` plus the packet end bit. The off test clears it with `0x40`. | Both instant and delayed writes reproduced the effect. Hardware readback changed from `0x00` to `0x10`. HPOUT spectra were also compared. The full filter bit layout remains unknown. |
| HV (Humanoid Voice) | In the captures, `0x38` changes from `0x02` to `0x06`. Use `0x36=0x01` to start and `0x00` to stop. Control address `0x01F4` loads syllable parameters. Update `0x01FC` during the utterance using the captured timing. | The SRAM test firmware played a Yamaha-generated Japanese sample and the Chinese samples “Victory” and “Hello, welcome.” Results apply to the tested voice bank and scripts. The current microSD firmware has no general HV script player. |

Poll status bit 3 for delayed-write FIFO full and give FIFO waits a timeout in new ports. The current `ymu_seq_send()` can wait indefinitely for room, so start with a controlled test stream. See the [AL and HV validation notes](../YMU765_ART_PI2/doc/AL与HV实板验证.md) for the register sequences, SRAM test builds, and hardware recordings described there.

## 8 OPL, OPN, and OPNA translation

The VGM player schedules 44,100 VGM timing samples per second. The STM32 translates source register writes and drives the MA-5 FM, ordinary WT, and PCM stream engines. Keep VGM time, the source chip clock, and the MA-5 output sample rate separate when porting.

| Source | Implementation on MA-5 |
| --- | --- |
| OPL / OPL2 / OPL3 FM | Translate FNUM, BLOCK, envelopes, and connections. OPL3 four-operator pairs use FM16. Pure two-operator playback can use FM32. Some percussion voices use reference samples. |
| YM2203 / YM2608 FM | Map registers to FM slots. Algorithm 6 corrects the [10:11 pair](../YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md#feel-so-good-的-fm-鼓音补偿) and [13× carrier](../YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md#lodi-的-fm-载波倍频补偿). The [FM6 snare pair](../YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md#we-mustnt-be-defeated-的-fm6-主鼓点) uses its own slot. |
| OPN / OPNA SSG | WVT keeps square-wave and noise gating. PCM8 amplitude drops from ±101 to ±81. |
| OPNA six-part rhythm | Use a RAM sample for the rim shot and ROM wavetables for the other five voices. |
| OPNA ADPCM-B | Load YM2608 samples from VGM `0x81` data blocks. The STM32 emulates the Delta-T playback registers, decodes the samples, and feeds PCM16 to the MA-5 left and right streams. |

For *Misty Blue*, the MCU maintains a sparse 256 KiB source sample address space. The MA-5 descriptors start at `0x57E0`. Two 512-frame PCM16 rings start at `0x5800` and occupy 2 KiB in total. Refill each side in 128-frame batches. Half-speed playback at `0x1000` gives about 24.844 kHz. Feedback from the two stream read pointers adjusts VGM event timing and reduces drift between PCM and FM during long tracks.

The current Flash firmware multiplies decoded ADPCM-B amplitude by `1.20` (about `+1.58 dB`). This gain applies only to the PCM output of OPNA ADPCM-B. Yamaha also documents native MA-5 ADPCM playback. Its packet format remains unverified here. The current OPNA path covers YM2608 playback from external sample memory. Direct CPU data feed, recording, and external RAM writes are outside its scope. [OPN/OPNA translation and limits](../YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md) · [OPL percussion](../YMU765_ART_PI2/doc/OPL鼓通道转译修改建议.md) · [Current Flash validation](../YMU765_ART_PI2/README.md#当前-flash-版)

## 9 Board bring-up and troubleshooting

| Step | Check | Expected result |
| ---: | --- | --- |
| 1 | Check the clock, reset, idle bus levels, and supply voltages. | `/CS`, `/RD`, and `/WR` idle high. CLKI runs continuously at the expected frequency. |
| 2 | Write and read `05` and `11` in `HPVOL_L`. Read back the PLL and the two reset pan values. | Both volume values match and the PLL matches the board configuration. `0x00D0` and `0x00DF` both read `3C`. |
| 3 | Play piano C4, A4, and C5. Read back the voice addresses and pitch. | The scale is correct and HPOUT is centered. The C4 bus capture matches the bytes in Section 5. |
| 4 | Upload a test waveform and PCM descriptor, read them back, then start PCM. | The bytes match. `PG` advances during playback. After stopping, there is no replay or obvious tail noise. |
| 5 | Test left, right, and center, then play a track of known duration. | The panning is correct and the whole track plays. Record the duration, underruns, and communication errors. |

| Symptom | Check first |
| --- | --- |
| Readback is always `FF`, `00`, or the same on both attempts | Check data direction and bit order, check for swapped `A0` and `/CS`, and verify the `/RD` pulse and sampling point. |
| Intermediate register reads work but control register reads fail | Check the address end bit, buffer select `80`, status bit 6, and command port selection `41`. |
| No audio | Check mode, voice key-on, analog power, master volume, engine gain, channel volume, and voice volume. Start at HPOUT. |
| Incorrect pitch | Check CLKI, PLL, the BLOCK/FNUM layout, and unity pitch bend `0x0400`. |
| PCM on one side only, repeated segments, or periodic pops | Check both descriptors, pan, address units, sample byte order, PG wraparound, refill timeouts, and RAM overlaps. |

### Validation records and open questions

| Item | Evidence |
| --- | --- |
| Bus protocol and FM/PCM packets | [F407 host-side self-test](D500_YMU765_逆向分析报告.md#81-stm32f407-实机记录) checks soft reset, instant read, C4 key-on, RAM descriptors, and PCM start packets. |
| F407 hardware bring-up, ROM piano, and MIDI/MMF | [F407 hardware results](D500_YMU765_逆向分析报告.md#81-stm32f407-实机记录) record PLL, pan, and custom patch readbacks and listening tests. |
| ART-Pi2 PCM and OPNA | [PCM troubleshooting](../YMU765_ART_PI2/README.md#pcm-播放挂起排查). On 2026-12-11, *We Mustn't Be Defeated!* played for 115.811 seconds from microSD with zero YMU765 errors. [Flash playback log](../YMU765_ART_PI2/build/opna-defeated-fm6-flash-playback.log) |
| AL and HV | [SRAM test firmware, captures, and recordings](../YMU765_ART_PI2/doc/AL与HV实板验证.md). |

Open questions include whether RAM at `0x6000` and above is independently addressable, the clearing rules for every bank and interrupt flag, native ADPCM packet formats, hardware control of LED and MTR, the complete AL and HV bit layouts, and the D500's actual PLL settings at 26 MHz.

Further reading includes the [D500 reverse-engineering report](D500_YMU765_逆向分析报告.md), [Samsung service manual](https://www.manualslib.com/manual/543824/Samsung-Sgh-D500.html?page=7), [early platform validation](D500_YMU765_逆向分析报告.md#8-验证情况), [ART-Pi2 driver source](../YMU765_ART_PI2/applications/ymu765.c), and [ART-Pi2 GPIO bus implementation](../YMU765_ART_PI2/applications/ymu765_bus.c).

# YMU765 × ART-Pi2

> 仓库归档版。“本地归档”指原工程的验证材料或构建产物，未随仓库上传。

基于 ART-Pi2（STM32H7R7L8HxH）和 RT-Thread 的独立 Keil 工程。ART-Pi2 通过 8 位 GPIO 并口读写 YMU765。数据线集中在 `PE0–PE7`，首次调试可直接在 `/WR`、`/RD` 和数据线上测量。旧板的 YMU765 寄存器协议沿用，新工程上电自动做读回自检，成功后用 ROM 钢琴音色播放 C4、E4、G4、C5。

[YMU765 非官方编程手册](../docs/YMU765_非官方编程手册.md)涵盖寄存器、FM／PCM 发声和 OPNA ADPCM-B 的驱动分工。在线归档收录本平台的源码与验证；完整固件构建仍使用本地工程及其依赖。

## TF 卡播放器

把 `.mid`、`.vgm`、`.s98`、`.mmf`、`.wav`、`.mp3`、`.m4a` 或 `.flac` 文件复制到 FAT32 TF 卡，插入 ART-Pi2 的 TF 卡槽。板上的 SDMMC1 通过官方 BSP 自动把卡挂载到 `/sdcard`。在 `USB-DBG` 串口（115200 8N1）看到 `TF player ready` 和 `sd card mount to '/sdcard'` 后，用 MSH 命令选曲。固件只读曲目文件。

```text
cd /sdcard/pal
music_list
music_play @1
```

`music_list` 列出当前目录的曲目。`music_play @1` 从当前目录的第 1 首播到最后，`@3` 从第 3 首开始。`music_play .`（或直接 `music_play`）从头播放当前目录，也可以给出目录路径。目录播放顺序和 `music_list` 一致，子目录可用 `cd` 单独进入。MSH 在 `/` 时默认使用 `/sdcard`。

播放中短按板载 **USER / PC13** 跳到下一首，串口的 `music_next` 也执行同一动作。长按只切换一首。`music_stop` 停止当前播放，目录播到末尾也自动停止。用 `music_play ring0136.MID` 可单独播放指定文件，播放中按下一曲会继续播放该文件所在目录的后续曲目。文件名有空格时用双引号括起，中文文件名可用编号选曲。

`music_volume` 查询当前音量，`music_volume 35` 调到 35%，`music_volume 0` 静音。修改会作用于当前曲目，并沿用到下一首。音量范围为 0–100%，上电默认 71%，映射到 YMU765 的 32 档硬件音量。

| 扩展名 | 支持范围 |
| --- | --- |
| `.mid` / `.midi` | 标准 MIDI Type 0/1，最多 64 条轨道，PPQN 节拍、变速、程序变更、音量、声像、延音、弯音和第 10 通道的 MA-5 FM／波表鼓组。 |
| `.vgm` | 支持 YM3526（OPL）、单颗或双颗 YM3812（OPL2）、单颗 YMF262（OPL3）、单颗 YM2203（OPN）及单颗 YM2608（OPNA，含 `0x81` 外部采样块的 ADPCM-B 播放）。由 YMU765 发声，按 VGM 的 44.1 kHz 时间基准播放一遍。 |
| `.s98` | 支持未压缩的 S980、S981、S983，单芯片 YM2203、YM2608、YM3526、YM3812 或 YMF262。OPNA 支持寄存器上传的 ADPCM-B 采样。流式读取，按文件内的时基播放一遍。 |
| `.mmf` | SMAF Handy Phone Standard 和 Mobile Standard 乐谱，支持压缩与非压缩 Mobile 序列。`win.mmf` 的 MA-5 VM35 FM 音色直接从文件装入、逐字节读回。旧代自定义音色及鼓组使用 ROM 音色。 |
| `.wav` | RIFF/WAVE 单声道或双声道，支持 8/16/24/32 位整数 PCM、32 位浮点 PCM，以及相应的 WAVE_FORMAT_EXTENSIBLE。 |
| `.mp3` | MPEG Layer III，支持单声道和双声道。 |
| `.m4a` | 普通 MP4/M4A 容器中的 AAC-LC 单声道或双声道音轨。HE-AAC、ALAC、DRM 和分片 MP4 暂不支持。 |
| `.flac` | 原生 FLAC 单声道或双声道。解码后转换为 16 位 PCM 送到 YMU765。 |

MID 和 MMF 的文件上限是 256 KiB，压缩 MMF 的序列另有 192 KiB 展开上限并受可用 RAM 限制。MMF 的独立音频轨及内嵌 PCM 波形会提示不支持。卡上有其他文件时可以保留。

### MIDI 鼓组

第 10 通道使用 MA-5 的 ROM 鼓组。播放器按鼓键分配 FM 或波表声部，并应用音色对应的固定 FM 音高或波表采样率。鼓点使用 MIDI 原谱力度，继续响应通道音量（CC7）、表情（CC11）和总音量。

`/sdcard/midi/《北国之春》.mid` 有 1,108 个第 10 通道的鼓音符，其中闭镲（键 42）有 578 个。旧版以约 48 kHz 播放原厂采样率 15 kHz 的闭镲，把应由 FM 播放的军鼓边击（键 37）送到了波表声部，还对鼓点应用了旋律的力度衰减。新参数取自 Yamaha MA-5 播放库，覆盖 ROM 鼓组的键 24–84。 [音色、采样率与力度实现](applications/music_synth.c)

可用 `cd /sdcard/midi` 和 `music_list` 确认曲目编号。验证用的 TF 卡上，《北国之春》是 `music_play @2`。 [RAM 与 Flash 验证](#北国之春实板验证)

### 停播后热换 TF 卡

Base A V1.0 的卡槽检测开关接到 `PN7`。固件启用了 BSP 的 `BSP_USING_SDCARD_FS`。挂载线程每 200 ms 检查一次卡槽，拔卡时卸载 `/sdcard`，插卡时重新识别并挂载。该流程已核对原理图和代码，实际拔插还未做实板测试。 [Base A 原理图第 2、5 页](https://github.com/RT-Thread-Studio/sdk-bsp-stm32h7r-realthread-artpi2/blob/ce4b9327d2eb4de3f07cd2d5c246e3028dcfd100/documents/board/STM32H7/ART-Pi2_Base_A_SCH_V1.0_preview.pdf) · BSP 挂载代码（本地归档）

换卡前先执行 `music_stop`，等当前播放退出后再拔卡。BSP 卸载前不会等待播放器关闭正在读的文件和目录，因此播放中直接拔卡可能中断读卡。插回后等串口提示 `sd card mount to '/sdcard'`，再运行 `cd /sdcard` 和 `music_list`。

### OPL、OPL2 和 OPL3 硬件 FM

OPL3 沿用 OPL2 的寄存器翻译方法。STM32 把两组 YMF262 寄存器转换成 MA-5 的 FM 音色、音高、开关音和声像，YMU765 负责合成。纯二算子时使用 MA-5 的 FM32 模式，可用满 OPL3 的 18 个旋律声道。启用四算子配对时切到 FM16，支持 OPL3 的四种算子连接。FM16 同时最多 16 个 FM 声部，开启节奏时底鼓和通鼓各占一个。立体声可从 `HPOUT-L/R` 取出，四个 OPL3 输出折成左右两路。调制、波形和鼓声是 MA-5 上的近似，切换 FM 模式时仍按下的音会重新触发。 [YMF262 数据手册](https://oplx.com/opl3/docs/ymf262.pdf) · [MA-5 手册](https://manuals.plus/m/66bfe529849a714a1d213edf827619a5c58de8170e50de271d0a9ea7e8cb2892.pdf#page=62)

YM3526 沿用 OPL2 的 FM 和鼓组映射，并固定使用正弦波。双 YM3812 的两颗芯片分别映射到独立的九声道组，按文件头设置居中混合或左右分开，节奏声部使用第一颗芯片的写入。OPL3 和双 OPL2 在同一时间点收齐音色和总电平写入后再起音，以兼容先起音、随即更新载波电平的曲目。 [VGM 双芯片与声像规范](https://github.com/vgmrips/vgmplay-legacy/blob/master/VGMPlay/vgmspec171.txt)

未压缩的 `.vgm` 从 TF 卡按 4 KiB 分块读取，文件上限为 2 GiB 减 1 字节。混用不同 OPL 芯片型号、双 YMF262 以及第二颗 YM3812 启用节奏模式的文件会提示不支持。普通 VGM 需要 `0x66` 结束命令。原 PAL 曲库的 VGM 1.51 文件同时声明 OPL2 和 OPL3 时钟，实际命令只写 OPL2，而且省略了结束命令。播放器根据实际命令选择芯片，声明的文件长度、总时长和末尾命令边界一致时接受这类文件。已检查本地 PAL 曲库的 86 首曲目。 [VGM 规范](https://vgmrips.theclassicgamer.net/VGM_Specification) · [VGM 解析](applications/music_vgm.c)

### OPN 与 OPNA 硬件转译

S98 可用 `music_play OPNA_DEMO.s98` 点播，也可用 `music_list`、`@序号` 或目录播放。S980、S981 及没有设备表的 S983 默认使用 7.9872 MHz YM2608。OPNA 的 FM、SSG 和节奏声部沿用 VGM 的硬件转译，ADPCM-B 采样经 STM32 解码后送入 YMU765 的 PCM 声部。播放在 S98 的结束命令处结束，便于目录连续播放。 [S98 格式参考](https://github.com/ValleyBell/libvgm/blob/master/player/s98player.cpp)

RT-Thread 可用 Bootloader 已映射的 512 KiB PSRAM 作为备用堆，容纳完整的 256 KiB OPNA 采样 RAM 和播放缓冲。曲目若在开头集中上传采样，播放器先处理这一批写入，再启动播放时钟。

验证用 TF 卡的 `/sdcard/s98-demo` 存有从 NAS 复制的 8 首原曲。当前 Flash 版可在重启后直接点播。 [Flash 点播日志](build/s98-flash-playback.log)

当前 Flash 版可从 TF 卡点播单芯片 YM2203 和 YM2608 的 VGM。FM 和 SSG 由 MA-5 硬件发声。OPNA 的 RIM 边鼓从波表 RAM 播放 PC-98 YM2608 样本，其余五路节奏使用 MA-5 ROM 波表。对于 `OPNA_VGM` 中的 `.vgz`，先解包成 `.vgm`。 [转译范围、解包命令与验证](doc/OPN与OPNA寄存器转译.md) · [两首白发魔女曲目的边鼓对照](doc/OPN与OPNA寄存器转译.md#白发魔女-opna-边鼓音色修复)

当前版加入《We Mustn't Be Defeated!》的 FM6 主鼓点补偿，保留《Feel So Good》的 10:11 倍频和《Lodi》的 13 倍载波补偿。SSG 继续使用 WVT，波表幅度从 ±101 降至 ±81（约 20%），共享噪声、方波门控和包络不变。 [FM6 主鼓试听与验证](doc/OPN与OPNA寄存器转译.md#we-mustnt-be-defeated-的-fm6-主鼓点) · [SSG](doc/OPN与OPNA寄存器转译.md#ssg-保留波表合成)

当前 Flash 版支持 OPNA ADPCM-B，采用试听确认的 1.20 倍增益。STM32 解码 VGM 或 S98 内嵌的 Delta-T 采样，经 MA-5 的两个 PCM 流声部播放，并与同一芯片合成的 FM、SSG 和节奏混音。已验证的《Misty Blue》曲集位于 `/sdcard/opna/misty-blue`。 [Misty Blue 用法与验证](doc/OPN与OPNA寄存器转译.md#misty-blue-与-adpcm-b)

以 `03 Opening 2.vgm` 的分轨为参考，修正了 SSG 方波与噪声的门控，并分别校准 OPN 和 OPNA 的 FM 电平。 [实板测量与录音](doc/OPN与OPNA寄存器转译.md#opening-2-对照与-ssg-噪声修正)

FM 音色修正版已随当前镜像烧录。它修正了算子总电平、包络和持续音符的电平变化，补全了算法 5 的三条调制支路，并修正 FM3 独立频率的算子路由。 [Stepping Lightly 分轨对照](doc/OPN与OPNA寄存器转译.md#stepping-lightly-分轨与-fm-修正) · [FM 音色复核](doc/OPN与OPNA寄存器转译.md#fm-音色与持续音符)

当前镜像也包含经 SRAM 复测的鼓声调整。它校正了 OPNA 波表鼓的低电平，并支持开键后更新鼓声的音量和声像。 [六路鼓声与原曲对照](doc/OPN与OPNA寄存器转译.md#opna-低电平鼓声修复)

用《Ai wa kirameki no naka ni》进一步验证了低电平顶镲、SSG 音量曲线与方波切换。 [指定曲目复核](doc/OPN与OPNA寄存器转译.md#ai-wa-kirameki-no-naka-ni-鼓点与-ssg-复核)

SSG 整体音量经过三轮试听，按上一版依次下调约 5%、5% 和 10%。PCM8 波表幅度参数从 ±124 依次调到 ±118、±112 和 ±101。第三轮的独立 SSG 实测振幅相对最初基线累计下降约 18%。 [各轮实测与录音 A/B](doc/OPN与OPNA寄存器转译.md#ssg-整体音量三轮调整) 当前版在 ±101 的基础上再降到 ±81。

### 数字音频播放

`music_play 文件名.flac` 可播放单首。WAV、MP3、M4A 和 FLAC 都能通过 `music_list`、目录播放和 `@序号` 选曲。播放器分块从 TF 卡读取和解码，数字音频文件上限为 2 GiB 减 1 字节。 [解码器来源](third_party/README.md)

播放器接受最高 384 kHz 的 WAV。STM32 对高采样率输入先做低通滤波再降采样，统一向 YMU765 送 16 位 PCM。YMU765 使用 MA-5 的 48 kHz 波形播放档位，按本板 14.31 MHz 时钟推算约为 48,015.32 Hz。立体声可从 `HPOUT-L/R` 分别取出，`SPOUT1/2` 是单声道桥接扬声器输出。串口会报告输入、输出采样率及声道数。 [Yamaha MA-5 手册](https://manuals.plus/m/66bfe529849a714a1d213edf827619a5c58de8170e50de271d0a9ea7e8cb2892.pdf#page=67)

### 14.31 MHz 时钟校准

ART-Pi2 版按 YMU765 的 `CLKI = 14.31 MHz` 校准。采样率按 `Fs = CLKI × PLL2 / (1536 × PLL1)` 换算。

| 格式 | PLL1 / PLL2 读回（十六进制） | 推算采样率 |
| --- | --- | ---: |
| MID、MMF、WAV、MP3、M4A、FLAC | `0D/43` | 48,015.32 Hz |
| VGM、S98（OPL、OPL2、OPL3、OPN、OPNA） | `0C/40` | 49,687.50 Hz |

FM 音高和波表鼓速率按实际采样率补偿。MID 和 MMF 起播前设置 FM16 与波表并用模式（`SYNTH_MODE=0x00`），把 `WT_VOL` 设为 `0x78`，并读回这两个寄存器。VGM 的硬件采样率接近标准时钟下 OPL2 和 OPL3 的 49,715.90 Hz。音高使用文件头里的芯片时钟和对应分频，YM3526 和 YM3812 除以 72，YMF262 除以 288。YM2203／YM2608 的分频随 VGM 的预分频选择调整。OPNA ADPCM-B 的 PCM 流按 VGM 硬件采样率的一半运行，约 24.844 kHz。

## 接线

[查看带 P1/P2 针位、信号方向和 14.31 MHz CLKI 的接线图](wiring-base-a.png)。

适用于 **ART-Pi2 Base A V1.0**。P1 是 40 针，P2 是 28 针。表中数字是排针的物理针号，从底板丝印的 1 脚开始数。YMU765 列的括号内是芯片脚号。 [官方 Base A 原理图第 4、5、7 页](https://github.com/RT-Thread-Studio/sdk-bsp-stm32h7r-realthread-artpi2/blob/master/documents/board/STM32H7/ART-Pi2_Base_A_SCH_V1.0_preview.pdf)

| YMU765 信号 | ART-Pi2 排针 | STM32 引脚 | 方向 |
| --- | --- | --- | --- |
| D0 (27) | P2-7 | PE0 | 双向 |
| D1 (26) | P2-8 | PE1 | 双向 |
| D2 (25) | P2-22 | PE2 | 双向 |
| D3 (24) | P1-38 | PE3 | 双向 |
| D4 (23) | P2-10 | PE4 | 双向 |
| D5 (22) | P2-11 | PE5 | 双向 |
| D6 (21) | P1-27 | PE6 | 双向 |
| D7 (20) | P1-40 | PE7 | 双向 |
| A0 (30) | P1-28 | PF5 | ART-Pi2 → YMU765 |
| /CS (29) | P1-24 | PF6 | ART-Pi2 → YMU765 |
| /WR (28) | P1-23 | PF7 | ART-Pi2 → YMU765 |
| /RD (31) | P1-32 | PF8 | ART-Pi2 → YMU765 |
| /RST (4) | P1-10 | PF12 | ART-Pi2 → YMU765 |
| /IRQ (3) | P1-8 | PF13 | YMU765 → ART-Pi2，可省略，驱动轮询状态 |
| VSS (8)、SPVSS (16) | P1-34、P2-6 等 | GND | 两板共地 |
| VDD (7)、IOVDD (32) | P1-1 或 P2-1 | +3V3 | 在电压符合下述条件时共用同一路 |
| CLKI (1) | YMU765 板上的 14.31 MHz 有源晶振 | — | 振荡器 → YMU765 |

- 要复用旧 F407 板上的 YMU765，先电气隔离旧 MCU 的 `D0–D7`、控制线和旧 MCU 提供的时钟，再接新板。GPIO 直连前确认 YMU765 的 IOVDD 是匹配的 3.3 V 逻辑域。板上 `+3V3` 可作为供电候选，先量实际电压，YMU765 的 VDD 工作范围为 2.65–3.30 V。P1-2、P1-4 是 USB 5 V，P2-2 是电池端。已有独立稳压的芯片板保留其供电并与 ART-Pi2 共地。若 VDD 与 IOVDD 分开上电，VDD 先起，IOVDD 在 3 ms 内跟上。
- `/RST` 在电源爬升期间应为低。裸芯片板可在 `/RST` 加 10 kΩ 下拉，固件初始化 GPIO 后继续保持低电平至少 5 ms。CLKI 使用与 VDD 匹配的 CMOS 电平，外置振荡器与芯片共地。保持数据线和时钟线短。PE2–PE6 也接到底板 P6 的并行 Trace 接口，调试器使用普通 SWD 并关闭并行 Trace。PF6/PF7 上的 SPI5 复用保持禁用。`/CS` 在 P1-24（PF6）。
- 裸芯片外围接好 PLLC（1 nF 与 3.3 kΩ 串接到 VSS）、VREF（100 nF 接 VSS）和电源去耦（VDD/IOVDD 与 SPVDD 各用 100 nF 和 4.7 µF，就近接对应的地）。SPVDD 接符合 `VDD ≤ SPVDD ≤ 4.5 V` 的电源。建议首次试音用原板的音频输出，或将 HPOUT-L/R 各串 100 nF 接高阻音频输入。若接 8 Ω 喇叭，跨接 SPOUT1、SPOUT2，两个端子都浮地。 [YMU765 芯片资料索引](https://lb-pub.se.aws.datasheetarchive.com/?q=ymu765)

## 构建与上板

1. 用 Keil MDK 打开 YMU765_ART_PI2.uvprojx（本地归档），选择 `YMU765 ART-Pi2` 并构建。依赖与 `YMU765` 同级的 `ART-PI2` BSP（本次使用 `ce4b9327`）、Arm Compiler 6、`Keil.STM32H7RSxx_DFP` 1.1.0，以及 BSP 的 `ART-Pi2_winbond_64MB.FLM` 下载算法。官方 BSP 提供芯片库、RT-Thread、板级启动和外部 Flash 支持。 [ART-Pi2 官方 BSP](https://github.com/RT-Thread-Studio/sdk-bsp-stm32h7r-realthread-artpi2)
2. 标准构建生成 `build/ymu765_art_pi2.axf` 和 `build/ymu765_art_pi2.bin`，应用链接在外部 Flash `0x70000000`，由 `0x08000000` 的 BSP Bootloader 启动。需要烧录标准镜像时，在 Keil Debug 中选择 ST-Link 和 SWD，Flash Download 选择 `ART-Pi2_winbond_64MB` 算法与 `Erase Sectors`。RAM 调试使用 SRAM 链接镜像。 [官方快速上手](https://github.com/RT-Thread-Studio/sdk-bsp-stm32h7r-realthread-artpi2/blob/master/documents/ART-Pi2%20%E5%BF%AB%E9%80%9F%E4%B8%8A%E6%89%8B.md)
3. 经 `USB-DBG` 接 RT-Thread 串口（UART4，115200 8N1），复位后先看 `YMU765 READBACK PASS: PLL=0d/43` 和 `sample rate=48015 Hz`，再听四个短音。若读回失败，固件打印 `rc`、`status` 和错误计数，然后重新把 YMU765 保持在复位。先核对供电、14.31 MHz 时钟、`/RST` 和数据线的位序，再量 `/CS`、`/RD`、`/WR`。

## 当前 Flash 版

2026-12-12 烧录试听确认的 S98 版。TF 卡可直接播放未压缩的 S980、S981 和 S983。OPNA 的 ADPCM-B 采样经寄存器上传，板载 PSRAM 为大采样库提供备用堆。 [构建日志](build/s98-build.log)

| 项目 | 记录 |
| --- | --- |
| 已烧录镜像大小 | 388,160 字节 |
| SHA-256 | `1cb04e631f8daa241b5b23e5410f40348f6bcf5811ebc52491b712755298e59b` |
| 烧录与读回 | 写入 `0x70000000–0x7005FFFF` 六个应用扇区。复位后逐字节读回一致，内部 Bootloader 和后续扇区与备份一致。 |
| 重启与 TF 卡 | 从 `VTOR=0x70000000` 启动，完整播放 `Sample_05 (OPNA+ADPCM).s98`。时长 238.680 秒，共 422,510 次写入，输出 49,688 Hz，YMU765 通信错误为 0，播完回到待机。 [Flash 点播日志](build/s98-flash-playback.log) |

已烧录镜像与烧录前备份（本地归档） · [烧录读回日志](build/s98-flash-program.log) · [SRAM 实板回归](build/s98-board-test.log)

### 2026-12-11 FM6 主鼓版

2026-12-11 烧录试听确认的 FM6 主鼓修正版。该版加入《We Mustn't Be Defeated!》的 FM6 主鼓点补偿，保留《Feel So Good》的 10:11 倍频和《Lodi》的 13 倍载波补偿。SSG 继续使用 WVT，波表幅度从 ±101 降至 ±81（约 20%），共享噪声、方波门控和包络不变。 《Badot》和《Another Story of Heroes》的 TOM 及 ADPCM-B 1.20 倍增益保持原样。 [补偿说明与试听](doc/OPN与OPNA寄存器转译.md#we-mustnt-be-defeated-的-fm6-主鼓点) · [构建日志](build/opna-defeated-fm6-build.log)

| 项目 | 记录 |
| --- | --- |
| 已烧录镜像大小 | 386,080 字节 |
| SHA-256 | `cade18427232fa3b54c834e71f9fcd1f79330935735ba264aaa789156d34657b` |
| 烧录与读回 | 写入 `0x70000000–0x7005FFFF` 六个应用扇区。重启后逐字节读回一致，内部 Bootloader 和后续扇区与备份一致。 |
| 重启与 TF 卡 | 从 `VTOR=0x70000000` 启动，完整播放《We Mustn't Be Defeated!》。时长 115.811 秒，共 73,324 次 VGM 写入，以 49,688 Hz 输出，YMU765 通信错误为 0，播完回到待机。 [Flash 点播日志](build/opna-defeated-fm6-flash-playback.log) |

已烧录镜像与烧录前备份（本地归档） · [烧录读回日志](build/opna-defeated-fm6-flash-program.log)

### 2026-12-11 Lodi 载波补偿版

2026-12-11 烧录《Lodi》试听确认的 FM 倍频补偿。该版保留《Feel So Good》的补偿，以及 ADPCM-B 1.20 倍增益。《Badot》和《Another Story of Heroes》的 TOM 沿用原参数，SSG 继续使用 WVT。 [补偿说明与试听](doc/OPN与OPNA寄存器转译.md#lodi-的-fm-载波倍频补偿) · [构建日志](build/opna-lodi-next-build.log)

| 项目 | 记录 |
| --- | --- |
| 已烧录镜像大小 | 384,736 字节 |
| SHA-256 | `29a2bcfeafbd87cd01a2845051798365674e9911e7919cdd074502c1a3040be0` |
| 烧录与读回 | 写入 `0x70000000–0x7005FFFF` 应用区。复位后逐字节读回一致，内部 Bootloader 和相邻扇区与备份一致。 |
| 重启与 TF 卡 | 从 `VTOR=0x70000000` 启动，完整播放《Lodi》62.296 秒，共 27,577 次 VGM 写入，输出 49,688 Hz，YMU765 通信错误为 0，播完回到待机。 [Flash 点播日志](build/opna-lodi-flash-playback.log) |

已烧录镜像与烧录前备份（本地归档） · [烧录读回日志](build/opna-lodi-flash-program.log)

### 2026-12-11 Feel So Good 鼓音版

2026-12-11 烧录《Feel So Good》试听确认的 OPNA FM 鼓音补偿。该版沿用 OPNA ADPCM-B 1.20 倍增益，包络和鼓尾沿用试听版。Arm Compiler 6.16 构建为 0 错误、0 警告。 [音色对照与回归](doc/OPN与OPNA寄存器转译.md#feel-so-good-的-fm-鼓音补偿) · [构建日志](build/opna-fm2-feel-build.log)

| 项目 | 记录 |
| --- | --- |
| 已烧录镜像大小 | 384,352 字节 |
| SHA-256 | `ffc307a3227334729daa3b01c89780c548ce7be781600c59debe82e0aaeff014` |
| 烧录与读回 | 用 BSP 的 Winbond 64 MiB FLM 写入 `0x70000000–0x7005FFFF` 应用区。复位后逐字节读回一致。内部 Bootloader 和相邻扇区通过备份校验。 |
| 重启与 TF 卡 | 从 `VTOR=0x70000000` 启动，完整播放《Feel So Good》75.620 秒，共 32,985 次 VGM 写入，YMU765 通信错误为 0，播完回到待机。 [Flash 点播日志](build/opna-fm2-feel-flash-playback.log) |

已烧录镜像（本地归档） · 烧录前备份（本地归档） · [烧录读回日志](build/opna-fm2-feel-flash-program.log)

### 2026-12-10 OPNA ADPCM-B 增益版

2026-12-10 烧录试听确认的 OPNA ADPCM-B +20% 版。Arm Compiler 6.16 构建为 0 错误、0 警告。 构建日志（本地归档）

| 项目 | 记录 |
| --- | --- |
| ADPCM-B 增益 | 1.20 倍（约 +1.58 dB）。 |
| 已烧录镜像大小 | 383,744 字节 |
| SHA-256 | `57493c705d72964da88aac1de56814c18f1236308c69fd654900177e071c9179` |
| 烧录与读回 | 用 BSP 的 Winbond 64 MiB FLM 写入 `0x70000000–0x7005FFFF` 的六个应用扇区。复位后逐字节读回一致。内部 Bootloader 和相邻扇区通过备份校验。 |
| 重启与 TF 卡 | 从 `VTOR=0x70000000` 启动，完整播放《Broken Beats》43.720 秒，共 4,373 次 VGM 写入，YMU765 通信错误为 0，播完回到待机。 [Flash 点播日志](build/opn-adpcm-gain20-flash-playback.log) |

已烧录镜像（本地归档） · 烧录前备份（本地归档） · 烧录读回日志（本地归档）

### 2026-12-10 SSG 第三轮电平版

2026-12-10 烧录第三轮试听确认的 SSG 电平版。镜像含 PC-98 YM2608 边鼓样本。Arm Compiler 6.16 构建为 0 错误、0 警告。 [三轮试听调整](doc/OPN与OPNA寄存器转译.md#ssg-整体音量三轮调整) · 构建日志（本地归档）

| 项目 | 记录 |
| --- | --- |
| 正式 SSG 参数 | PCM8 波表幅度 `SSG_PCM_LEVEL = 101`，共享噪声槽增益上限 `SSG_MAX_GAIN = 0x7C`。 |
| 已烧录镜像大小 | 378,880 字节 |
| SHA-256 | `07bfd5e3b64715194e3ba4d64278c60cd14acb818d22201d748867849e24abb1` |
| 烧录与读回 | 用 BSP 的 Winbond 64 MiB FLM 写入 `0x70000000–0x7005FFFF` 的六个应用扇区。复位后逐字节读回一致。内部 Bootloader 和相邻扇区与备份一致。 |
| 重启与 TF 卡 | 从 `VTOR=0x70000000` 启动。完整播放 OPN 样曲 `pm2-monster.vgm` 与 OPNA 曲目 `13 Afternoon on the Beach.vgm`，芯片通信错误均为 0，播放器回到待机。 [逐曲验证](doc/OPN与OPNA寄存器转译.md#ssg-第三轮电平版的-flash-点播验证) |

烧录前备份了 OPNA 边鼓修正版应用、内部 Bootloader 和相邻扇区校验值。 已烧录镜像（本地归档） · 烧录前备份（本地归档） · 烧录读回日志（本地归档）

### 2026-12-10 OPNA 边鼓修正版

2026-12-10 烧录 OPNA 边鼓修正版。该镜像包含 PC-98 YM2608 边鼓波表、低电平鼓点和混音电平修正、SSG 低音量修正，并纳入已验证的 FM 与 SSG 转译及 OPL 军鼓端点修复。Arm Compiler 6.16 构建为 0 错误、0 警告。 [转译说明](doc/OPN与OPNA寄存器转译.md) · 构建日志（本地归档）

| 项目 | 记录 |
| --- | --- |
| 已烧录镜像大小 | 378,880 字节 |
| SHA-256 | `f43fa4dceb1c8301d11a0945d10988221d2a326684bc8027c90dab4c6f9cdb51` |
| 烧录与读回 | 使用 BSP 的 Winbond 64 MiB FLM 写入 `0x70000000–0x7005FFFF` 的六个应用扇区。复位后逐字节读回一致。内部 Bootloader 和相邻外部扇区的内容与备份一致。 |
| 重启 | `VTOR=0x70000000`，YMU765 初始化读回通过，TF 卡挂载到 `/sdcard`。 |
| TF 卡点播 | 完整播放《Afternoon on the Beach》《Tell Us A Mysterious Story [Utility]》及 PAL 的 OPL2 样例 `MUSIC_03.vgm`。三首均为 0 次 YMU765 通信错误，播完回到待机。 [逐曲结果](doc/OPN与OPNA寄存器转译.md#边鼓修正版的-flash-点播验证) |

烧录前备份了 FM 音色修正版的应用扇区、内部 Bootloader 和相邻扇区校验值。 已烧录镜像（本地归档） · 烧录前备份（本地归档） · 烧录读回日志（本地归档） · Flash 点播日志（本地归档）

### 2026-12-10 OPN／OPNA 音色修正版

2026-12-10 烧录 OPN／OPNA 音色修正版。该镜像包含 SSG 平衡与噪声门控、六路 OPNA 波表鼓、FM 音色和包络修正，以及 OPL 的 SD 军鼓端点修复。Arm Compiler 6.16 构建为 0 错误、0 警告。 [转译说明](doc/OPN与OPNA寄存器转译.md) · 构建日志（本地归档）

| 项目 | 记录 |
| --- | --- |
| 已烧录镜像大小 | 376,896 字节 |
| SHA-256 | `e7052bec0b373f859a3334e851959156ebe3c531417ba8ac923c26465ec2f0af` |
| 烧录与读回 | 使用 BSP 的 Winbond 64 MiB FLM 写入 `0x70000000–0x7005FFFF` 的六个应用扇区。复位后逐字节读回一致，内部 Bootloader 和相邻外部扇区均与备份一致。 |
| 重启 | `VTOR=0x70000000`，YMU765 初始化读回通过，TF 卡挂载到 `/sdcard`。 |
| TF 卡点播 | 完整播放 `Opening 2`、`Stepping Lightly` 和 `MUSIC_03`，并复测 `CDP_000` 曲头。四项均为 0 次 YMU765 通信错误，播放器每次都回到待机。 [逐曲结果](doc/OPN与OPNA寄存器转译.md#fm-音色修正版的-flash-点播验证) |

烧录前备份了 OPN／OPNA 初版的应用扇区、内部 Bootloader 和相邻扇区校验值。 已烧录镜像（本地归档） · 烧录前备份（本地归档） · 烧录读回日志（本地归档） · Flash 点播日志（本地归档）

### 2026-12-10 OPN 与 OPNA 初版

2026-12-10 将 OPN／OPNA 寄存器转译试验版烧录到 ART-Pi2 外部 Flash。此版包含 SD 军鼓尾部修复。 [转译说明](doc/OPN与OPNA寄存器转译.md) · 构建日志（本地归档）

| 项目 | 记录 |
| --- | --- |
| 已烧录镜像大小 | 373,152 字节 |
| SHA-256 | `0f3bbb59e4d108cb6ef5233af729ab14992d544c1f8ce966eefdecf6c3f3d00b` |
| 烧录与读回 | 写入 `0x70000000` 起的六个应用扇区。复位后逐字节读回与镜像一致，内部 Bootloader 和相邻扇区与烧录前备份一致。 |
| 重启与 TF 卡 | 从 Flash 启动，经正常点播入口完整播放 `pm2-monster.vgm`（YM2203，27.456 秒）和 `white-witch-monster.vgm`（YM2608，50.107 秒）。两首通信错误均为 0，播完回到待机。样曲在 `/sdcard/opn-demo`。 |

烧录前备份了军鼓修复版。 已烧录试验镜像（本地归档） · 烧录前备份（本地归档） · 烧录读回日志（本地归档） · Flash 点播日志（本地归档）

### 2026-12-10 VGM 军鼓尾部修正版

2026-12-10 将 VGM 军鼓尾部修正版烧录到 ART-Pi2 的外部 Flash。驱动在 SD 采样终点写入静音字节，保留原军鼓采样和释放方式。Arm Compiler 6.16 构建结果为 0 错误、0 警告。 构建日志（本地归档） · [军鼓端点实测](doc/OPL鼓通道转译修改建议.md#sd-采样终点啪声)

| 项目 | 记录 |
| --- | --- |
| 已烧录镜像大小 | 367,072 字节 |
| SHA-256 | `adaa49a9c28cc63ae0a62a1f42325846745f347acb54eb1b3e9d9969d5d21e57` |
| 烧录与读回 | 使用官方 Winbond 64 MiB FLM 写入 `0x70000000` 起的 6 个应用扇区。复位后逐字节读回与镜像一致，内部 Bootloader 和应用区后的相邻扇区也与备份核对一致。 |
| 重启与 TF 卡 | 读回 `VTOR=0x70000000`。按原速试播 `/sdcard/VGM/cdp_000.vgm` 的前 13.491 秒，执行 2,047 次寄存器写入，输出 49,688 Hz，YMU765 通信错误为 0。停止后播放器回到待机。用户在 Flash 版试听确认杂音已消除。 |

烧录前已备份 MIDI 鼓组修正版的应用扇区、内部 Bootloader 和相邻扇区的 SHA-256。 军鼓修复版镜像（本地归档） · 烧录前备份（本地归档） · 烧录读回日志（本地归档） · 重启播放日志（本地归档）

### 2026-12-10 MIDI 鼓组修正版

2026-12-10 将 MIDI 鼓组修正版烧录到 ART-Pi2 的外部 Flash。此版包含 PCM 换曲的 MPU 防护、VGM 的 CY 双音色及 SRAM 试验选定的 HH 力度曲线。Arm Compiler 6.16 构建结果为 0 错误、0 警告。 构建日志（本地归档） · [VGM 鼓组设置](doc/OPL鼓通道转译修改建议.md#当前设置)

| 项目 | 记录 |
| --- | --- |
| 已烧录镜像大小 | 367,040 字节 |
| SHA-256 | `3adf4bf8075f59cb030a9d72f1fca1d26408a5c4351f80795b6429bc320679b0` |
| 烧录与读回 | 使用官方 Winbond 64 MiB FLM 写入 `0x70000000` 起的 6 个扇区。复位后逐字节读回与镜像一致，内部 Bootloader 和应用区后的相邻扇区也与备份核对一致。 |
| 重启与 TF 卡 | 读回 `VTOR=0x70000000`。从 TF 卡完整播放 `/sdcard/midi/《北国之春》.mid`，用时 247.822 秒，共 13,149 条事件、6,281 个音符，输出 48,015 Hz，YMU765 通信错误为 0，播完回到待机。 |

烧录前已备份 PCM 防护版的应用扇区、内部 Bootloader 和相邻扇区的 SHA-256。 本机备份（本地归档） · 烧录读回日志（本地归档） · 重启播放日志（本地归档）

### 2026-12-09 PCM 防护版

上一版在 FLAC → M4A 复测通过后烧录，镜像为 366,400 字节，SHA-256 为 `26695e32138c384e0be8939312a604762630a313233ff75b2d44af21e2d2d467`。重启后，MPU 区域 6 读回 `RBAR=0x25000006`、`RASR=0x1005002F`。从 TF 卡完整播放 `/sdcard/pal/MUSIC_03.vgm`，用时约 3.186 秒，执行 667 次寄存器写入，芯片通信错误为 0，播放结束后回到待机。 [PCM 挂起现场与复测](#pcm-播放挂起排查) · 当次烧录前的 CY 双音色版备份（本地归档）

## RAM 实板验证

用 ST-Link 经 SWD 在 BSP Bootloader 跳转外部应用入口时暂停，再把 SRAM 链接的试验镜像加载到 `0x24000000` 并切换向量表。下表记录历次 RAM 试验镜像的实板验证。

| 项目 | 实板结果 |
| --- | --- |
| 并口与时钟 | `/CS` 接 P1-24（PF6），复位状态读回 `0x03`，HPVOL_L 的 `0x05` 和 `0x11` 均写入后读回。按格式切换时，读回 PLL 与上表一致。 |
| MID、MMF | 早期版本从 TF 卡试播 `ring0136.MID`、从 RAM 试播 `win.mmf`，芯片通信错误均为 0，单击测试的 6 次波表起音均读回匹配。2026-12-10 用《北国之春》验证了修正后的 FM 和波表鼓点。 [《北国之春》实板验证](#北国之春实板验证) |
| OPL2 VGM | 从 TF 卡完整播放 `MUSIC_03.vgm`，3.185 秒内执行 667 次寄存器写入，芯片通信错误为 0。 |
| OPL3 VGM | 从 TF 卡完整播放 280,580 字节的测试曲，执行 77 次寄存器写入，芯片通信错误为 0。实板读回确认 18 个二算子声部中的末两个声部、左右声像、两组寄存器的四种四算子设置及 FM/WT 鼓组触发。缺少结束命令的 OPL3 测试文件被判为无效。实际音色和左右分离度尚未试听。 |
| S98 | 从 TF 卡完整播放 `OPNA_DEMO.s98`（69.133 秒、36,240 次寄存器写入）和 `Sample_05 (OPNA+ADPCM).s98`（238.680 秒、422,510 次写入），均为零缓冲欠载、零芯片通信错误。曲目列表、编号选曲、下一曲和停播通过。8 首 NAS 原曲均通过 PC 仿真，6 首含 ADPCM-B 的双声道 PCM 校验值均与等价 VGM 采样块一致。 |
| 文件夹与下一曲 | 在 `/sdcard` 列表后执行 `cd pal`，`music_play @1` 从该目录的 `MUSIC_01.vgm` 开始。调试器将 PC13 拉低 380 ms 模拟按键，只切换一次。`music_play .`、`music_next` 和 `music_stop` 均已验证。 |
| 384 kHz WAV | 从 TF 卡完整播完 12 秒 32 位浮点双声道和 4 秒 24 位整数双声道，均转换为约 48,015 Hz 的 16 位 PCM，无缓冲欠载，芯片通信错误为 0。浮点双声道播放中执行 `music_stop` 通过。芯片 PCM 缓冲读回验证了左右声道独立，36 kHz 测试分量的混叠受到抑制。 |
| 新增数字音频格式 | 从 TF 卡完整播完 44.1 kHz MP3、48 kHz AAC-LC M4A 和 96 kHz FLAC 双声道样例，三者均转换为约 48,015 Hz 输出，芯片通信错误为 0。384 kHz WAV 和 OPL2 VGM 回归试播通过。 |
| 实时音量 | MP3 播放中依次执行 `music_volume 35`、`music_volume 0`、`music_volume 65`，左右耳机和扬声器的音量寄存器依次读回 `0x0B`、`0x00`、`0x14`。 |
| AL | 同一个约 440 Hz 的 FM 长音做开关对照。开启后 HPOUT 的 4–8 kHz 和 8–14 kHz 相对基频分别下降 1.90 dB、1.80 dB。见 [AL 实测](doc/AL与HV实板验证.md#al)。 |
| HV | 回放了 Yamaha 日语样本、官方中文“胜利”及自定义中文“你好，欢迎使用”。三套均读回模式 `0x06`，通信错误为 0。见 [HV 实测、寄存器与录音](doc/AL与HV实板验证.md#hv)。 |
| VGM 鼓组 | `mixed` RAM 版验证了新踩镲力度曲线和原军鼓曲线。后续实板确认在 SD 采样终点填静音字节可保留鼓尾并压掉尖峰，已随 2026-12-10 镜像烧录。见 单击与曲目对照（本地归档） 和 [SD 采样终点实测](doc/OPL鼓通道转译修改建议.md#sd-采样终点啪声)。 |

384 kHz 双声道浮点 WAV 的输入数据率为 3.072 MB/s。WAV 读取对齐到 512 字节扇区边界，并保留跨读取边界的样本帧。各数字音频格式共用 Cortex-M7 的 48 抽头低通重采样和 PCM 队列。启动时先预填 PCM 块，再根据 YMU765 的播放位置补写双声道环形缓冲。 [WAV 读取](applications/music_wav.c) · [PCM 流播放](applications/music_pcm.c)

PC 驱动仿真另完整播放了 `win.mmf`、Handy Phone Standard 和压缩 Mobile Standard 样例。

### 北国之春实板验证

TF 卡上的原文件为 52,744 字节，CRC-32 为 `2291958a`，与本机样本一致。

| 阶段 | 结果 |
| --- | --- |
| RAM 全曲 | 音色与速率修正版完整播放 247.821 秒，处理 1,108 个鼓音符，涵盖 11 个鼓键。闭镲走波表，军鼓边击走 FM，YMU765 通信错误为 0。 读回与计数（本地归档） |
| RAM 力度复测 | 最终力度版试播约 17.8 秒，首个闭镲的波表音高字段读回 `0x0D00`，力度字段由 `0x2C` 提高到 `0x44`，通信错误为 0。 最终版读回（本地归档） |
| Flash 重启全曲 | 正式镜像从 `0x70000000` 启动，完整播放 247.822 秒并回到待机，通信错误为 0。 重启播放日志（本地归档） |

Yamaha MA-5 模拟器在同曲 6–40 秒的鼓轨对比中测得 RMS 由 −58.76 dBFS 提高到 −48.46 dBFS。此次实板验证记录了声部寄存器和播放状态，耳机口试听待确认。 原版模拟鼓轨（本地归档） · 修正版模拟鼓轨（本地归档）

### PCM 播放挂起排查

2026-12-09，先从 TF 卡播放 FLAC，再切到 M4A，播放中途整机无响应。复位前通过 ST-Link 连接 SWD，读到 CPU 在 `SysTick_Handler` 调用的 `rt_interrupt_enter` 入口。挂起后 SWD 无法读取 AXI SRAM，再次连接时系统总线访问端口也无法发现。随后用 ST-Link 拉动 `nRST` 硬件复位，恢复板卡运行。

| 现场寄存器 | 读回值 |
| --- | --- |
| `VTOR` | `0x70000000`，运行的是当时的 Flash 版 |
| `PC`、`LR` | `0x7003AEF0`、`0x70005C4F` |
| `CFSR`、`HFSR` | 均为 `0x00000000` |
| `R6` | `0x25000000` |

现场特征与 ST 勘误 ES0596 §2.2.17 描述的现象吻合。对闲置的 GFXMMU 地址区进行推测访问可能使系统总线挂起。本次获得了寄存器快照，总线事务未能捕获。 [ST ES0596 §2.2.17](https://www.st.com/resource/en/errata_sheet/es0596-stm32h7rxx7sxx-device-errata-stmicroelectronics.pdf#page=13)

ART-Pi2 在 BSP 完成 MPU 初始化后、设备初始化前，用区域 6 将 `0x25000000–0x25FFFFFF` 标成 16 MiB 的 Device 区域，禁止访问和执行。RAM 与 Flash 两种启动方式都读回了 `RBAR=0x25000006`、`RASR=0x1005002F`。 [MPU 配置](applications/main.c)

| 验证阶段 | 播放与结果 |
| --- | --- |
| RAM 连续换曲 | 从 TF 卡播放 44.1 kHz 双声道 FLAC 34.967 秒，停止后切到 44.1 kHz 双声道 AAC-LC M4A，播放 155.021 秒后停止，已跑过曲目中段。随后完整播放 4 秒 384 kHz 双声道 WAV。三段均以约 48,015 Hz 输出，测试期间无挂起、无缓冲欠载，YMU765 通信错误为 0。 |
| 用户复测 | 按原顺序从 FLAC 切到 M4A，未再挂起。 |
| 2026-12-09 Flash 重启 | 烧录完整回读匹配，重启后 MPU 防护生效。TF 卡回归使用 `MUSIC_03.vgm`，完整播放后回到待机。见 [PCM 防护版](#2026-12-09-pcm-防护版)。 |

### VGM 兼容性修正

`D:\VGM` 中四首原曲通过 SWD 加载到板上 RAM，快进执行全部 VGM 命令。四首的 YMU765 通信错误均为 0，PAL 的 `MUSIC_03.vgm` 也通过回归。另以原速播放 `cdp_000.vgm` 的前约 12 秒，并在 YMU765 读回旋律声部的载波电平及左右声像。本节记录烧录前的 RAM 验证。

| 文件 | 芯片 | 完成的寄存器写入 |
| --- | --- | ---: |
| `cdp_000.vgm` | YMF262 | 43,495 |
| `cdp_001.vgm` | 双 YM3812 | 60,554 |
| `D - Arcade YM3526.vgm` | YM3526 | 7,360 |
| `note_000.vgm` | YMF262 | 44,670 |

### CY 顶镲双音色试听（RAM）

OPL 的 CY 继续使用 MA-5 波表声部。CY 波形为 0 或 1 且 ch7、ch8 的相位速度接近 1:2 时，选用一段 185 帧的 24 kHz PCM8 循环。曲首的 ch7 相位步进还为零时，CY 自身步进接近新音色基准即可选中该循环。ch7 有效后按两路相位速度判断。该音色按源相位速度调节回放速率，按源算子的 TL、AR、DR、SL、RR 设定起音电平和包络。其他 CY 仍用原 `MUSIC_52` 镲样。音色描述符和采样均位于 MA-5 的 `0x4000–0x5FFF` RAM 窗口。 [OPL 节奏相位参考](https://github.com/nukeykt/Nuked-OPL3/blob/765ec962e473aeb767e4cba74ffdc8f588ffbfe8/opl3.c#L588-L629)

烧录前在 RAM 验证时，实板快进执行了三首原曲的全部事件。`cdp_000.vgm` 的 574 次 CY 和 `cdp_001.vgm` 的 626 次 CY 全部选中新镲样，`MUSIC_52.vgm` 的 32 次全部选用原镲样。三首又分别按原速播放了开头约 8 秒，并读回首击的采样地址、长度、声部控制和包络。YMU765 通信错误为 0。两首 CDP 的开头已试听确认，烧录重启后从 TF 卡点播两首也读回第一击使用新镲样。

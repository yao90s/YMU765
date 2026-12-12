# OPN 与 OPNA 寄存器转译

> 仓库归档版。“本地归档”指原工程的验证材料或构建产物，未随仓库上传。

ART-Pi2 当前 Flash 版识别 VGM 头的 YM2203、YM2608 时钟和 `0x55`、`0x56`、`0x57` 写命令。它沿用 OPL 播放器的 TF 卡分块读取和 44.1 kHz 时间基准，STM32 转译寄存器，YMU765 发声。 [当前 Flash 版](../README.md#当前-flash-版) · [VGM 命令表](https://fileformats.org/audio/midi-tracker/vgm/commands/) · [YM2608 应用手册](https://quarter-dev.info/archives/yamaha/YM2608_Applicatin_Manual.pdf) · [播放器源码](../applications/music_vgm.c)

| 声源 | 实现 |
| --- | --- |
| FM | YM2203 三轨，YM2608 六轨。转译 FNUM／BLOCK、倍频、失谐、反馈、总电平、包络和按键，YM2608 还转译左右声像。算法 5 使用两个 MA-5 FM 槽实现三条调制支路，OPNA 算法 6 的 10:11 倍频支路和 13 倍直达载波分别用独立 FM 槽补偿。算法 2／3 仍使用近似连接。 |
| 第 3 通道分频 | 按原算法区分载波与调制算子。载波保持各自的音高，调制频率按 MA-5 可用倍频近似。 |
| SSG | 三路波表方波、共享噪声及共享包络。方波与噪声同时打开时使用门控波表，包络随播放时序更新。PCM8 波表幅度参数为 ±81。 |
| OPNA 节奏 | 六路均使用 MA-5 波表。边鼓读取波表 RAM 中的 PC-98 YM2608 样本，其余五路使用 ROM，转译节奏电平、左右声像和强制消音。 |
| OPNA ADPCM-B | 从 VGM `0x81` 数据块或 S98 寄存器写入装入 Delta-T 采样。转译起止地址、循环和复位，按曲目时基更新 Delta-N 速率、音量和左右声像。 |

ADPCM CPU 直送、录音、硬件 LFO、CSM 定时器触发、FM 算子 SSG-EG 和双芯片暂未支持。 [MA-5 音色手册](https://manuals.plus/m/66bfe529849a714a1d213edf827619a5c58de8170e50de271d0a9ea7e8cb2892.pdf#page=62) · [转译代码](../applications/opnma5.c)

## S98 与 ADPCM-B

S98 按文件头的时基解释单步与变长等待命令，再把寄存器事件送进共用的转译器。YM2608 的扩展端口 `0x100` 选择外部 RAM 写入模式，`0x108` 逐字节写入采样，地址按起始、结束和限制寄存器推进。STM32 解码后向 YMU765 的左右 PCM 流声部上传 PCM16。集中在曲头的采样写入先于播放计时，较大的采样库使用 512 KiB PSRAM 备用堆。 [S98 播放入口](../README.md#opn-与-opna-硬件转译) · [Delta-T 实现](../applications/opna_adpcm.c)

2026-12-12 的 Flash 版重启后从 TF 卡完整播放 `Sample_05 (OPNA+ADPCM).s98`，处理 422,510 次寄存器写入，238.680 秒后回到待机。YMU765 通信错误为 0。6 首含 ADPCM-B 的样曲在 PC 仿真中与等价 VGM 数据块生成相同的双声道 PCM 校验值。 [Flash 验证](../build/s98-flash-playback.log)

## Feel So Good 的 FM 鼓音补偿

`/sdcard/opna/ed3/09 Feel So Good.vgm` 中最明显的差异来自 FM2 的算法 6 鼓音，第一次约在 0.50 秒。MA-5 的倍频 10 和 11 为同一档。新版在普通 OPNA 算法 6 的 10:11 调制支路使用独立 FM 槽，以 1.10 倍的槽音高还原载波倍频，调制算子用 9 倍档近似原倍频。另外两个直接载波继续使用原基准音高。FM3 独立频率模式继续使用既有转译，切换时会清理另一模式使用的槽。 [转译代码](../applications/opnma5.c)

实板试听用 26% 播放音量录制。起音频带占比差之和的中位数从 78.8 降至 11.4 个百分点，鼓尾仍长于 YM2608 软件参考。2026-12-11 烧录沿用了确认过的 RAM 试听音色。主机对照上一版验证 175 个文件的内存和流式播放，返回值、时长、写入数、采样率和 PCM 传输计数均一致。 混音 A/B录音（本地归档） · FM2 对照录音（本地归档） · [频带测量](../../output/feel-so-good/FM2-measurements.csv) · [寄存器检查](../../output/feel-so-good/register-check.log) · [逐曲回归](../../output/feel-so-good/flash-host-regression.csv)

复位后从外部 Flash 启动，完整播放 TF 卡上的《Feel So Good》75.620 秒，以 49,688 Hz 输出，共 32,985 次 VGM 写入，YMU765 通信错误为 0。播放结束后回到待机。 [当时的 Flash 版](../README.md#2026-12-11-feel-so-good-鼓音版) · [点播日志](../build/opna-fm2-feel-flash-playback.log)

## Lodi 的 FM 载波倍频补偿

`/sdcard/opna/ed3/23 Lodi.vgm` 的 FM2 有一套算法 6 音色，约在 0.453 秒首次触发。四个算子的倍频为 10、12、13、8。MA-5 的 13 倍档实际输出 12 倍。新版把第三个算子放到独立 FM 槽，将该槽的基准音高乘 13/12，其他算子保持原基准音高。槽位冲突时优先保留《Feel So Good》已验证的 10:11 补偿。 [转译代码](../applications/opnma5.c)

听过 RAM 版后已确认采用。主机检查验证了槽位分配、补偿音高、按键释放和优先顺序，并比较了 175 个 VGM 的内存及流式播放。返回值、写入数、时长、输出采样率和 PCM 传输计数均与此前的《Feel So Good》Flash 版一致。正式镜像构建为 0 错误、0 警告。 混音 A/B 与分轨录音（本地归档） · [寄存器检查](../../output/lodi/register-check.log) · [逐曲回归](../../output/lodi/next-host-regression.csv)

2026-12-11 烧录后完整读回 384,736 字节，与镜像逐字节一致。ART-Pi2 从外部 Flash 启动并完整播放 TF 卡上的《Lodi》62.296 秒，共 27,577 次 VGM 写入，YMU765 通信错误为 0，播完回到待机。两首 TOM 的试验未纳入本版。 [当时的 Flash 版](../README.md#2026-12-11-lodi-载波补偿版) · [播放日志](../build/opna-lodi-flash-playback.log)

## We Mustn't Be Defeated! 的 FM6 主鼓点

补偿仅用于 `/sdcard/opna/ed4/10 We Mustn't Be Defeated!.vgm`。入口校验文件大小 316,454 字节、YM2608 时钟 7,987,200 Hz、VGM 时长字段 5,107,274 tick 和无 ADPCM-B。转译还匹配 FM6 的算法 6、音高和算子寄存器。目标音色的四个算子倍频为 9、1、10、11。

MA-5 原四算子路由中，关掉或降低反馈对 OP1→OP2 分轨的影响很小。对照试验把同一支路放入独立两算子槽，逐档比较反馈与调制电平。选择 **FB 7、OP1 TL 0**。直接载波 OP3 保持原音高和电平，OP4 保留原先的 11/10 槽音高补偿。该曲的 FM3 未启用分频，借用其空闲槽。若启用 FM3 分频，原声部优先。FM6 的其他鼓点、TOM 和内置节奏参数沿用原版。

这项补偿依赖 TF 卡上的曲目路径，改名、移动文件或播放其他曲目时仍用通用转译。前两项倍频补偿按算子配置识别，不依赖曲名。若要扩大 FM6 这套两算子路由的适用范围，需要先用多首曲子的相近音色验证反馈响应、起音、音量、包络和槽位占用。

以 ymfm 的 YM2608 渲染作参考，比较六个稳定主鼓点的前 70 ms。六段归一化频带占比差的绝对值之和取半，再取六拍中位数，结果从 30.51 降到 12.75 个百分点（约 58%）。3.5–11 kHz 能量占比由 0.35% 恢复到 12.62%，软件参考为 7.83%，新版这一段仍稍强。RAM 混音经实板试听确认后纳入正式版。 [支路扫档](../../output/defeated-fm6-feedback/sweep-measurements.json) · [FM6 六拍测量](../../output/defeated-fm6-feedback/fm6-full-measurements.json) · [寄存器回归](../../output/defeated-fm6-feedback/release-register-check.log)

2026-12-11 写入外部 Flash 并逐字节读回一致。重启后从 TF 卡完整播放 115.811 秒，共 73,324 次 VGM 写入，以 49,688 Hz 输出，YMU765 通信错误为 0，播完回到待机。 [当时的 Flash 版](../README.md#2026-12-11-fm6-主鼓版) · [播放日志](../build/opna-defeated-fm6-flash-playback.log)

## SSG 保留波表合成

SSG 继续使用 MA-5 的 WVT。三路 SSG 共享噪声发生器和音量包络。方波与噪声同时开启时，现有实现按 SSG 的逻辑门控合成波表。纯方波可以用 FM 声部输出，但会占用 OPN／OPNA 四算子音色及 FM3 分频所用的 FM 槽，也无法单靠 FM 反馈重现共享噪声门控。当前版维持原先的波表合成与槽位分配，在 ±101 的试听基线基础上把 PCM8 波表幅度降到 ±81（19.8%）。共享包络和槽增益表沿用原参数。

## Misty Blue 与 ADPCM-B

曲集共 17 首，其中 16 首触发 ADPCM-B。`16 Mikki's House` 仅有一个空的采样块。播放器按块内的目标地址装入稀疏的 256 KiB YM2608 采样空间，以原芯片时钟和 Delta-N 推进解码，再把有符号 PCM16 送入 MA-5 的左右流声部。流声部运行在 MA-5 采样率的一半（约 24.844 kHz），播放器用流读指针校正 VGM 事件计时。有 ADPCM-B 时，SSG 波表共享居中的混音声道，PCM 使用两个各自硬声像的声道。此模式使用较短的 SSG 噪声波表，为两路 PCM 缓冲腾出 2 KiB。当前 Flash 版把解码后的 ADPCM-B 振幅乘以 1.20（约 +1.58 dB）。 [VGM 数据块规范](https://vgmrips.theclassicgamer.net/VGM_Specification) · [YM2608 应用手册](https://quarter-dev.info/archives/yamaha/YM2608_Applicatin_Manual.pdf) · [解码源码](../applications/opna_adpcm.c)

17 首已解包至 TF 卡的 `/sdcard/opna/misty-blue` 并逐字节回读。用 MSH 点播 `music_play "/sdcard/opna/misty-blue/09 Misty Blue.vgm"`，或传入目录 `/sdcard/opna/misty-blue` 按曲序播放。 TF 逐文件回读（本地归档） · [解包方法](#准备文件)

### 主机与 SRAM 验证

主机以文件和内存两种入口跑完曲集，核对了 3,583 次 ADPCM-B 启动命令以及逐曲写入数和时长。另有 156 首 OPN／OPNA 和 4 首 OPL 的回归结果与此前记录一致。 [逐曲回归](../../output/opn-adpcm/host-regression.csv) · [循环、声像及复位测试](../../output/opn-adpcm/decoder-test.log) · Keil 构建日志（本地归档）

调整增益前，将《Broken Beats》前 8 秒的独立 ADPCM-B 输出与 ymfm 的 YM2608 参考比较。按每秒窗口对齐后，两声道的最低波形相关系数为 0.9926，输入 MA-5 前的 RMS 幅度差在 0.3% 以内。 [逐窗口比较](../../output/opn-adpcm/ymfm-decoder-comparison.csv) · [ymfm ADPCM-B 实现](https://github.com/aaronsgiles/ymfm/blob/main/src/ymfm_adpcm.cpp)

实板用同一个 ADPCM-B 采样依次测试左、右和居中。左声像时左路比右路高 21.0 dB，右声像时右路比左路高 20.3 dB，居中时两路相差 0.16 dB。 实录（本地归档） · [左右声道 RMS](../../output/opn-adpcm/tf-adpcm-pan.csv)

SRAM 试听验证使用正常的 MSH 点播入口。校正 PCM 与寄存器时钟后，《Misty Blue》完整播放 172.730 秒。调整声像路由后，《Police》完整播放 49.300 秒，《Misty Blue》试听片段由 `music_stop` 正常停止，YMU765 通信错误均为 0。这轮试验结束时在 SRAM 版待机，当时的 Flash 应用通过读回核对。 标题曲完整播放日志（本地归档） · 声像修正版日志（本地归档） · 标题曲实录片段（本地归档） · 增益调整前的镜像（本地归档）

ADPCM-B 试听增益设为 1.20 倍（+1.58 dB）。独立曲段的 PCM 实测振幅为调前的 1.1998 倍。用 SRAM 试听版复测了隔离采样和《Misty Blue》曲头，YMU765 通信错误均为 0。A/B 录音前段是调前，后段是提升后，两段各 6.5 秒。 试听 A/B（本地归档） · [测量](../../output/opn-adpcm-gain20/measurements.json) · 试听版固件（本地归档）

### ADPCM-B 正式版点播验证

2026-12-10 将试听确认的 1.20 倍增益版烧录到外部 Flash。复位后 383,744 字节读回一致，Bootloader 和相邻扇区通过备份校验。播放器从 `VTOR=0x70000000` 启动，在板端总音量 16% 时通过 MSH 完整播放 TF 卡上的《Broken Beats》。全曲 43.720 秒，处理 4,373 次 VGM 写入，以 49,688 Hz 输出，YMU765 通信错误为 0，播完回到待机。 [Flash 版记录](../README.md#当前-flash-版) · 已烧录镜像（本地归档） · [实板点播日志](../build/opn-adpcm-gain20-flash-playback.log)

## 准备文件

初版验证时将三首样曲写入 TF 卡的 `/sdcard/opn-demo`，并做了逐字节回读。音色修正版可直接点播这些样曲，以及 `/sdcard/opna` 下已解包的曲目。 [当前 Flash 版](../README.md#当前-flash-版) · 样曲写入记录（本地归档）

| TF 卡文件名 | 原曲 | 芯片 |
| --- | --- | --- |
| `pm2-monster.vgm` | Princess Maker 2 — Monster Encounter (Warning) | YM2203 |
| `white-witch-monster.vgm` | The Legend of Heroes III – White Witch — Monster Appearance | YM2608 |
| `vermillion-lava.vgm` | The Legend of Heroes IV – A Tear of Vermilion — Lava Zone | YM2608 |

在串口 MSH 下运行 `music_list /sdcard/opn-demo` 查看曲目。用 `music_play /sdcard/opn-demo/pm2-monster.vgm` 点播第一首，或用 `music_play /sdcard/opn-demo` 按目录播放。用 `music_stop` 停止。

TF 卡上已有完整曲集时，可用 `music_play "/sdcard/opna/pm2/03 Opening 2.vgm"` 或 `music_play "/sdcard/opna/ed4/09 Stepping Lightly.vgm"` 点播对照曲。带空格的路径用双引号括起。

添加其他曲目时，在 YMU765 工作区根目录运行以下 PowerShell 命令。脚本保留游戏子目录和曲目名，并验证输出确实是 VGM。可把转换好的曲目复制到 TF 卡。

```powershell
python YMU765_ART_PI2/tools/vgz_unpack.py OPNA_VGM tmp/opna-vgm
```

## 初版验证

主机用实际播放解析器和 MA-5 总线模拟跑完 156 首，合计 4,689,972 次写入。用独立命令扫描逐一核对寄存器写入数和曲目时长。另回归 `CDP_000`、`CDP_001`、`MUSIC_03` 和 `MUSIC_09`，写入数和时长一致。Keil 标准镜像构建为 0 错误、0 警告。 逐曲验证（本地归档） · 构建日志（本地归档）

| 曲集 | 芯片 | 首数 |
| --- | --- | ---: |
| Princess Maker 2 | YM2203 | 38 |
| The Legend of Heroes III – White Witch | YM2608 | 63 |
| The Legend of Heroes IV – A Tear of Vermilion | YM2608 | 55 |

ART-Pi2 在 SRAM 试验版上按原速播放下列三首曲目的前约 11 秒，并静音快进执行三首的完整事件流。两个测试均为 0 次 YMU765 通信错误。合成测试还读回了 YM2608 第二组 FM、SSG 方波和内置节奏对应的 MA-5 槽。按 49,688 Hz 时钟和寄存器值换算，FM 约 439.7 Hz，SSG 方波约 438.6 Hz。频率由寄存器换算得出，音色尚未做实录对照。测试后复位回军鼓修复版 Flash，并逐字节核对原镜像。 SRAM 实板日志（本地归档）

| 实板曲目 | 芯片 | 完整流写入 | 曲目时长 |
| --- | --- | ---: | ---: |
| Monster Encounter (Warning) | YM2203 | 12,833 | 27.455 秒 |
| Monster Appearance | YM2608 | 24,415 | 50.106 秒 |
| Lava Zone | YM2608 | 24,599 | 60.606 秒 |

烧录后从外部 Flash 启动，在正常播放器中从 TF 卡完整播完 `pm2-monster.vgm` 和 `white-witch-monster.vgm`。分别执行 12,833 和 24,415 次寄存器写入，YMU765 通信错误均为 0，播放器均回到待机。 Flash 点播日志（本地归档）

## SSG 电平与波表鼓组调整

后续 SRAM 试验把 SSG 波形幅度从 ±72 提到 ±112，并调整 32 档音量表。SSG 音量满档由 `0x48` 提到 `0x7C`。同一板端音量和录音输入下，从 TF 卡播放同一片段，分别录混音、独立 FM 和独立 SSG。两首的 FM RMS 变化均小于 0.1 dB，混音录音未削顶。A/B 前段为原版，后段为调整版。 Princess Maker 2 A/B（本地归档） · 白发魔女 A/B（本地归档） · 分轨测量（本地归档）

| 曲目 | 调整前 SSG 相对 FM | 调整后 SSG 相对 FM |
| --- | ---: | ---: |
| Princess Maker 2 – Monster Encounter (Warning) | −18.2 dB | −7.3 dB |
| White Witch – Monster Appearance | −17.4 dB | −6.7 dB |

这一阶段将 OPNA 六路均映射到 MA-5 内置波表鼓，保留原曲的力度、左右声像和强制消音。原 ROM 侧击键 37 对应 FM 音色，当时用波表木棒声近似边鼓。实板逐击读回了六个波表槽的音色地址和开键状态，并录下了无削顶的六路单击。 合成测试读回（本地归档） · 六路波表鼓实录（本地归档）

| OPNA 节奏 | 当时的 MA-5 波表鼓键 | 波表速率 |
| --- | ---: | ---: |
| 底鼓 | 36 | 12,000 Hz |
| 军鼓 | 38 | 19,000 Hz |
| 顶镲 | 51 | 16,000 Hz |
| 踩镲 | 42 | 15,000 Hz |
| 通鼓 | 45 | 12,500 Hz |
| 边鼓 | 31 | 16,000 Hz |

这轮 SRAM 调整用主机总线仿真回归了原 156 首 OPN／OPNA 和 4 首 OPL 样例，Keil 构建为 0 错误、0 警告。测试结束时复位到当时的 OPN／OPNA 初版。 主机回归（本地归档） · 调整版构建日志（本地归档）

## Opening 2 对照与 SSG 噪声修正

以 TF 卡上的 `/sdcard/opna/pm2/03 Opening 2.vgm` 为主样本。开头约 0.6–6.0 秒用于比较 FM 与 SSG 的 RMS，约 68.35 秒起的段落用于检查噪声。两版均从同一块 ART-Pi2 的 SRAM 运行，板端音量设为 16%，使用同一 Windows 麦克风输入。软件参考用 ymfm 的独立声部，并采用 PC-98 资料中的 OPN 30%／OPNA 25% SSG 混音系数。参考值会随所选原机混音比例变化。 测量数据（本地归档） · [ymfm SSG 实现](https://github.com/aaronsgiles/ymfm/blob/7c14828549bcfc0fde5347aa32518eb25386d68b/src/ymfm_ssg.cpp) · [PC-98 混音系数](https://github.com/yuuqilin/RetroJapSound#relative-ssg-to-fm-volume-ratio)

| 曲目 | 上一 SRAM 版 SSG 相对 FM | 本版 SSG 相对 FM | 软件参考 |
| --- | ---: | ---: | ---: |
| Princess Maker 2 — Opening 2 | −8.3 dB | −5.5 dB | −5.0 dB |
| Princess Maker 2 — Monster Encounter (Warning) | −7.3 dB | −5.5 dB | −9.3 dB |
| A Tear of Vermilion — Stepping Lightly | −13.6 dB | −8.4 dB | −1.0 dB |

SSG 波表满幅从 ±112 调到 ±124，FM 起音电平分别设为 OPN `0x40` 和 OPNA `0x38`。另按原芯片行为合并了 OPNA 两个寄存器组的普通 FM 频率高位锁存，第三通道分频仍使用独立锁存。 [转译代码](../applications/opnma5.c) · 寄存器行为验证（本地归档）

纯噪声声部共用一条长噪声波表，原芯片周期 0 与 1 等价。高速噪声通过每个样本平均多个 LFSR 步进，以保留周期 0／1、2 和较慢档位的差别。同时启用方波与噪声的声部写入方波与噪声相与的波表。受 MA-5 波表容量限制，混合波表按有限长度循环，并各自起相。 Opening 2 开头 A/B（本地归档） · 约 68 秒的独立 SSG A/B（本地归档）

`Monster Encounter` 覆盖 OPN 的方波加噪声，`Stepping Lightly` 覆盖 OPNA 纯噪声，`Monster Appearance` 用于复核六路波表鼓的混音。三首的实板片段均为 0 次 YMU765 通信错误。该轮调整后，`Stepping Lightly` 的 FM 仍比软件参考更强，`Monster Encounter` 的 SSG 比参考更突出。随后以这两首继续对照 FM 音色、算法和包络。 Monster Encounter A/B（本地归档） · Stepping Lightly A/B（本地归档）

`Part-time Job` 覆盖随包络变化的门控噪声。10% 板端音量时，两版在电脑麦克风输入都有少量削顶样本，降至 6% 后两版的同一片段均无削顶。新版 10% 的独立 SSG 比 FM 高 7.0 dB，说明曲目之间还需分别检查声部与包络。 分轨与削顶测量（本地归档）

主机回归通过 156 首 OPN／OPNA 和 4 首 OPL 样例，写入数和时长与上一版相同。Keil 标准镜像构建为 0 错误、0 警告。实板测试后复位到原 Flash 试验版，并逐字节核对了原应用镜像。 逐曲回归（本地归档） · 标准镜像构建日志（本地归档） · Flash 核对（本地归档）

## Stepping Lightly 分轨与 FM 修正

对 `/sdcard/opna/ed4/09 Stepping Lightly.vgm` 的六个 FM 声道逐个录音。曲首约 0.6–6.0 秒以算法 6 为主。上一版把 OPN 的 TL 除以二再写入 MA-5，实板单音测试显示 MA-5 每增加 8 档约衰减 6 dB，与 OPN 每档 0.75 dB 一致。新版直接保留 TL 步距，超过 MA-5 六位 TL 范围的值取 63。单音探针也确认了 MA-5 算法 7 的三个直接输出。新版让 OPN 算法 5／6 的第一个算子进入调制支路，并保留它对第二个算子的调制。算法 5 的另外两路仍用直接载波近似。 单音测量（本地归档） · [YM2608 手册的 TL 规格](https://manualmachine.com/yamaha/ym2608/5410883-user-manual/) · [MA-5 音色手册](https://manuals.plus/m/66bfe529849a714a1d213edf827619a5c58de8170e50de271d0a9ea7e8cb2892.pdf#page=62)

以 A4 和最低速率键跟踪设置比较达到稳态半幅的时间。OPN AR 8 原来映到 MA-5 AR 4，约 135 ms，新版映到 AR 3，约 275 ms，YM2608 软件参考约 375 ms。OPN AR 12 的实板起音由约 25 ms 调到约 70 ms，软件参考约 95 ms。衰减、维持和释放仍受两颗芯片包络分辨率及键跟踪差异影响。 起音扫描（本地归档） · [转译代码](../applications/opnma5.c)

修正 TL 后，重新设置按键电平为 OPN `0x70`、OPNA `0x48`。同一板端 16% 音量与录音输入下，`Stepping Lightly` 的六个 FM 声道分别降低约 6–10 dB，独立 SSG 约为 −29.4 dBFS。下表为独立 SSG 相对独立 FM 的 RMS。软件参考沿用上节的 PC-98 混音系数。 分轨与测量（本地归档）

| 曲目 | 上一 SRAM 版 | 本版 SRAM | 软件参考 |
| --- | ---: | ---: | ---: |
| A Tear of Vermilion — Stepping Lightly | −8.4 dB | −0.9 dB | −1.0 dB |
| Princess Maker 2 — Opening 2 | −5.5 dB | −5.4 dB | −5.0 dB |
| Princess Maker 2 — Monster Encounter (Warning) | −5.5 dB | −6.2 dB | −9.3 dB |
| White Witch — Monster Appearance | — | ＋4.8 dB | ＋0.4 dB |

`Monster Appearance` 同时录了含波表鼓的混音。表中分轨数值只比较 FM 和 SSG，这首的 SSG 仍比软件参考更强。

A/B 前段是上次 SRAM 版，后段是本版。两段实录采用同一增益。 Stepping Lightly 混音（本地归档） · Stepping Lightly 独立 FM（本地归档） · Opening 2 混音（本地归档）

主机回归通过 156 首 OPN／OPNA 与 4 首 OPL，写入数和时长与前版一致。标准镜像以 Keil 构建，0 错误、0 警告。实板复测后复位到原 Flash 应用，并逐字节核对了 373,152 字节。 逐曲回归（本地归档） · 寄存器行为验证（本地归档） · 实板日志（本地归档） · 标准镜像构建日志（本地归档）

## FM 音色与持续音符

算法 5 现在用两个 MA-5 FM 槽实现三条调制支路。主槽驱动两个载波，追加槽驱动第三个，两槽共享原声道的音高和声像。六个 OPNA 声道可同时用算法 5。FM3 独立频率模式按原算法区分载波与调制算子，将可拆分的支路分别送到 MA-5。载波保持各自的音高，调制算子使用最接近的可用倍频。算法 2／3 仍在最终载波前一级合并调制信号，MA-5 的连接图缺少原 OPN 的末级双输入。 [转译源码](../applications/opnma5.c) · [原 OPN 算法](https://github.com/aaronsgiles/ymfm/blob/7c14828549bcfc0fde5347aa32518eb25386d68b/src/ymfm_fm.ipp) · 寄存器行为验证（本地归档）

按 A4 单音校正了衰减、维持和释音速率，并按每个算子的 OPN 键码计算音高对包络速度的影响。以衰减到约 −12 dB 为例，OPN DR 16 的旧实板映射约 35 ms，新映射约 60 ms，YM2608 参考约 75 ms。反馈 0–7 档的单音谐波分布与参考接近，继续使用原数值。实测也确认 MA-5 的 MULT 10／11、12／13、14／15 分别共用倍频。独立 FM3 载波可以在基础频率上补偿，任意四算子组合仍受倍频档位约束。 包络测量（本地归档） · 反馈和倍频测量（本地归档） · [MA-5 音色手册](https://manuals.plus/m/66bfe529849a714a1d213edf827619a5c58de8170e50de271d0a9ea7e8cb2892.pdf#page=62)

实板确认音色 RAM 在开键时锁存。新版把紧邻开键的短写入合并后锁存，最长合并窗口为 24 个 VGM 样本，约 0.54 ms。持续音符的载波总电平变化通过实时槽音量跟随，各载波变化不一致时按合计幅度近似，调制参数和包络数据在下次开键时应用。这样持续扫动 TL 时仍可保持原包络。 锁存与实时音量测量（本地归档）

分轨实录用同一板端 16% 音量和同一 ADC。将 FM 片段的频带能量归一化，再与 ymfm 参考比较。下表列出各频带能量占比的绝对差之和，越小表示总体频带分布越接近。 分轨与测量（本地归档）

| 曲目 | 上一 SRAM 版 | 本版 SRAM |
| --- | ---: | ---: |
| Princess Maker 2 — Opening 2 | 31.6 个百分点 | 6.9 个百分点 |
| White Witch — Monster Appearance | 21.6 个百分点 | 7.2 个百分点 |
| A Tear of Vermilion — Stepping Lightly | 30.5 个百分点 | 25.0 个百分点 |

`Stepping Lightly` 的 SSG 约低于 FM 1.5 dB，软件参考约低 1.0 dB。 `Monster Appearance` 的 SSG 仍高于 FM 约 3.9 dB，软件参考约高 0.4 dB。A/B 前段是上次 SRAM 版，后段是本版。 Opening 2 混音（本地归档） · Monster Appearance 独立 FM（本地归档） · Stepping Lightly 混音（本地归档） · A Tear of Vermilion ~memoria~ 独立 FM（本地归档）

主机回归涵盖 156 首 OPN／OPNA 与 4 首 OPL，写入数和时长与上一版一致。标准镜像以 Keil 构建，0 错误、0 警告。定稿在 SRAM 复测了 `Opening 2` 与 `A Tear of Vermilion ~memoria~`，复位后逐字节核对了原 Flash 应用。 逐曲回归（本地归档） · 四曲实板日志（本地归档） · 定稿实板复测（本地归档） · 构建日志（本地归档）

## FM 音色修正版的 Flash 点播验证

2026-12-10 将 FM 音色修正版写入 ART-Pi2 外部 Flash。复位后读回全部 376,896 字节，确认 `VTOR=0x70000000`，并通过正常串口点播入口执行下表。四项均以 49,688 Hz 输出，YMU765 通信错误为 0，播放器均回到待机。 [镜像与烧录记录](../README.md#2026-12-10-opnopna-音色修正版) · 串口与读回日志（本地归档） · 结构化结果（本地归档）

| TF 卡曲目 | 结果 | 播放时间 | 寄存器写入 |
| --- | --- | ---: | ---: |
| `/sdcard/opna/pm2/03 Opening 2.vgm` | 完整播放，覆盖后段 SSG 噪声 | 101.175 秒 | 46,776 |
| `/sdcard/opna/ed4/09 Stepping Lightly.vgm` | 完整播放 | 69.806 秒 | 26,965 |
| `/sdcard/VGM/cdp_000.vgm` | 曲头回归，随后主动停止 | 12.987 秒 | 1,840 |
| `/sdcard/pal/MUSIC_03.vgm` | 完整播放 | 3.185 秒 | 667 |

## OPNA 低电平鼓声修复

曲库的 118 首 YM2608 VGM 中有 60 首使用内置节奏。旧版把 YM2608 的线性响度直接写成 MA-5 波表槽音量。MA-5 槽音量的输出近似平方关系，于是旧版把有声像的 3,586 个鼓点直接量化为零，其中 3,458 个是踩镲。修正版按 OPNA 总衰减和各乐器衰减换算波表音量，合计衰减达到原芯片静音阈值时输出静音。这一阶段沿用六路 MA-5 ROM 鼓键和速率。 逐曲节奏扫描（本地归档） · [YM2608 节奏寄存器](https://manualmachine.com/yamaha/ym2608/5410883-user-manual/) · [ymfm 节奏电平计算](https://github.com/aaronsgiles/ymfm/blob/7c14828549bcfc0fde5347aa32518eb25386d68b/src/ymfm_adpcm.cpp#L207)

《Stepping Lightly》的首个底鼓在约 2.767 秒开键，约 0.3 ms 后才写入乐器电平。修正版保留静音开键，写入总音量或乐器音量与声像时实时更新正在播放的波表槽。实板已验证静音开键后恢复音量可接续同一个鼓样。 波表槽与寄存器测试（本地归档） · 静音开键 A/B（本地归档）

六路低电平单击采用与《Stepping Lightly》部分踩镲相当的合计衰减 43。旧版六次均落到静音档，修正版均可从实录中检出对应波形。另从原曲隔离鼓轨，对照了《Stepping Lightly》《Monster Appearance》和《Lava Zone》。A/B 前段是已烧录版，后段是 SRAM 修正版。 六路低电平 A/B（本地归档） · Stepping Lightly 鼓轨 A/B（本地归档） · Monster Appearance 混音 A/B（本地归档） · 实板测量（本地归档）

标准构建为 0 错误、0 警告。156 首 OPN／OPNA 和 4 首 OPL 主机回归的写入数与时长一致，实板片段均为 0 次 YMU765 通信错误。测试结束后复位并逐字节核对了原 Flash 应用。 逐曲回归（本地归档） · 实板日志（本地归档） · 标准构建日志（本地归档）

## Ai wa kirameki no naka ni 鼓点与 SSG 复核

`/sdcard/opna/ed3/03 Ai wa kirameki no naka ni.vgm` 全曲共有 429 个 OPNA 内置节奏开键，开头只有低电平的顶镲。第一个顶镲在 0.614 秒，军鼓在约 17.872 秒进入，底鼓在约 18.764 秒进入。开头连续的打击声有一部分来自 SSG 第三声道的噪声。WVT 沿用上一轮弱鼓修复，并按实板采样电平补偿 ROM 顶镲偏轻的问题。 原曲 WVT 开头 A/B（本地归档） · 后段鼓轨 A/B（本地归档）

原曲开头的两路 SSG 方波大量使用音量 7 和 8。将 MA-5 的槽电平响应纳入换算后，701 Hz 单音从音量 7 到 10 的实测差由 15.0 dB 降到 9.9 dB，ymfm 的原芯片参考为 8.9 dB。在 247–1872 Hz 的 11 点等音量扫频中，使用可容纳的最长方波后，基频幅度的最大差从 0.84 dB 降到 0.31 dB。保留原曲的音量变化及微量失谐。 [SSG 音量参考](https://github.com/aaronsgiles/ymfm/blob/7c14828549bcfc0fde5347aa32518eb25386d68b/src/ymfm_ssg.cpp#L170) · 分轨与扫频测量（本地归档） · SSG 方波 A/B（本地归档） · 混音 A/B（本地归档）

同一录音条件下，旧版与本轮的独立 SSG 实录对照显示，《Opening 2》开头的 RMS 上升约 1.5 dB，《Stepping Lightly》开头下降约 0.5 dB。 回归分轨测量（本地归档）

A/B 前段为当时的 Flash FM 音色修正版，后段为本轮 SRAM 修正版。TF 卡上的指定文件已只读核对，全部 57,641 字节与曲库原档解包一致。定稿构建为 0 错误、0 警告，156 首 OPN／OPNA 和 4 首 OPL 的主机回归通过。 TF 文件回读（本地归档） · 逐曲回归（本地归档） · 寄存器测试（本地归档） · 构建日志（本地归档）

## The Village Where They Arrived One Day 鼓组与混音

`/sdcard/opna/ed4/08 The Village Where They Arrived One Day.vgm` 使用全部六路 OPNA 节奏，共 669 次乐器开键。第一组底鼓、顶镲和踩镲在约 9.61 秒，约 19.21 秒再有一记顶镲。约 52.62 秒起可对照连续的军鼓，建议用这一段比较混音。

在原曲约 50–62 秒的同电平对照中，板上 Flash 版的独立鼓轨接近录音底噪。上一轮 SRAM 版已经恢复鼓轨，但实测 RMS 仍比单独录下的伴奏低 17.3 dB。本轮提高了鼓组在混音中的电平，并对较轻的 ROM 顶镲与闭镲作额外补偿。同一片段的鼓轨相对伴奏为 −11.2 dB，所比较的混音区间无录音削顶。按原曲常用电平逐击测试，六个波表声部均录到了对应鼓样。 村庄曲混音 A/B（本地归档） · 独立 WVT A/B（本地归档） · 六路单击（本地归档） · 分轨测量（本地归档）

A/B 前段为 Flash 版，后段为本轮 SRAM 版，采用同一录音增益。主机回归通过 156 首 OPN／OPNA 和 4 首 OPL，VGM 写入数、播放时长和声部开键数均与上轮一致。 实板日志（本地归档） · 逐曲回归（本地归档） · 构建日志（本地归档）

TF 卡文件的 118,122 字节已只读核对，与曲库原档解包一致。测试版留在 SRAM，TF 播放器处于待机。Flash 应用已逐字节核对，复位后仍启动原版。 TF 核对与待机日志（本地归档）

## 白发魔女 OPNA 边鼓音色修复

两首曲子触发的是 YM2608 的 RIM（端口 0，寄存器 `0x10` 位 5）。旧版用 MA-5 ROM 波表键 31（Sticks）近似。上次鼓组电平调整保留在本版。 [RIM 映射源码](../applications/opnma5.c)

| TF 卡曲目 | RIM 开键 | SD 军鼓开键 | 首次 RIM |
| --- | ---: | ---: | ---: |
| `13 Afternoon on the Beach.vgm` | 92 | 0 | 0.561 秒 |
| `33 Tell Us A Mysterious Story [Utility].vgm` | 38 | 0 | 4.786 秒 |

将提供的 PC-98 YM2608 边鼓样本降采样为 22,050 Hz 的有符号 PCM8，保留约 57.5 ms 的完整波形。MA-5 通过波表 RAM 一次性播放，采样末端有两个静音字节。转译沿用原曲的节奏电平、左右声像和强制消音。其余五路鼓继续使用原有 ROM 波表。 采样数据与来源校验（本地归档） · 波表槽与寄存器检查（本地归档）

两首各录制开头 7 秒，采集独立 RIM 和完整混音。在五个对照鼓点中，录音与参考样本的绝对归一化波形相关系数从旧版的 0.18–0.20 提高到 0.94–0.97，瞬态峰值相对旧版的变化小于 0.6 dB，混音对照区间无削顶。A/B 前段为旧木棒鼓，后段为新边鼓，两段录音增益相同。 Afternoon on the Beach 独立 RIM（本地归档） · Tell Us A Mysterious Story 独立 RIM（本地归档） · Afternoon on the Beach 混音（本地归档） · Tell Us A Mysterious Story 混音（本地归档） · 测量数据（本地归档）

标准镜像构建为 0 错误、0 警告。156 首 OPN／OPNA 和 4 首 OPL 主机回归的写入数、时长和开键数与上版一致，两首实板片段的 YMU765 通信错误均为 0。 构建日志（本地归档） · 逐曲回归（本地归档） · 板端录音日志（本地归档）

SRAM 试听阶段只读核对了 TF 卡两首文件的 127,333 和 71,730 字节，均与曲库原档解包一致。用户在板上确认两首的边鼓音色正常。 试听前 TF 核对与待机日志（本地归档）

在 ART-Pi2 的 MSH 串口中分别用以下命令点播。

```text
music_play "/sdcard/opna/ed3/13 Afternoon on the Beach.vgm"
music_play "/sdcard/opna/ed3/33 Tell Us A Mysterious Story [Utility].vgm"
```

## 边鼓修正版的 Flash 点播验证

2026-12-10 将用户试听确认的 OPNA 边鼓修正版写入 ART-Pi2 外部 Flash。复位后读回全部 378,880 字节，确认从 `VTOR=0x70000000` 启动且 TF 卡挂载成功。下列曲目经正常串口点播入口完整播放，每首输出 49,688 Hz，YMU765 通信错误为 0，播放器均回到待机。点播结束后再次核对镜像并恢复测试前的音量。 [镜像和备份](../README.md#2026-12-10-opna-边鼓修正版) · 串口与读回日志（本地归档） · 结构化结果（本地归档）

| TF 卡曲目 | 播放时间 | 寄存器写入 |
| --- | ---: | ---: |
| `/sdcard/opna/ed3/13 Afternoon on the Beach.vgm` | 74.230 秒 | 29,983 |
| `/sdcard/opna/ed3/33 Tell Us A Mysterious Story [Utility].vgm` | 95.909 秒 | 16,797 |
| `/sdcard/pal/MUSIC_03.vgm` | 3.185 秒 | 667 |

## SSG 整体音量三轮调整

以 OPNA 边鼓修正版的 SSG 波表幅度 ±124 为起点。试听依次要求在上一版基础上下调约 5%、5% 和 10%。三轮均在 SRAM 验证，用相同板端音量和录音增益测量独立方波、独立噪声及两者混合时的 RMS 振幅。下表中的实测降幅以各轮的上一版为基准。

| 阶段 | 相对上一版的目标 | PCM8 波表幅度参数 | 方波 RMS 降幅 | 噪声 RMS 降幅 | 混合波形 RMS 降幅 | 实板记录 |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| 边鼓修正版 | — | ±124 | — | — | — | [烧录记录](../README.md#2026-12-10-opna-边鼓修正版) |
| 第一轮试听 | 5% | ±118 | 4.81% | 4.75% | 4.74% | 混音 A/B（本地归档） · 测量数据（本地归档） |
| 第二轮试听 | 再降 5% | ±112 | 4.80% | 4.62% | 4.86% | 混音 A/B（本地归档） · 测量数据（本地归档） |
| 第三轮试听，最终采用 | 再降 10% | **±101** | 9.49% | 9.82% | 9.51% | 混音 A/B（本地归档） · 测量数据（本地归档） |

第三轮电平版的 `SSG_PCM_LEVEL = 101` 用于生成三类 PCM8 波表。共享噪声槽的增益上限为 `SSG_MAX_GAIN = 0x7C`，SSG 固定音量和包络电平共用 32 档槽增益表。相对 ±124 基线，波表幅度参数累计下降 18.55%，三类波形的实测 RMS 振幅累计下降约 18.0%～18.1%。《Opening 2》混音 A/B 的前段为各轮上一版，后段为本轮调整版，所对比的片段均无削顶。 [SSG 转译源码](../applications/opnma5.c)

## SSG 第三轮电平版的 Flash 点播验证

2026-12-10 将第三轮试听确认的 SSG 电平版写入 `0x70000000` 起的应用区。复位后完整回读 378,880 字节，与烧录镜像逐字节一致。内部 Bootloader 和相邻扇区均与烧录前备份一致。 构建日志（本地归档） · 烧录日志（本地归档） · [镜像 SHA-256 与备份](../README.md#2026-12-10-ssg-第三轮电平版)

播放器从 `VTOR=0x70000000` 启动，经 SWD 调用 MSH 点播入口完整播放下列 TF 卡曲目。两首均以 49,688 Hz 输出，YMU765 通信错误均为 0，播放器均回到待机。 点播日志（本地归档）

| TF 卡曲目 | 播放时间 | 寄存器写入 |
| --- | ---: | ---: |
| `/sdcard/opn-demo/pm2-monster.vgm` | 27.456 秒 | 12,833 |
| `/sdcard/opna/ed3/13 Afternoon on the Beach.vgm` | 74.230 秒 | 29,983 |

# YMU765（Yamaha MA-5）逆向资料与 ART-Pi2 驱动

简体中文 · [English](README.en.md)

本仓库以 **ART-Pi2（STM32H7R7）** 为维护平台，汇总 YMU765 总线、寄存器和发声实验，以及 TF 卡播放器的转译实现。早期 STM32F407 试验数据保留在逆向报告中。

整套工程使用 AI 大模型辅助制作，涵盖逆向分析、驱动与播放器实现、测试工具和文档整理。项目由 [yao90s](https://github.com/yao90s) 维护，实板验证结果见下方记录。

## 阅读入口

| 资料 | 内容 |
| --- | --- |
| [ART-Pi2 使用说明](YMU765_ART_PI2/README.md) | 接线、14.31 MHz 时钟配置、TF 卡点播和当前 Flash 版。 |
| [非官方编程手册（PDF）](output/pdf/YMU765_非官方编程手册.pdf) · [Markdown](docs/YMU765_非官方编程手册.md) · 英文 [PDF](output/pdf/YMU765_Programming_Manual_EN.pdf) / [Markdown](docs/YMU765_Programming_Manual_EN.md) | 寄存器速查、发包示例和上板排错。 |
| [SGH-D500 逆向分析](docs/D500_YMU765_逆向分析报告.md) | 原理图线索、总线协议、初始化顺序和早期实板记录。 |
| [OPN／OPNA 转译](YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md) · [OPL 鼓通道](YMU765_ART_PI2/doc/OPL鼓通道转译修改建议.md) | FM、波表、节奏与 YM2608 ADPCM-B 的实现和边界。 |
| [AL／HV 实板验证](YMU765_ART_PI2/doc/AL与HV实板验证.md) · [ADPCM-B 验证数据](output/opn-adpcm/) | 滤波包络、语音参数、主机回归与实板测量。 |

当前 ART-Pi2 Flash 版支持从 TF 卡直接播放 S98，包含 OPNA 的 ADPCM-B 采样。复位后完整播放 `Sample_05 (OPNA+ADPCM).s98`，历时 238.680 秒，共 422,510 次写入，YMU765 通信错误为 0。 [当前 Flash 版](YMU765_ART_PI2/README.md#当前-flash-版) · [S98 播放与验证](YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md#s98-与-adpcm-b)

2026-12-11 版加入《We Mustn't Be Defeated!》的 FM6 主鼓点补偿，保留《Feel So Good》的 10:11 倍频和《Lodi》的 13 倍载波补偿。SSG 继续使用 WVT，波表幅度从 ±101 降至 ±81（约 20%），共享噪声、方波门控和包络不变。重启后从 TF 卡完整播放 115.811 秒，共 73,324 次 VGM 写入，以 49,688 Hz 输出，YMU765 通信错误为 0，播完回到待机。 [FM6 Flash 版](YMU765_ART_PI2/README.md#2026-12-11-fm6-主鼓版) · [FM6 补偿与测量](YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md#we-mustnt-be-defeated-的-fm6-主鼓点)

《Misty Blue》的 OPNA ADPCM-B 由 STM32 解码，再用 YMU765 播放双声道 PCM16。留档 Flash 版的增益为 **1.20 倍**。《Broken Beats》从 TF 卡完整播放 43.720 秒，处理 4,373 次 VGM 写入，YMU765 通信错误为 0。[Flash 验证摘要](YMU765_ART_PI2/build/opn-adpcm-gain20-flash-playback.log)

## 实物照片

| ART-Pi2 与音源模块接线 | YMU765 音源模块特写 |
| :---: | :---: |
| [![ART-Pi2 与 YMU765 音源模块通过排线连接](docs/photos/art-pi2-ymu765-setup.jpg)](docs/photos/art-pi2-ymu765-setup.jpg) | [![音源模块 PCB 上的 YMU765 芯片与外围元件](docs/photos/ymu765-module-closeup.jpg)](docs/photos/ymu765-module-closeup.jpg) |

## 归档范围

仓库含手册、逆向分析、ART-Pi2 核心源码和验证数据。原厂固件、第三方软件包、ROM／Flash 镜像、曲目、录音和采样留在本地。完整固件构建仍需 BSP、音频解码依赖和波形资源。

## 许可与署名

- **项目原创代码**采用 [MIT 许可证](LICENSE)，允许使用、修改、移植和再发布，包括商业用途。再发布时须保留版权和许可声明。
- **项目原创文档和接线图**采用 [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)，范围见[文档许可说明](docs/LICENSE.md)。转载或改编时请署名 `yao90s`、附许可链接并注明改动。
- **实物照片**随仓库公开展示，未纳入上述许可证。第三方材料、商标和依赖仍遵循各自条款。见[第三方来源](THIRD_PARTY_NOTICES.md)与[解码器来源表](YMU765_ART_PI2/third_party/README.md)。

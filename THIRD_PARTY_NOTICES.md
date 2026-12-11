# 第三方来源

项目原创代码按 [MIT](LICENSE) 发布。OPL2 转译层由 YMU762 项目中的实现移植而来，`applications/opl2ma5.c` 保留了移植来源。下表列出实现和测试所参照的第三方资料。各来源仍适用各自条款。

| 来源 | 用途 |
| --- | --- |
| Yamaha MA-5 芯片资料、MA Sound MiddleWare、M5_EmuSmw5 和三星 SGH-D500 维修资料 | 寄存器行为、ROM 鼓组的采样率和固定音高参数、硬件接线及协议对照。见 [D500 逆向报告](docs/D500_YMU765_逆向分析报告.md)与[编程手册](docs/YMU765_非官方编程手册.md)。公开版保留技术参数、分析和来源链接，未附原厂文档、库、固件、音色文件或波形。 |
| [Rovio Enhanced Firmware](https://github.com/jcrona/rovio-fw) | MA-5 寄存器和 PCM 驱动参考。 |
| [Nuked-OPL3](https://github.com/nukeykt/Nuked-OPL3) · [ymfm](https://github.com/aaronsgiles/ymfm) · [VGM 规范](https://vgmrips.net/wiki/VGM_Specification) | 节奏模式、芯片行为、解码结果和文件格式对照。 |
| [ART-Pi2 BSP](https://github.com/RT-Thread-Studio/sdk-bsp-stm32h7r-realthread-artpi2) | 板级支持和原理图参考，构建依赖由上游提供。 |
| [dr_libs 和 Helix AAC](YMU765_ART_PI2/third_party/README.md) | 音频解码依赖，版本和上游许可说明见来源表。 |

上游的许可证和版权声明应随所使用的第三方组件保留。Yamaha、Samsung 等名称用于标识所研究的产品。

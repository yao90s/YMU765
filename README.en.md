# YMU765 (Yamaha MA-5) Reverse Engineering and ART-Pi2 Driver

[简体中文](README.md) · English

The project targets the **ART-Pi2 (STM32H7R7)**. This repository collects YMU765 bus and register findings, sound synthesis experiments, and the register translation code used by the microSD player. The reverse-engineering report also records the earlier STM32F407 experiments.

The entire project was developed with the help of large AI models, including reverse engineering, driver and player implementation, test tools, and documentation. [yao90s](https://github.com/yao90s) maintains the project. See the links below for results from tests on real hardware.

## Documentation

The programming manual is available in English and Simplified Chinese. The other technical guides linked below are in Chinese.

| Resource | What it covers |
| --- | --- |
| [ART-Pi2 user guide](YMU765_ART_PI2/README.md) | Wiring, 14.31 MHz clock configuration, microSD playback, and the current firmware flashed to the board. |
| Unofficial programming manual · English [PDF](output/pdf/YMU765_Programming_Manual_EN.pdf) / [Markdown](docs/YMU765_Programming_Manual_EN.md) · Chinese [PDF](output/pdf/YMU765_非官方编程手册.pdf) / [Markdown](docs/YMU765_非官方编程手册.md) | Register reference, command packet examples, and hardware troubleshooting. |
| [SGH-D500 reverse-engineering report](docs/D500_YMU765_逆向分析报告.md) | Schematic findings, bus protocol, initialization sequence, and early hardware tests. |
| [OPN and OPNA register translation](YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md) · [OPL percussion](YMU765_ART_PI2/doc/OPL鼓通道转译修改建议.md) | Implementation and limitations of FM, wavetable synthesis, percussion, and YM2608 ADPCM-B. |
| [AL and HV hardware tests](YMU765_ART_PI2/doc/AL与HV实板验证.md) · [ADPCM-B test data](output/opn-adpcm/) | Filter envelopes, speech parameters, host-side regression tests, and hardware measurements. |

The current ART-Pi2 Flash build plays S98 from microSD, including OPNA ADPCM-B samples. After reboot, it played the full 238.680-second `Sample_05 (OPNA+ADPCM).s98`, processed 422,510 register writes, and reported zero YMU765 communication errors. [Current Flash build](YMU765_ART_PI2/README.md#当前-flash-版) · [Flash playback log](YMU765_ART_PI2/build/s98-flash-playback.log)

The 2026-12-11 Flash build corrects the FM6 snare in *We Mustn't Be Defeated!* and retains the *Feel So Good* and *Lodi* fixes. SSG still uses WVT, with its wave amplitude about 20% lower. After reboot, the board played the full 115.811-second track from microSD with zero YMU765 communication errors. [FM6 Flash build](YMU765_ART_PI2/README.md#2026-12-11-fm6-主鼓版) · [FM6 measurements](YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md#we-mustnt-be-defeated-的-fm6-主鼓点)

For the *Misty Blue* VGM set, the STM32 decodes OPNA ADPCM-B and sends stereo 16-bit PCM to the YMU765 for playback. The firmware tested in Flash applies **1.20× gain** to that signal. In the test, the board played all 43.720 seconds of *Broken Beats* from microSD and processed 4,373 VGM register writes with zero YMU765 communication errors. [Flash playback test log](YMU765_ART_PI2/build/opn-adpcm-gain20-flash-playback.log)

## Hardware photos

| ART-Pi2 wired to the sound module | YMU765 sound module close-up |
| :---: | :---: |
| [![ART-Pi2 connected to the YMU765 sound module with jumper wires](docs/photos/art-pi2-ymu765-setup.jpg)](docs/photos/art-pi2-ymu765-setup.jpg) | [![YMU765 chip and surrounding components on the sound module PCB](docs/photos/ymu765-module-closeup.jpg)](docs/photos/ymu765-module-closeup.jpg) |

## Repository contents

This repository includes the manual, reverse-engineering notes, core ART-Pi2 source code, and test data. Vendor firmware, third-party software packages, ROM and Flash images, music tracks, recordings, and samples are kept outside the repository. A full firmware build requires the board support package, audio decoder dependencies, and waveform assets.

## Licensing and attribution

- **Original project code** is available under the [MIT License](LICENSE). You may use, modify, port, and redistribute it, including for commercial purposes. Keep the copyright and license notices when redistributing.
- **Original project documentation and the wiring diagram** are available under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). See the [documentation license notice](docs/LICENSE.md) for the scope. When sharing or adapting the material, credit `yao90s`, link to the license, and indicate any changes.
- **Hardware photos** are published for viewing in this repository and are outside the scope of those licenses. Third-party materials, trademarks, and dependencies remain subject to their own terms. See the [third-party notices](THIRD_PARTY_NOTICES.md) and [audio decoder sources](YMU765_ART_PI2/third_party/README.md).

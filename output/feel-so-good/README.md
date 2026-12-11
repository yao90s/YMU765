# Feel So Good 的 FM2 鼓音测量

将 VGM 的 FM 第 2 路单独输出，分别记录修改前、RAM 试版的实板波形，再与 YM2608 软件参考比较。实板音量为 26%，录音为双声道 48 kHz。选取前六个同类鼓点，统计起音后 75 ms 的频带能量。归一化频带占比差之和的中位数由 78.8 降至 11.4 个百分点。75 至 142 ms 段的 RMS 相对起音约为参考 −17.3 dB、原版 −11.9 dB、试版 −10.8 dB。

- [前六个鼓点的测量](FM2-measurements.csv)
- [寄存器行为检查](register-check.log)
- [175 个文件的内存与流式播放回归](flash-host-regression.csv)
- [修复、试听与实板记录](../../YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md#feel-so-good-的-fm-鼓音补偿)

完整混音 A/B、分轨录音、曲目及固件镜像保存在本地工程。

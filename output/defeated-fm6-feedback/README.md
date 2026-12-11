# We Mustn't Be Defeated! 的 FM6 主鼓点

当前版加入《We Mustn't Be Defeated!》的 FM6 主鼓点补偿，保留《Feel So Good》的 10:11 倍频和《Lodi》的 13 倍载波补偿。SSG 继续使用 WVT，波表幅度从 ±101 降至 ±81（约 20%），共享噪声、方波门控和包络不变。 FM6 的 OP1→OP2 改用独立两算子槽，FB 7、OP1 TL 0，OP4 保留 11 倍频补偿。调整前后的分轨均由 ART-Pi2 实板录制，参考使用 ymfm 的 YM2608 渲染。RAM 版已试听确认。

正式构建 0 错误、0 警告。175 首 VGM 的内存及流式播放统计与《Lodi》版相同。Flash 应用逐字节读回一致。重启后从 TF 卡完整播放 115.811 秒，共 73,324 次 VGM 写入，以 49,688 Hz 输出，YMU765 通信错误为 0，播完回到待机。

- [支路扫档测量](sweep-measurements.json)
- [FM6 整体分轨测量](fm6-full-measurements.json)
- [寄存器回归](release-register-check.log)
- [逐曲回归](release-host-regression.csv)
- [转译说明](../../YMU765_ART_PI2/doc/OPN与OPNA寄存器转译.md#we-mustnt-be-defeated-的-fm6-主鼓点)
- [正式烧录记录](../../YMU765_ART_PI2/README.md#当前-flash-版)

实板录音、原曲、镜像与备份保存在本地工程。

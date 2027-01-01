## 蓝牙无线麦克风与 RGB 稳定性

- 搭配 VicoDeck 0.2.31 和 Windows 上的 VB-CABLE，可通过蓝牙实时传输 Opus 音频。在 VicoDeck 的「麦克风」页面开启，无需按下旋钮。
- 无线麦克风工作时 OLED 显示 LIVE。按住语音输入键时会暂停无线麦克风，语音传输完成后自动恢复。蓝牙断开或心跳超时会停止采集。
- 修复使用蓝牙麦克风时动态 RGB 灯效偶尔不规则闪烁的问题，八颗灯的颜色现在一次发送完成。

建议通过 VicoDeck 升级。手动烧录地址：bootloader.bin → 0x0，partitions.bin → 0x8000，boot_app0.bin → 0xE000，firmware.bin → 0x10000。
本版本包含 libopus，许可见 libopus.txt。

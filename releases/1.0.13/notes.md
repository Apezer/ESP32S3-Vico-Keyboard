## 新增 Windows 原生 USB 麦克风

- 默认关闭。按 KEY4 + KEY8 进入设置，选择 USB MIC，或在 VicoDeck 0.2.27 的语音识别页开启。
- 切换 USB 描述符时请按提示重启小键盘。开启后，Windows 应用无需按住旋钮即可使用麦克风。
- 原生录音时按键、RGB 和 OLED 可继续工作。保留 USB HID 和蓝牙 Opus 语音输入。

建议通过 VicoDeck 升级。手动烧录地址：bootloader.bin → 0x0，partitions.bin → 0x8000，boot_app0.bin → 0xE000，firmware.bin → 0x10000。
本版本包含 libopus，许可见 libopus.txt。

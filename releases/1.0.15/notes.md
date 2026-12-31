## USB 离线自动休眠

- USB 档连接电脑且总线正常工作时，键盘不自动休眠，无需打开 VicoDeck。单独设置的 OLED 息屏时间仍然有效。
- 拔线后重新计时。USB 未连接电脑、仅接充电器或总线持续挂起时，与蓝牙模式一样，空闲 10 分钟关闭 OLED 和 RGB，累计 20 分钟进入深度睡眠。
- 空闲期间重新连接电脑，屏幕和原有灯效会自动恢复。深睡后请按任意按键或按下旋钮唤醒，仅插线不能唤醒。
- 修复 USB 语音传输中断后可能一直等待发送、无法进入休眠的问题。

建议通过 VicoDeck 升级。手动烧录地址：bootloader.bin → 0x0，partitions.bin → 0x8000，boot_app0.bin → 0xE000，firmware.bin → 0x10000。
本版本包含 libopus，许可见 libopus.txt。

## USB 音乐律动

- 搭配 VicoDeck 0.2.29 或更高版本，通过 USB 在 OLED 上显示 QQ 音乐同步歌词、歌曲信息、播放进度和八段频谱。
- 支持单独开启八颗 RGB 灯的音乐律动，显示与灯效互不依赖。
- 音乐画面仅保存在内存中，不覆盖像素画、GIF 或原有灯效。退出联动、切换到蓝牙或超过 2.3 秒未收到心跳时自动恢复。

使用方法：在 Windows 版 QQ 音乐中播放歌曲，用 USB 连接小键盘，再到 VicoDeck 的「音乐律动」开启 OLED 或 RGB。蓝牙模式不传输音乐数据。

建议通过 VicoDeck 升级。手动烧录地址：bootloader.bin → 0x0，partitions.bin → 0x8000，boot_app0.bin → 0xE000，firmware.bin → 0x10000。
本版本包含 libopus，许可见 libopus.txt。

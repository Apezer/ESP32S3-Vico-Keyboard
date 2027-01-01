<div align="center">

<h1>Vico Keyboard Firmware</h1>

<p>面向 Vibe Coding、快捷操作与桌面效率场景的 ESP32-S3 可编程机械小键盘固件</p>

<p>
  <img alt="Firmware 1.0.16" src="https://img.shields.io/badge/firmware-1.0.16-b6ff2e?style=flat-square&labelColor=161b22" />
  <img alt="ESP32-S3" src="https://img.shields.io/badge/MCU-ESP32--S3-e7352c?style=flat-square&labelColor=161b22" />
  <img alt="Arduino" src="https://img.shields.io/badge/framework-Arduino-00979d?style=flat-square&labelColor=161b22" />
  <img alt="USB and BLE" src="https://img.shields.io/badge/mode-USB%20%7C%20BLE-3b82f6?style=flat-square&labelColor=161b22" />
</p>

<p>
  <a href="#主要功能">主要功能</a> ·
  <a href="#硬件">硬件配置</a> ·
  <a href="#引脚定义">引脚定义</a> ·
  <a href="#构建与烧录">构建与烧录</a> ·
  <a href="https://github.com/Apezer/vico-deck">VicoDeck 配套软件</a> ·
  <a href="https://www.vicovico.xyz/">官方网站</a>
</p>

</div>

> 当前正式版本：**1.0.16** · [更新日志](releases/1.0.16/notes.md)

Vico Keyboard 是一款基于 DFRobot FireBeetle 2 ESP32-S3 的 8 键可编程机械小键盘。
它同时支持 USB HID 与 BLE HID，可驱动 128×64 OLED、8 颗 WS2812B、EC11 旋钮、
INMP441 数字麦克风和电池电量检测，并通过专用数据通道与
[VicoDeck 配套软件](https://github.com/Apezer/vico-deck)双向同步按键预设、OLED、RGB、
设备状态和语音数据。

## 实物展示

<p align="center">
  <img src="docs/images/vico-keyboard-family.png" alt="三台 Vico Keyboard 实物与 RGB 灯光效果" width="100%" />
</p>

<p align="center"><sub>多台 Vico Keyboard 成品：不同键帽配置、OLED 页面与 RGB 灯效</sub></p>

<p align="center">
  <img src="docs/images/vico-keyboard-closeup.png" alt="Vico Keyboard 正面实物细节" width="86%" />
</p>

<p align="center"><sub>正面细节：128×64 OLED、八个机械按键、EC11 旋钮和轴下 RGB</sub></p>

## 主要功能

- USB/BLE 双模式 HID 键盘，拨动 GPIO38 开关即可热切换，无需重启。
- BLE 模式、USB 未连接电脑时，空闲 10 分钟关闭 OLED/RGB，累计 20 分钟深睡。USB 主机在线时不自动休眠。
- 8 个按键加旋钮按压、5 套可编辑预设，输入映射和当前预设保存在 NVS 中。
- EC11 顺时针调高音量、逆时针调低音量。
- 任意按键或旋钮按压均可配置为“按住说话”，松开后交给配套软件进行云端语音识别。
- OLED 支持品牌、Coding、性能、时钟、键盘状态、自定义像素画和 GIF 动画等页面。
- RGB 支持按键触发渐隐效果，可使用固定颜色或让每次按键生成随机颜色。
- OLED 数字孪生可将屏幕实际帧缓冲同步到配套软件，而不是重新模拟界面。
- USB 音乐律动：通过 VicoDeck 临时显示歌词、歌曲信息或八段频谱，并独立联动 8 颗 RGB 灯。音乐画面只使用 RAM，不覆盖自定义像素画、GIF 或已保存的灯效。USB 取消订阅、切换至蓝牙或超过 2.3 秒未收到心跳后自动恢复。
- 8 颗 WS2812B 支持关闭、常亮、呼吸、七彩等模式，并可从配套软件或板载菜单配置。
- GPIO14 监测单节锂电池电压；电量可同步到 BLE Battery Service 和配套软件。
- USB Vendor HID 与自定义 BLE GATT 共用统一的数据协议，用于配置、状态、
  OLED 图像和语音数据传输。

## 硬件

| 部件 | 型号或说明 |
| --- | --- |
| 主控 | DFRobot FireBeetle 2 ESP32-S3 |
| OLED | SSD1306，128×64，I2C |
| 按键 | 8 个按键，按下接 GND，使用内部上拉 |
| 模式开关 | SPDT 拨片开关 |
| RGB | 8 颗 WS2812B |
| 旋钮 | EC11 增量式编码器，带按压开关 |
| 麦克风 | INMP441，I2S 数字麦克风 |
| 电池检测 | 100K/100K 分压和 100nF 滤波电容 |

## 引脚定义

| 功能 | GPIO | 说明 |
| --- | ---: | --- |
| OLED SDA | 10 | I2C 数据 |
| OLED SCL | 9 | I2C 时钟 |
| KEY1 | 18 | 默认：左方向键 |
| KEY2 | 17 | 默认：下方向键 |
| KEY3 | 16 | 默认：右方向键 |
| KEY4 | 15 | 默认：Enter |
| KEY5 | 5 | 默认：Backspace |
| KEY6 | 6 | 默认：上方向键 |
| KEY7 | 7 | 默认：Ctrl + Win |
| KEY8 | 4 | Fn，固件内部功能键 |
| WS2812B DIN | 8 | RGB 灯带数据 |
| EC11 A | 11 | 旋钮 A 相 |
| EC11 B | 12 | 旋钮 B 相 |
| EC11 SW | 13 | 旋钮按键，按下接 GND |
| INMP441 SD | 39 | I2S 数据输入 |
| INMP441 SCK | 40 | I2S 位时钟 |
| INMP441 WS | 41 | I2S 左右声道时钟 |
| 模式选择 | 38 | GND 为 BLE，3.3V 为 USB |
| 电池 ADC | 14 | 100K/100K 分压中点 |

INMP441 的 `L/R` 接 GND，电源和逻辑电平使用 3.3V。EC11 公共端 C、开关另一端
和外壳固定脚接 GND。

### USB/BLE 模式开关

拨片公共端连接 GPIO38，另外两端分别连接 GND 和 3.3V：

- GPIO38 接 GND：BLE 模式。
- GPIO38 接 3.3V：USB 模式。

固件持续监测拨片状态，电平稳定 50 ms 后自动切换。切换时会先释放当前接口的
全部 HID 按键，再关闭旧接口并启动新接口，避免出现按键卡住。请使用 SPDT
拨片开关，避免直接短接 3.3V 与 GND。

### 低功耗与唤醒

- **USB 主机在线**：电脑已识别键盘且 USB 总线未挂起时，不自动整机休眠，无需打开 VicoDeck。
  在键盘菜单中单独设置的 OLED 息屏时间仍然有效。
- **USB 离线或 BLE 模式**：连续空闲 10 分钟关闭 OLED 和 RGB，累计空闲 20 分钟进入深度睡眠。
  从电脑拔线后重新计时。有电但没有数据连接的充电器、持续挂起的 USB 总线也按离线计时。
- **空闲阶段**：保留 BLE HID/GATT 或 USB 连接检测，不进入显式 Light-sleep。
  重新连接 USB 主机、按键、操作旋钮、拨动模式开关或修改软件设置可恢复屏幕和原灯效。
- **深度睡眠后**：按 KEY1～KEY8 任意一键或按下旋钮唤醒。仅插入 USB 线或拨动 GPIO38
  模式开关不会唤醒；唤醒后固件重新读取拨片。

## 默认按键和快捷操作

| 操作 | 功能 |
| --- | --- |
| KEY1～KEY8 | 左、下、右、Enter、Backspace、上、Ctrl+Win、Fn |
| 旋钮按下 | 默认按住说话，可在每套预设中单独修改 |
| Fn + KEY1 / KEY2 / KEY3 | 切换 P1 / P2 / P3 预设，组合键不会发送给电脑 |
| Fn + KEY7 / KEY6 | 切换 P4 / P5 预设，组合键不会发送给电脑 |
| Fn + KEY5 | 切换到下一个 OLED 页面 |
| KEY4 + KEY8 | 打开板载设置菜单 |
| EC11 顺时针/逆时针 | 音量加/音量减 |
| 按住配置为语音输入的按键或旋钮 | 开始语音录音 |
| 松开同一个输入 | 停止录音并等待剩余音频发送完毕 |

物理按键使用 10 ms 去抖。EC11 使用 A/B 相 CHANGE 中断记录正交状态，一个完整
四相周期产生一次音量动作；按压开关连续稳定 25 ms 后才会派发对应动作。实际装配
后如果旋转方向相反，可把 `src/rotary_encoder.h` 中的 `DIRECTION` 改为 `-1`。

## USB 与蓝牙通信

### USB 模式

- USB 产品名：`Vico Keyboard`。
- 当前板级 VID/PID：`3343:83CF`。
- 标准键盘/Consumer HID 负责按键和媒体控制。
- Vendor Report ID 6 负责配套软件的配置、OLED、RGB、状态和语音数据。
- TinyUSB 会检测主机是否完成枚举；未连接时 OLED 显示 `PLUG IN USB` 动画。

### BLE 模式

- 蓝牙设备名：`Vico Keyboard`。
- BLE HID 负责键盘和媒体控制。
- BLE Battery Service 上报当前估算电量。
- 自定义 GATT 服务负责配套软件配置、状态、OLED 图像和语音数据。
- HID 已连接后固件仍保持可发现能力，使配套软件能够建立自定义 GATT 连接。

### 蓝牙实时麦克风

在 VicoDeck 中开启或关闭实时麦克风。固件只接受已登记、已配对且加密的连接发出的启动命令。
启动后 OLED 显示 `LIVE`，无需核对数字或按旋钮。音频通过 GATT 发送（16 kHz 单声道 Opus，20 ms/帧）。

旋钮和其他按键仍使用当前预设。按住配置为语音输入的按键时，实时音频暂停，OLED 切换到录音页面；
松开并传输完本次录音后，若原会话仍有效，实时音频自动恢复。按旋钮不会开关实时麦克风。
在软件中关闭、断开连接、取消语音登记、切到 USB、进入键盘设置或连续 4.5 秒未收到心跳，都会结束实时会话。
心跳只能维持当前会话，无法重新开启麦克风。

## USB 原生麦克风

默认关闭，开关保存在键盘 NVS，断电后保留。以下两个入口修改的是同一个设置：

- **小键盘**：同时按 KEY4 + KEY8，松开后旋转旋钮或用 KEY6 / KEY2 选中主菜单的
  `USB MIC OFF` 或 `USB MIC ON`（当前设置），按 KEY4 打开确认弹窗。标题显示
  `ENABLE USB MIC?` 或 `DISABLE USB MIC?`，默认选中 `CANCEL`。
  用旋钮或方向键选择右侧按钮，按 KEY4 确认；按 KEY5 直接返回。
- **VicoDeck**：通过 USB 连接，在「麦克风 → USB 原生麦克风」切换。

右侧按钮为 `SAVE` 时只保存设置，下一次进入 USB 模式生效。
如果本次开机已启动过 USB，即使拨回了蓝牙，右侧按钮也会显示 `RESTART`。
切换会改变 USB 设备描述符，需要重启小键盘，让 Windows 重新识别设备。
重启会短暂中断连接，请先结束通话、录音及配置传输。
从软件切换时 VicoDeck 会尝试重连；从键盘切换且未开启自动连接时，请手动重连以回读状态。

开启时，USB 键盘、多媒体、配置 HID 和 UAC 2.0 麦克风共存。蓝牙模式不提供 USB 音频。

在 Windows「设置 → 系统 → 声音 → 输入」可选择 Vico Keyboard Microphone。
系统录音机、会议等应用可独立使用它，不需要 VicoDeck 常驻或按住旋钮。
**松开旋钮只停止 VicoDeck 本次录音，不会将其他应用静音。**

## VicoDeck 按住说话流程

语音识别不是在 ESP32-S3 上运行。固件只负责采集和传输，配套软件负责组装音频、
调用用户配置的云端语音识别 API，并把识别结果输入到当前文本框。

VicoDeck 根据连接和握手自动选择通道：

| 当前状态 | 按住说话时的音频路径 |
| --- | --- |
| USB 原生麦克风已开启，软件识别到唯一设备 | UAC 直接采集，HID 仅发送触发键、心跳、松开；无需大容量 PSRAM 录音缓存，按键、OLED 和配置同步继续工作 |
| USB 原生麦克风关闭、未枚举或旧版握手 | USB Vendor HID 发送 PCM 分片 |
| 蓝牙 | BLE GATT 优先传输 Opus |

原生模式不会自动改用电脑的默认麦克风。VicoDeck 打开指定的音频输入，松开后将录音封装为 WAV，
沿用云端识别和输入流程。单次最长 10 分钟，实际可识别时长受服务商限制。USB 断开或控制心跳超时则取消本次录音。

以下流程仅适用于 USB HID 和 BLE GATT 分片路径：

1. 配套软件先通过 USB Vendor HID 或 BLE GATT 完成语音能力握手。
2. 用户按住配置为“语音输入”的 KEY1～KEY8 或旋钮，固件确认传输端已就绪后启动 INMP441。
3. 麦克风以 16 kHz、16 bit、单声道 PCM 格式持续采样。
4. 固件边采样边发送；USB 保持 PCM，BLE 在 VicoDeck 声明支持时使用 Opus（16 kbps，20 ms/帧，40 字节/帧）。旧客户端或编码器初始化失败时回退到 PCM。两种模式共用 512 KiB PSRAM 环形缓冲。
5. 用户松开同一个语音输入后停止采样，固件继续排空缓冲区并发送会话结束标记。
6. 配套软件校验传输长度和 CRC32，按需解码并去掉编码延迟与尾部填充，再调用云端模型。

首次编译会下载并校验 [libopus 1.5.2](https://www.opus-codec.org/release/stable/2024/04/12/libopus-1_5_2.html)，缓存在 `.pio`。发布固件时请附带 [libopus 许可声明](licenses/libopus.txt)。

录音、排空和错误提示期间，语音任务具有最高优先级。固件会释放并暂停普通 HID
按键，同时暂停 OLED 常规刷新、RGB、预设和电池等后台同步，把当前 USB/BLE
数据通道优先留给音频；传输完成或异常超时后自动恢复。I2S DMA 保留在内部 RAM，
语音环形缓冲在首次录音时从 PSRAM 分配并持续复用。

如果未运行配套软件、自定义数据通道未连接或语音握手尚未完成，语音输入不会开始
有效录音，OLED 会显示相应的传输错误状态。

## OLED

固件提供以下运行时页面：

- 品牌页面。
- Claude Code/Coding 状态。
- CPU、GPU 等电脑性能信息。
- 时间与日期。
- 键盘、连接与按键状态。
- 自定义 128×64 单色像素画。
- 从 SPIFFS 循环播放的 128×64 单色 GIF 动画。

页面内容可以通过 USB Vendor HID 或 BLE GATT 更新。自定义像素画以分片方式传输，
完整数据通过 CRC32 校验后才会显示；用户在软件中执行“保存到键盘”后，图像会写入
独立 NVS 缓存，软件断开或键盘重启后仍可显示。

VicoDeck 会在电脑端将 GIF 缩放、二值化并编码为 VANI 动画文件，再通过 USB
Vendor HID 分片写入 SPIFFS。固件采用 A/B 双槽更新并在切换前校验 CRC32，上传中断
或意外断电不会破坏当前动画。单个动画最大 480 KiB；没有用户动画时播放内置宇航员示例。

数字孪生功能按需回传 SSD1306 的 1024 字节真实帧缓冲并附带 CRC32。软件看到的
内容与物理 OLED 使用同一份像素数据，不会占用按键扫描的实时路径。

## 板载设置菜单

| 操作 | 功能 |
| --- | --- |
| KEY4 + KEY8 | 进入设置 |
| KEY6 | 向上 |
| KEY2 | 向下 |
| KEY4 | 确认 |
| KEY5 | 返回 |
| KEY8 | 退出设置 |

菜单包含 `PROFILE`、`OLED`、`RGB LIGHT`、`CONNECTION`、`USB MIC`、`KEY TEST`、
`DEVICE INFO`、`FACTORY RESET` 和 `EXIT`。菜单操作不会发送 HID 按键。
USB/BLE 模式始终由 GPIO38 硬件拨片决定，菜单只能查看连接状态，不能覆盖拨片。

## 电池监测与校准

采样电路应连接为：

```text
VBAT -> 100K -> GPIO14 -> 100K -> GND
                    |
                  100nF
                    |
                   GND
```

固件每 250 ms 采样一次，对 4 次 ADC 读数取平均后进行指数平滑，再按单节锂电池
分段放电曲线换算为 0～100%。标称关系为：

```text
VBAT(mV) = analogReadMilliVolts(GPIO14) × 2
```

ESP32-S3 ADC 和分压电阻都有误差。首次装机建议用万用表同时测量电池实际电压；
如果 OLED 与万用表不一致，可调整 `src/battery_monitor.cpp` 中的
`CALIBRATION_PERMILLE`：

```text
新校准值 = 当前校准值 × 万用表电压 / OLED 显示电压
```

例如万用表为 4000 mV、OLED 为 3920 mV，可将 `1000` 调整为约 `1020`。
当前硬件只能测量电压并估算剩余电量，无法可靠判断是否正在充电；如需充电状态，
应额外连接充电管理芯片的状态引脚。

## 配置持久化

以下内容会保存到 ESP32 NVS，断电后保留：

- 五套按键预设及当前预设。
- OLED 默认页面、亮度、休眠和 Claude 自动覆盖设置。
- RGB 模式、颜色、亮度、速度和总开关。
- 已明确保存到键盘的自定义像素画。

按键预设采用固定 5 字节按键定义、逐命令确认和 CRC32 原子提交，避免同步中断后
留下半套配置。

## 开发环境

- [PlatformIO](https://platformio.org/)
- Arduino Framework for ESP32
- C++17

`platformio.ini` 声明的主要依赖：

- [Adafruit SSD1306](https://github.com/adafruit/Adafruit_SSD1306) `^2.5.7`
- [Adafruit GFX Library](https://github.com/adafruit/Adafruit-GFX-Library) `^1.11.5`
- [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino) `^2.1.0`
- [ESP32 NIMBLE Keyboard](https://github.com/Berg0162/ESP32-NIMBLE-Keyboard)
  `v2.0.1`，已放在 `lib/ESP32-NIMBLE-Keyboard`

项目使用 NimBLE 以降低 BLE 的 RAM 和 Flash 占用。本地已经包含修改过的键盘库，
因此 PlatformIO 不会再从 GitHub 下载另一份 BLE Keyboard 实现。

## 构建与烧录

克隆项目：

```bash
git clone git@github.com:Apezer/ESP32S3-Vico-Keyboard.git
cd ESP32S3-Vico-Keyboard
```

编译：

```bash
pio run
```

连接开发板后烧录：

```bash
pio run --target upload
```

如电脑连接了多个串口，可在 `platformio.ini` 中设置 `upload_port`，或在命令行指定：

```bash
pio run --target upload --upload-port COMx
```

## 项目结构

```text
├── platformio.ini             # PlatformIO 环境、依赖与 USB 编译参数
├── src/
│   ├── main.cpp               # 主循环、模式切换、HID、菜单和 OLED 绘制
│   ├── key_profiles.*         # 五套按键预设、CRC32 提交与 NVS
│   ├── device_settings.*      # OLED/RGB 设置及 NVS
│   ├── battery_monitor.*      # GPIO14 采样、滤波、电压和电量换算
│   ├── rotary_encoder.*       # EC11 正交解码和按键去抖
│   ├── settings_menu_animation.h # 设置菜单滚动、选中框与页面切换动画
│   ├── voice_capture.*        # INMP441 I2S 采集、环形缓冲和语音会话
│   ├── oled_runtime.*         # 配套软件状态、页面数据和 BLE GATT 协议
│   ├── oled_twin.*            # USB Vendor HID、数字孪生和分片传输
│   ├── oled_animation.*       # SPIFFS 动画双槽存储、校验、解码和播放
│   ├── astronaut_animation.*  # 无用户动画时使用的内置宇航员示例
│   ├── rbg_led.*              # WS2812B 灯效及设置应用
│   ├── font.h
│   └── font.c                 # OLED 字模和 Claude 图标数据
└── lib/
    ├── ESP32-NIMBLE-Keyboard/ # 本地 BLE HID 键盘库
    └── FastLED_min/           # 精简 WS2812B 驱动
```

## 相关项目

- 官方网站：[Vico Keyboard](https://www.vicovico.xyz/)
- 固件仓库：[Apezer/ESP32S3-Vico-Keyboard](https://github.com/Apezer/ESP32S3-Vico-Keyboard)
- 配套软件：[Apezer/vico-deck](https://github.com/Apezer/vico-deck)

#pragma once

/** @brief USB 复合设备中的 UAC2 单声道麦克风，不依赖 VicoDeck 的 HID 订阅。 */
namespace UsbMicrophone {
// 蓝牙启动也要读取偏好，供板载设置菜单显示及下次切换到 USB 时使用。
void loadSettings();
bool configured();
// 必须在首次 USB.begin() 之前注册。
bool registerInterface();
// 当前 USB 描述符是否包含音频接口，不能用尚未生效的偏好替代。
bool enabled();
bool saveEnabled(bool value);
void service(bool mounted);
void disconnect();
}

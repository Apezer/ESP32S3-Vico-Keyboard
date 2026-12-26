#pragma once

#include <stddef.h>
#include <stdint.h>

/** @brief 同一个 INMP441 同时供 Windows 连续录音和 VicoDeck 按住说话使用。 */
namespace Microphone {
constexpr uint32_t SAMPLE_RATE = 16000;
constexpr size_t USB_SAMPLES = SAMPLE_RATE / 1000;
constexpr size_t USB_MAX_SAMPLES = USB_SAMPLES + 1;

// 启动和硬件初始化只在主循环中执行，USB 回调中不等待 I2S。
bool startVoice();
void stopVoice();
size_t readVoice(int16_t *out, size_t capacity);
void serviceUsb(bool requested);
size_t readUsb(int16_t *out);
}

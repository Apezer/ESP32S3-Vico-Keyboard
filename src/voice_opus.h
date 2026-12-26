#pragma once
#include <stdint.h>

/** @brief 单路麦克风专用编码器。20 ms、16 kHz、16 kbps 恒定码率。 */
namespace VoiceOpus {
constexpr int SAMPLES = 320;
constexpr int BYTES = 40;
bool begin(uint16_t &delaySamples);
bool encode(const int16_t *samples, uint8_t *packet);
}

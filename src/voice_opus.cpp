#include "voice_opus.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <opus.h>

namespace {
OpusEncoder *encoder = nullptr;
TaskHandle_t worker = nullptr;
SemaphoreHandle_t done = nullptr;
const int16_t *input = nullptr;
uint8_t *output = nullptr;
int result = 0;

// 定点编码使用较大的临时数组，不能在 Arduino loop 或 NimBLE 回调栈中执行。
// 只有采集循环提交帧；等待完成后才复用输入、输出，工作任务不访问环形队列。
void encodeTask(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        result = opus_encode(encoder, input, VoiceOpus::SAMPLES, output, VoiceOpus::BYTES);
        xSemaphoreGive(done);
    }
}
}

bool VoiceOpus::begin(uint16_t &delaySamples) {
    if (!encoder) {
        encoder = static_cast<OpusEncoder *>(heap_caps_malloc(
            opus_encoder_get_size(1), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (!encoder) return false;
    int delay = 0;
    if (opus_encoder_init(encoder, 16000, 1, OPUS_APPLICATION_VOIP) != OPUS_OK ||
        opus_encoder_ctl(encoder, OPUS_SET_BITRATE(16000)) != OPUS_OK ||
        opus_encoder_ctl(encoder, OPUS_SET_VBR(0)) != OPUS_OK ||
        opus_encoder_ctl(encoder, OPUS_SET_COMPLEXITY(1)) != OPUS_OK ||
        opus_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD(&delay)) != OPUS_OK ||
        delay < 0 || delay >= SAMPLES) return false;
    if (!done) done = xSemaphoreCreateBinary();
    if (!done) return false;
    if (!worker && xTaskCreate(encodeTask, "voice-opus", 48 * 1024, nullptr, 2, &worker) != pdPASS)
        return false;
    delaySamples = delay;
    return true;
}

bool VoiceOpus::encode(const int16_t *samples, uint8_t *packet) {
    input = samples;
    output = packet;
    xTaskNotifyGive(worker);
    return xSemaphoreTake(done, portMAX_DELAY) == pdTRUE && result == BYTES;
}

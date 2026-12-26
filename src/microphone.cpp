#include "microphone.h"
#include "mic_fifo.h"
#include <Arduino.h>
#include <driver/i2s.h>

namespace {
constexpr i2s_port_t MIC_I2S_PORT = I2S_NUM_0;
constexpr int MIC_SD_PIN = 39, MIC_SCK_PIN = 40, MIC_WS_PIN = 41;
constexpr size_t READ_SAMPLES = 64;
constexpr int DMA_BUFFERS = 6;
TaskHandle_t reader = nullptr;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
MicFifo<2048> voice;
UsbMicFifo usb;
bool voiceOn = false;
bool usbOn = false;

bool install() {
    i2s_config_t config = {};
    config.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_RX);
    config.sample_rate = Microphone::SAMPLE_RATE;
    config.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
    config.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
    config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    config.dma_buf_count = DMA_BUFFERS;
    config.dma_buf_len = READ_SAMPLES;
    config.use_apll = false;
    config.tx_desc_auto_clear = false;
    config.fixed_mclk = 0;

    i2s_pin_config_t pins = {};
    pins.mck_io_num = I2S_PIN_NO_CHANGE;
    pins.bck_io_num = MIC_SCK_PIN;
    pins.ws_io_num = MIC_WS_PIN;
    pins.data_out_num = I2S_PIN_NO_CHANGE;
    pins.data_in_num = MIC_SD_PIN;

    if (i2s_driver_install(MIC_I2S_PORT, &config, 0, nullptr) != ESP_OK) return false;
    if (i2s_set_pin(MIC_I2S_PORT, &pins) != ESP_OK) {
        i2s_driver_uninstall(MIC_I2S_PORT);
        return false;
    }
    i2s_stop(MIC_I2S_PORT);
    return true;
}

// 唯一读取 DMA 的任务。无消费者时停止 I2S 时钟，等待下一次请求。
void captureTask(void *) {
    int32_t raw[READ_SAMPLES];
    int16_t pcm[READ_SAMPLES];
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        size_t bytes = 0;
        // 丢弃上次停止前未读完的 DMA 块，避免旧声音进入下一次录音。
        for (int i = 0; i < DMA_BUFFERS; ++i) {
            if (i2s_read(MIC_I2S_PORT, raw, sizeof(raw), &bytes, 0) != ESP_OK || !bytes) break;
        }
        i2s_start(MIC_I2S_PORT);
        for (;;) {
            portENTER_CRITICAL(&lock);
            const bool active = voiceOn || usbOn;
            portEXIT_CRITICAL(&lock);
            if (!active) break;
            if (i2s_read(MIC_I2S_PORT, raw, sizeof(raw), &bytes, pdMS_TO_TICKS(20)) != ESP_OK || !bytes) {
                vTaskDelay(1);
                continue;
            }
            // INMP441 的有效数据位于 32 位时隙高位，沿用原录音增益。
            const size_t count = bytes / sizeof(raw[0]);
            for (size_t i = 0; i < count; ++i) {
                const int32_t sample = raw[i] >> 14;
                pcm[i] = static_cast<int16_t>(constrain(sample, INT16_MIN, INT16_MAX));
            }
            portENTER_CRITICAL(&lock);
            if (voiceOn) voice.push(pcm, count);
            if (usbOn) usb.push(pcm, count);
            portEXIT_CRITICAL(&lock);
        }
        i2s_stop(MIC_I2S_PORT);
    }
}

bool ensureReader() {
    if (reader) return true;
    if (!install()) return false;
    if (xTaskCreate(captureTask, "vico-mic", 4096, nullptr, 4, &reader) == pdPASS) return true;
    i2s_driver_uninstall(MIC_I2S_PORT);
    return false;
}
}

bool Microphone::startVoice() {
    if (!ensureReader()) return false;
    portENTER_CRITICAL(&lock);
    const bool wake = !usbOn && !voiceOn;
    voice.clear();
    voiceOn = true;
    portEXIT_CRITICAL(&lock);
    if (wake) xTaskNotifyGive(reader);
    return true;
}

void Microphone::stopVoice() {
    portENTER_CRITICAL(&lock);
    voiceOn = false;
    voice.clear();
    portEXIT_CRITICAL(&lock);
}

size_t Microphone::readVoice(int16_t *out, size_t capacity) {
    portENTER_CRITICAL(&lock);
    const size_t count = voice.pop(out, capacity);
    portEXIT_CRITICAL(&lock);
    return count;
}

void Microphone::serviceUsb(bool requested) {
    if (requested == usbOn) return;
    // 内存不足时限频重试，不能让驱动安装失败拖慢按键扫描。
    if (requested && !reader) {
        static uint32_t retryAt = 0;
        if (retryAt && static_cast<int32_t>(millis() - retryAt) < 0) return;
        if (!ensureReader()) {
            retryAt = millis() + 1000;
            return;
        }
    }
    portENTER_CRITICAL(&lock);
    usb.clear();
    usbOn = requested;
    const bool wake = requested && !voiceOn;
    portEXIT_CRITICAL(&lock);
    if (wake) xTaskNotifyGive(reader);
}

size_t Microphone::readUsb(int16_t *out) {
    portENTER_CRITICAL(&lock);
    const size_t count = usb.packet(out);
    portEXIT_CRITICAL(&lock);
    return count;
}

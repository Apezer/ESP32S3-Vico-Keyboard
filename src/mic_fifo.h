#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "microphone.h"

/** @brief 有界 PCM 队列。调用方负责跨核同步，慢消费者不阻塞另一路。 */
template<size_t Capacity>
class MicFifo {
public:
    void clear() { head_ = used_ = 0; }
    size_t size() const { return used_; }

    void push(const int16_t *samples, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            if (used_ == Capacity) {
                head_ = (head_ + 1) % Capacity;
                --used_;
            }
            data_[(head_ + used_) % Capacity] = samples[i];
            ++used_;
        }
    }

    size_t pop(int16_t *out, size_t capacity) {
        const size_t count = used_ < capacity ? used_ : capacity;
        for (size_t i = 0; i < count; ++i) {
            out[i] = data_[head_];
            head_ = (head_ + 1) % Capacity;
        }
        used_ -= count;
        return count;
    }

private:
    int16_t data_[Capacity] = {};
    size_t head_ = 0;
    size_t used_ = 0;
};

/** @brief I2S 和 USB 是独立时钟。每帧最多调整一个采样，避免长录音逐渐积压或断音。 */
class UsbMicFifo {
public:
    void clear() { fifo_.clear(); primed_ = false; }
    void push(const int16_t *samples, size_t count) { fifo_.push(samples, count); }

    size_t packet(int16_t *out) {
        constexpr size_t normal = Microphone::USB_SAMPLES;
        const size_t available = fifo_.size();
        // 首次启动或断流后预缓冲 12 ms，覆盖 I2S 每次 4 ms 的批量交付。
        if (available >= 12 * normal) primed_ = true;
        if (!primed_ || available < normal) {
            primed_ = false;
            memset(out, 0, normal * sizeof(int16_t));
            return normal;
        }
        const size_t count = available > 16 * normal ? normal + 1 :
                             available < 6 * normal ? normal - 1 : normal;
        return fifo_.pop(out, count);
    }
private:
    MicFifo<1024> fifo_;
    bool primed_ = false;
};

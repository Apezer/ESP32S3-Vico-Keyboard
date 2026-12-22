#pragma once
#include <stdint.h>

/** 仅供配套软件显示：保留短按边沿，拥塞时优先保留最新的完整状态。 */
class InputFeedback {
public:
    struct Report { uint8_t keys, knob, delta; };

    void reset() { count_ = 0; held_ = 0; }

    void sample(uint32_t now, uint8_t keys, bool knob, int8_t steps) {
        const uint16_t mask = keys | (knob ? 0x100 : 0);
        // 仅长按时补发快照，使接收端能在丢包后恢复；空闲时完全不发送。
        if (mask == held_ && !steps && (!mask || now - lastSample_ < 400)) return;
        held_ = mask;
        lastSample_ = now;
        if (count_ == capacity) count_ = 0;
        queue_[count_++] = {keys, static_cast<uint8_t>(knob), static_cast<uint8_t>(steps)};
    }

    const Report *front() const { return count_ ? &queue_[0] : nullptr; }
    void sent() {
        if (!count_) return;
        --count_;
        for (uint8_t i = 0; i < count_; ++i) queue_[i] = queue_[i + 1];
    }

private:
    static constexpr uint8_t capacity = 4;
    Report queue_[capacity] = {};
    uint8_t count_ = 0;
    uint16_t held_ = 0;
    uint32_t lastSample_ = 0;
};

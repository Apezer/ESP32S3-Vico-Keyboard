#pragma once

/**
 * @file power_manager.h
 * @brief 管理 BLE 与 USB 离线时的空闲计时，以及 ESP32-S3 的深度睡眠入口。
 */

#include <stdint.h>

class PowerManager {
public:
    enum class Stage : uint8_t { ACTIVE, IDLE, DEEP_SLEEP };
    static constexpr uint32_t IDLE_TIMEOUT_MS = 10UL * 60UL * 1000UL;
    static constexpr uint32_t DEEP_SLEEP_TIMEOUT_MS = 20UL * 60UL * 1000UL;

    constexpr void noteActivity(uint32_t now) { lastActivityAt_ = now; }

    /** 仅在主机状态变化时重新计时。在线时仍允许用户设置的 OLED 单独息屏。 */
    constexpr bool updateUsbHost(bool active, uint32_t now) {
        if (usbHostActive_ == active) return false;
        usbHostActive_ = active;
        noteActivity(now);
        return true;
    }

    constexpr uint32_t idleMilliseconds(uint32_t now) const {
        // 同一轮循环可能传入比最近活动稍早的时间，不能把下溢当成已空闲 49 天。
        const uint32_t elapsed = now - lastActivityAt_;
        return static_cast<int32_t>(elapsed) < 0 ? 0 : elapsed;
    }

    constexpr Stage stage(uint32_t now) const {
        if (usbHostActive_) return Stage::ACTIVE;
        const uint32_t idle = idleMilliseconds(now);
        if (idle >= DEEP_SLEEP_TIMEOUT_MS) return Stage::DEEP_SLEEP;
        return idle >= IDLE_TIMEOUT_MS ? Stage::IDLE : Stage::ACTIVE;
    }

    [[noreturn]] void enterDeepSleep(uint64_t wakePinMask);
    static bool wokeFromDeepSleep();

private:
    uint32_t lastActivityAt_ = 0;
    bool usbHostActive_ = false;
};

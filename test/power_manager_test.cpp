// 使用固件工具链即可检查时间边界，无需接线或真的等 20 分钟：
// xtensa-esp32s3-elf-g++ -std=gnu++17 -fsyntax-only test/power_manager_test.cpp
#include "../src/power_manager.h"

using Stage = PowerManager::Stage;
constexpr uint32_t MINUTE = 60000;

// BLE 和未接入主机的 USB 共用相同的节能时序；反复轮询离线状态不应续期。
constexpr bool offlineTiming(uint32_t start) {
    PowerManager power;
    power.noteActivity(start);
    if (power.updateUsbHost(false, start + 9 * MINUTE)) return false;
    return power.stage(start + 10 * MINUTE - 1) == Stage::ACTIVE &&
           power.stage(start + 10 * MINUTE) == Stage::IDLE &&
           power.stage(start + 20 * MINUTE - 1) == Stage::IDLE &&
           power.stage(start + 20 * MINUTE) == Stage::DEEP_SLEEP;
}

constexpr bool usbTransitions() {
    PowerManager power;
    if (!power.updateUsbHost(true, 0)) return false;
    if (power.updateUsbHost(true, 40 * MINUTE)) return false;
    if (power.stage(60 * MINUTE) != Stage::ACTIVE) return false;
    // 接电脑时只禁止整机休眠，OLED 独立息屏仍能读取实际空闲时间。
    if (power.idleMilliseconds(60 * MINUTE) != 60 * MINUTE) return false;
    if (!power.updateUsbHost(false, 60 * MINUTE)) return false;
    if (power.stage(69 * MINUTE) != Stage::ACTIVE) return false;
    if (power.stage(70 * MINUTE) != Stage::IDLE) return false;
    // 重新枚举立即退出空闲；切回蓝牙或再次拔线，从离线那一刻开始计时。
    if (!power.updateUsbHost(true, 75 * MINUTE)) return false;
    if (power.stage(75 * MINUTE) != Stage::ACTIVE) return false;
    if (!power.updateUsbHost(false, 90 * MINUTE)) return false;
    if (power.stage(100 * MINUTE) != Stage::IDLE) return false;
    power.noteActivity(101 * MINUTE);
    return power.stage(101 * MINUTE - 1) == Stage::ACTIVE &&
           power.stage(110 * MINUTE) == Stage::ACTIVE &&
           power.stage(121 * MINUTE) == Stage::DEEP_SLEEP;
}

static_assert(offlineTiming(0));
static_assert(offlineTiming(UINT32_MAX - 5 * MINUTE));
static_assert(usbTransitions());

int main() {}

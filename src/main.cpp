/**
 * @file main.cpp
 * @brief ESP32-S3 USB/蓝牙双模式 Vico Keyboard 主程序。
 *
 * 硬件：DFRobot FireBeetle2 ESP32-S3 + 0.96 英寸 OLED（SSD1306，I2C）
 *
 * 主循环职责：模式热切换、8 键消抖与 HID 报告、设备设置菜单、OLED 页面、
 * Claude Code 状态展示、RGB 灯效以及 USB OLED 数字孪生传输。
 *
 * 接线：
 *   OLED SDA -> GPIO 10
 *   OLED SCL -> GPIO 9
 *   OLED VCC -> 3.3V
 *   OLED GND -> GND
 *
 *   K1 -> GPIO 18  （左方向键）
 *   K2 -> GPIO 17  （下方向键）
 *   K3 -> GPIO 16  （右方向键）
 *   K4 -> GPIO 15  （回车键）
 *   K5 -> GPIO 5   （退格键）
 *   K6 -> GPIO 6   （上方向键）
 *   K7 -> GPIO 7   （Ctrl + Win）
 *   K8 -> GPIO 4   （Fn，内部层切换键）
 *
 *   WS2812B DIN -> GPIO 8
 *   EC11 A/B/SW -> GPIO 11/12/13，公共端和按压另一端接地
 *   模式开关公共端 -> GPIO 38
 *     LOW/GND  = 蓝牙模式
 *     HIGH/3V3 = USB 模式
 *
 * 依赖库（已在 platformio.ini 中配置）：
 *   - Adafruit SSD1306
 *   - Adafruit GFX Library
 *   - NimBLE-Arduino
 *   - ESP32-NimBLE-Keyboard
 *   - ESP32 Arduino USB + USBHIDKeyboard
 *   - FastLED_min
 */

#include <Arduino.h>
#include <cstring>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <NimBleKeyboard.h>
#include "USB.h"
#include "USBHIDConsumerControl.h"
#include "USBHIDKeyboard.h"
#include "tusb.h"
#include "battery_monitor.h"
#include "brand_intro_animation.h"
#include "font.h"
#include "device_settings.h"
#include "firmware_version.h"
#include "key_profiles.h"
#include "oled_animation.h"
#include "oled_runtime.h"
#include "oled_twin.h"
#include "power_manager.h"
#include "rbg_led.h"
#include "rotary_encoder.h"
#include "input_feedback.h"
#include "settings_menu_animation.h"
#include "voice_capture.h"
#include "usb_microphone.h"

#if !ARDUINO_USB_MODE
#error "Native USB must be enabled with ARDUINO_USB_MODE=1."
#endif

// =============================================================================
// 硬件引脚与基础时序
// =============================================================================
// KEY_PINS 按逻辑 KEY1～KEY8 排列；此顺序同时用于预设、OLED 标签和 HID 报告。
#define SCREEN_WIDTH    128
#define SCREEN_HEIGHT   64
#define OLED_RESET      -1
#define OLED_ADDR       0x3C

#define I2C_SDA         10
#define I2C_SCL         9
#define MODE_SELECT_PIN 38

#define NUM_KEYS        8
#define DEBOUNCE_MS     10
#define MODE_DEBOUNCE_MS 50
#define USB_PROMPT_FRAME_MS 250

const uint8_t KEY_PINS[VICO_KEY_COUNT] = {18, 17, 16, 15, 5, 6, 7, 4};

/** @brief 当前实际启用的 HID 传输模式，由 GPIO38 拨片开关热切换。 */
enum class KeyboardMode : uint8_t {
    BLE,
    USB,
};

// =============================================================================
// 按键扫描、连接和 OLED 电源运行状态
// =============================================================================
// key_state 保存消抖后的物理状态；last_reported 保存上一轮已处理状态。
// 两者分离后，主循环可以只在边沿变化时发送 HID 事件。
static bool key_state[NUM_KEYS] = {false};
static bool last_reported[NUM_KEYS] = {false};
static unsigned long last_change[NUM_KEYS] = {0};
static bool fn_pressed = false;
static int8_t fn_source_key = -1;
static bool profile_switch_consumed[NUM_KEYS] = {false};
static unsigned long profile_notice_until = 0;
static bool display_dirty = true;
static KeyboardMode keyboard_mode = KeyboardMode::BLE;
static bool mode_switch_raw_usb = false;
static unsigned long mode_switch_changed_at = 0;
static bool usb_started = false;
static bool usb_mounted = false;
static uint8_t usb_prompt_frame = 0;
static unsigned long usb_prompt_frame_at = 0;
static bool oled_sleeping = false;
// 空闲阶段只关屏和灯，主循环仍能维持 BLE 连接或检测 USB 重新枚举。
static bool power_idle_active = false;
// 深睡唤醒按键只负责启动设备，必须等全部释放后才恢复正常 HID 扫描。
static bool sleep_wake_suppress_keys_until_release = false;
// 旋钮旋转使用媒体键短按状态机；旋钮按压是每套预设的第 9 个可配置输入。
static ConsumerAction encoderMediaAction = ConsumerAction::NONE;
static int8_t encoderVolumeSteps = 0;
static uint32_t encoderMediaAt = 0;
static bool encoderButtonHeld = false;
static InputFeedback inputFeedback;
static int8_t feedbackSteps = 0;
static bool feedbackKnob = false;
// 语音结束时仍按住的物理键必须先松开，不能在恢复扫描后补发旧按键。
static bool voiceSuppressKeysUntilRelease = false;
// 记录启动按住说话的输入。0～7 为 KEY1～KEY8，8 为旋钮按压。
static int8_t voiceTriggerInput = -1;
static uint32_t voiceKeyReleaseStartedAt = 0;

/** @brief 设备端设置菜单的页面状态。 */
enum class SettingsScreen : uint8_t {
    MAIN,
    PROFILE,
    OLED,
    OLED_PAGE,
    RGB,
    RGB_EFFECT,
    CONNECTION,
    USB_MIC,
    KEY_TEST,
    DEVICE_INFO,
    FACTORY_RESET,
};

constexpr uint8_t OLED_PAGE_COUNT = 7;
constexpr uint8_t USB_MIC_MENU_INDEX = 4;

/** @brief 设置菜单导航状态；waitForRelease 防止入菜单组合键被重复消费。 */
struct SettingsMenuState {
    bool active = false;
    bool waitForRelease = false;
    SettingsScreen screen = SettingsScreen::MAIN;
    uint8_t selection = 0;
    bool micTarget = false;
    ProfileResult micResult = ProfileResult::OK;
};

static SettingsMenuState settingsMenu;
static SettingsMenuAnimation::Controller settingsMenuAnimation;
static BrandIntroAnimation::Controller brandIntroAnimation;
// 只在品牌页从不可见变为可见时重启动画，电量或连接状态刷新不会重复触发。
static bool brandPageVisible = false;
// 页面被其他高优先级界面覆盖时暂停播放器，重新进入时从第一帧开始。
static bool oledAnimationActive = false;

// =============================================================================
// 硬件驱动与功能模块对象
// =============================================================================
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
OledRuntime oledRuntime;
OledAnimation oledAnimation;
BatteryMonitor batteryMonitor;
VoiceCapture voiceCapture;
PowerManager powerManager;

/** @brief 在标准 BLE HID 服务启动阶段追加 Vico OLED 状态 GATT 服务。 */
class VicoBleKeyboard : public BleKeyboard {
public:
    VicoBleKeyboard() : BleKeyboard("Vico Keyboard", "Apezer", 100) {}

    uint8_t connectionCount() {
        return isConnected() ? 1 : 0;
    }

protected:
    void onStarted(NimBLEServer *server) override {
        oledRuntime.beginBle(server);
    }

    void onDisconnect(NimBLEServer *server, NimBLEConnInfo &connInfo, int reason) override {
        oledRuntime.handleBleDisconnect(connInfo.getConnHandle());
        BleKeyboard::onDisconnect(server, connInfo, reason);
    }
};

VicoBleKeyboard bleKeyboard;
USBHIDKeyboard usbKeyboard;
USBHIDConsumerControl usbConsumer;
KeyProfileManager keyProfiles;
DeviceSettings deviceSettings;
OledTwinTransport oledTwin;

void applyOledSettings();
void applyRgbSettings();
void enterSettingsMenu();
void exitSettingsMenu();
void handleSettingsKeyPress(uint8_t index);
void handleSettingsEncoderSteps(int8_t steps);
void renderSettingsMenu();
void rebuildHidState();

// =============================================================================
// OLED 帧提交、唤醒和自动休眠
// =============================================================================

/** 将帧缓冲区推送到物理 OLED，然后截取该精确画面。 */
void commitOledFrame() {
    display.display();
    if (deviceSettings.data().oledTwinEnabled) {
        oledTwin.captureFrame(display.getBuffer(), OledTwinTransport::FRAME_BYTES);
    }
}

void restoreIdleOutputs() {
    // 恢复用户保存的 RGB 配置；若用户选择了“关闭”，灯带仍会保持关闭。
    if (power_idle_active) {
        power_idle_active = false;
        applyRgbSettings();
    }

    if (!oled_sleeping) return;
    display.ssd1306_command(SSD1306_DISPLAYON);
    oled_sleeping = false;
    display_dirty = true;
}

void wakeOled() {
    powerManager.noteActivity(millis());
    restoreIdleOutputs();
}

void updateOledSleep(unsigned long now) {
    if (oledRuntime.liveMic.active()) return;
    if (settingsMenu.active || oled_sleeping || oledTwin.music.screen()) return;
    const uint32_t timeout = deviceSettings.oledSleepMs();
    if (timeout != 0 && powerManager.idleMilliseconds(now) >= timeout) {
        display.ssd1306_command(SSD1306_DISPLAYOFF);
        oled_sleeping = true;
    }
}

void resetKeyTracking() {
    inputFeedback.reset();
    feedbackSteps = 0;
    feedbackKnob = false;
    encoderMediaAction = ConsumerAction::NONE;
    encoderVolumeSteps = 0;
    encoderButtonHeld = false;
    voiceTriggerInput = -1;
    voiceKeyReleaseStartedAt = 0;
    RotaryEncoder::discard();
    const unsigned long now = millis();
    for (uint8_t i = 0; i < NUM_KEYS; i++) {
        key_state[i] = false;
        last_reported[i] = false;
        last_change[i] = now;
    }
    fn_pressed = false;
    fn_source_key = -1;
    memset(profile_switch_consumed, 0, sizeof(profile_switch_consumed));
}

// =============================================================================
// USB/BLE 接口生命周期与拨片热切换
// =============================================================================
// 切换模式时先释放旧 HID 状态并关闭旧接口，再启动目标接口，避免修饰键残留
// 或 USB/BLE 协议栈同时持有同一组按键状态。

void startKeyboardInterface(KeyboardMode mode) {
    if (mode == KeyboardMode::USB) {
        usb_mounted = false;
        if (!usb_started) {
            // 必须在原生 USB 启动前注册 HID 接口。
            USB.manufacturerName("Apezer");
            USB.productName("Vico Keyboard");
            usbKeyboard.begin();
            usbConsumer.begin();
            oledTwin.begin(&keyProfiles, &oledRuntime, &voiceCapture, &oledAnimation);
            // 保持原有 HID 接口顺序；音频注册失败时仍尝试启动键盘。
            if (!UsbMicrophone::registerInterface()) log_e("UAC2 registration failed");
            usb_started = USB.begin();
        } else {
            tud_connect();
        }
    } else {
        // setBatteryLevel()在BLE服务创建前只更新缓存初值，服务启动时会自动发布。
        bleKeyboard.setBatteryLevel(batteryMonitor.valid() ? batteryMonitor.percent() : 0);
        bleKeyboard.begin();
    }
}

void stopKeyboardInterface(KeyboardMode mode) {
    if (mode == KeyboardMode::USB) {
        if (usb_started) {
            if (tud_ready()) {
                usbKeyboard.releaseAll();
                usbConsumer.release();
                delay(5);
            }
            oledTwin.resetSession();
            UsbMicrophone::disconnect();
            tud_disconnect();
            usb_mounted = false;
        }
    } else {
        oledRuntime.liveMic.stop();
        bleKeyboard.end();
        oledRuntime.endBle();
    }
}

void switchKeyboardMode(KeyboardMode next_mode) {
    if (next_mode == keyboard_mode) {
        return;
    }

    stopKeyboardInterface(keyboard_mode);
    delay(20);

    keyboard_mode = next_mode;
    resetKeyTracking();
    startKeyboardInterface(keyboard_mode);
    // 切换拨片可能使“仅保存”变成“需要重启”，必须让用户重新选择确认。
    if (settingsMenu.active && settingsMenu.screen == SettingsScreen::USB_MIC) {
        settingsMenu.selection = 0;
    }
    wakeOled();

    Serial.printf(
        "Keyboard mode switched to %s\n",
        keyboard_mode == KeyboardMode::USB ? "USB" : "BLE"
    );
    display_dirty = true;
}

void updateModeSwitch() {
    const bool raw_usb = digitalRead(MODE_SELECT_PIN) == HIGH;
    const unsigned long now = millis();

    if (raw_usb != mode_switch_raw_usb) {
        mode_switch_raw_usb = raw_usb;
        mode_switch_changed_at = now;
        return;
    }

    const KeyboardMode requested_mode = raw_usb
        ? KeyboardMode::USB
        : KeyboardMode::BLE;

    if (requested_mode != keyboard_mode &&
        now - mode_switch_changed_at >= MODE_DEBOUNCE_MS) {
        switchKeyboardMode(requested_mode);
    }
}

void updateUsbConnectionState(unsigned long now) {
    const bool usb_mode = keyboard_mode == KeyboardMode::USB && usb_started;
    const bool mounted_now = usb_mode && tud_mounted();

    // 电池供电时拔线可能只触发总线挂起。允许开始节能计时，但不把 Windows
    // 的短暂挂起当成拔线去重置 HID、麦克风或 VicoDeck 的订阅。
    if (powerManager.updateUsbHost(mounted_now && !tud_suspended(), now)) {
        restoreIdleOutputs();
    }
    if (!usb_mode) return;
    if (mounted_now != usb_mounted) {
        usb_mounted = mounted_now;
        if (!usb_mounted) oledTwin.resetSession();
        resetKeyTracking();
        display_dirty = true;
        Serial.printf(
            "USB host %s\n",
            usb_mounted ? "connected" : "disconnected"
        );
    }

    if (!usb_mounted && !oled_sleeping && now - usb_prompt_frame_at >= USB_PROMPT_FRAME_MS) {
        usb_prompt_frame_at = now;
        usb_prompt_frame = (usb_prompt_frame + 1) % 4;
        display_dirty = true;
    }
}

// =============================================================================
// HID 按键、修饰键和媒体键事件
// =============================================================================
// 这一层屏蔽 USB 与 BLE API 差异，上层只处理 KeyBinding 和物理按键边沿。

void pressHidKey(uint8_t keycode) {
    if (keyboard_mode == KeyboardMode::USB && usb_mounted) {
        // USBHIDKeyboard::press() 会为 Arduino 风格键码 0x80～0x87
        // 更新修饰键位图，但随后调用 pressRaw(0)。本项目使用的
        // ESP32 Arduino Core 中，pressRaw(0) 会直接退出且不发送报告，
        // 因此 Ctrl+GUI 这类仅含修饰键的绑定无法到达主机。
        //
        // 原始 HID 修饰键 Usage 为 0xE0～0xE7。通过 pressRaw() 发送时，
        // 会更新位图并立即传输报告；非修饰键仍使用库的常规转换逻辑。
        constexpr uint8_t ARDUINO_MODIFIER_FIRST = 0x80;
        constexpr uint8_t ARDUINO_MODIFIER_LAST = 0x87;
        constexpr uint8_t HID_MODIFIER_FIRST = 0xE0;

        if (keycode >= ARDUINO_MODIFIER_FIRST && keycode <= ARDUINO_MODIFIER_LAST) {
            const uint8_t raw_modifier =
                HID_MODIFIER_FIRST + (keycode - ARDUINO_MODIFIER_FIRST);
            usbKeyboard.pressRaw(raw_modifier);
        } else {
            usbKeyboard.press(keycode);
        }
    } else if (bleKeyboard.isConnected()) {
        bleKeyboard.press(keycode);
    }
}

void releaseAllHid() {
    // 普通按键重建报告/打开菜单时也会释放媒体键，同步结束旋钮短按。
    encoderMediaAction = ConsumerAction::NONE;
    encoderMediaAt = millis();
    if (keyboard_mode == KeyboardMode::USB && usb_mounted) {
        usbKeyboard.releaseAll();
        usbConsumer.release();
    } else if (bleKeyboard.isConnected()) {
        bleKeyboard.releaseAll();
    }
}

// =============================================================================
// BLE 与 USB 离线时的低功耗管理
// =============================================================================

/** @brief 返回是否有会让低电平唤醒立即触发的物理输入。 */
bool anySleepWakeInputPressed() {
    for (uint8_t index = 0; index < NUM_KEYS; ++index) {
        if (digitalRead(KEY_PINS[index]) == LOW) return true;
    }
    return digitalRead(RotaryEncoder::PIN_SWITCH) == LOW;
}

/** @brief 保留当前接口，只关闭高耗电外设；不要向已挂起的 USB 主机发送报告。 */
void enterPowerIdle() {
    if (power_idle_active) return;

    if (keyboard_mode == KeyboardMode::BLE) releaseAllHid();
    rbgLedSetEnabled(false);
    display.ssd1306_command(SSD1306_DISPLAYOFF);
    oled_sleeping = true;
    RotaryEncoder::discard();
    power_idle_active = true;
}

/** @brief 关闭实际启用的接口，深睡后由按键或旋钮按压唤醒。 */
[[noreturn]] void enterDeepPowerSleep() {
    enterPowerIdle();
    stopKeyboardInterface(keyboard_mode);

    uint64_t wakeMask = 1ULL << RotaryEncoder::PIN_SWITCH;
    for (uint8_t index = 0; index < NUM_KEYS; ++index) {
        wakeMask |= 1ULL << KEY_PINS[index];
    }
    powerManager.enterDeepSleep(wakeMask);
}

/** @brief 空闲 10 分钟关屏关灯，累计 20 分钟深睡。USB 主机在线时不执行。 */
void updatePowerSaving(uint32_t now) {
    if (oledRuntime.liveMic.active()) return;
    const auto stage = powerManager.stage(now);
    if (stage == PowerManager::Stage::ACTIVE || settingsMenu.active ||
        voiceCapture.active() || anySleepWakeInputPressed()) {
        return;
    }

    // TinyUSB 在独立任务中工作，避免本轮刚完成枚举就进入深睡。
    if (keyboard_mode == KeyboardMode::USB && usb_started && tud_ready()) return;
    if (stage == PowerManager::Stage::DEEP_SLEEP) enterDeepPowerSleep();
    enterPowerIdle();
}

void pressModifiers(uint8_t modifiers) {
    if (modifiers & MOD_CTRL) pressHidKey(KEY_LEFT_CTRL);
    if (modifiers & MOD_SHIFT) pressHidKey(KEY_LEFT_SHIFT);
    if (modifiers & MOD_ALT) pressHidKey(KEY_LEFT_ALT);
    if (modifiers & MOD_GUI) pressHidKey(KEY_LEFT_GUI);
}

uint16_t usbConsumerUsage(ConsumerAction action) {
    switch (action) {
        case ConsumerAction::PREVIOUS_TRACK: return CONSUMER_CONTROL_SCAN_PREVIOUS;
        case ConsumerAction::PLAY_PAUSE: return CONSUMER_CONTROL_PLAY_PAUSE;
        case ConsumerAction::NEXT_TRACK: return CONSUMER_CONTROL_SCAN_NEXT;
        case ConsumerAction::MUTE: return CONSUMER_CONTROL_MUTE;
        case ConsumerAction::VOLUME_DOWN: return CONSUMER_CONTROL_VOLUME_DECREMENT;
        case ConsumerAction::VOLUME_UP: return CONSUMER_CONTROL_VOLUME_INCREMENT;
        case ConsumerAction::STOP: return CONSUMER_CONTROL_STOP;
        case ConsumerAction::WWW_HOME: return CONSUMER_CONTROL_HOME;
        case ConsumerAction::LOCAL_BROWSER: return CONSUMER_CONTROL_LOCAL_BROWSER;
        case ConsumerAction::CALCULATOR: return CONSUMER_CONTROL_CALCULATOR;
        case ConsumerAction::WWW_BOOKMARKS: return CONSUMER_CONTROL_BOOKMARKS;
        case ConsumerAction::WWW_SEARCH: return CONSUMER_CONTROL_SEARCH;
        case ConsumerAction::WWW_STOP: return CONSUMER_CONTROL_BR_STOP;
        case ConsumerAction::WWW_BACK: return CONSUMER_CONTROL_BACK;
        case ConsumerAction::MEDIA_SELECT: return CONSUMER_CONTROL_CONFIGURATION;
        case ConsumerAction::EMAIL_READER: return CONSUMER_CONTROL_EMAIL_READER;
        default: return 0;
    }
}

void pressConsumer(ConsumerAction action) {
    if (keyboard_mode == KeyboardMode::USB && usb_mounted) {
        const uint16_t usage = usbConsumerUsage(action);
        if (usage != 0) usbConsumer.press(usage);
        return;
    }
    if (!bleKeyboard.isConnected()) return;

    switch (action) {
        case ConsumerAction::PREVIOUS_TRACK: bleKeyboard.press(KEY_MEDIA_PREVIOUS_TRACK); break;
        case ConsumerAction::PLAY_PAUSE: bleKeyboard.press(KEY_MEDIA_PLAY_PAUSE); break;
        case ConsumerAction::NEXT_TRACK: bleKeyboard.press(KEY_MEDIA_NEXT_TRACK); break;
        case ConsumerAction::MUTE: bleKeyboard.press(KEY_MEDIA_MUTE); break;
        case ConsumerAction::VOLUME_DOWN: bleKeyboard.press(KEY_MEDIA_VOLUME_DOWN); break;
        case ConsumerAction::VOLUME_UP: bleKeyboard.press(KEY_MEDIA_VOLUME_UP); break;
        case ConsumerAction::STOP: bleKeyboard.press(KEY_MEDIA_STOP); break;
        case ConsumerAction::WWW_HOME: bleKeyboard.press(KEY_MEDIA_WWW_HOME); break;
        case ConsumerAction::LOCAL_BROWSER: bleKeyboard.press(KEY_MEDIA_LOCAL_MACHINE_BROWSER); break;
        case ConsumerAction::CALCULATOR: bleKeyboard.press(KEY_MEDIA_CALCULATOR); break;
        case ConsumerAction::WWW_BOOKMARKS: bleKeyboard.press(KEY_MEDIA_WWW_BOOKMARKS); break;
        case ConsumerAction::WWW_SEARCH: bleKeyboard.press(KEY_MEDIA_WWW_SEARCH); break;
        case ConsumerAction::WWW_STOP: bleKeyboard.press(KEY_MEDIA_WWW_STOP); break;
        case ConsumerAction::WWW_BACK: bleKeyboard.press(KEY_MEDIA_WWW_BACK); break;
        case ConsumerAction::MEDIA_SELECT: bleKeyboard.press(KEY_MEDIA_CONSUMER_CONTROL_CONFIGURATION); break;
        case ConsumerAction::EMAIL_READER: bleKeyboard.press(KEY_MEDIA_EMAIL_READER); break;
        default: break;
    }
}

void pressBinding(const KeyBinding &binding) {
    if (binding.action == KeyActionType::KEYBOARD) {
        pressModifiers(binding.modifiers);
        if (binding.keycode != 0) pressHidKey(binding.keycode);
    } else if (binding.action == KeyActionType::CONSUMER) {
        pressConsumer(static_cast<ConsumerAction>(binding.consumer));
    }
}

/** @brief 返回当前传输是否已经建立语音接收通道。 */
bool voiceTransportReady() {
    return keyboard_mode == KeyboardMode::USB
        ? usb_mounted && !tud_suspended() && oledTwin.voiceReady()
        : bleKeyboard.isConnected() && oledRuntime.voiceReady();
}

/** @brief 由任意可配置输入启动最高优先级的按住说话会话。 */
void startVoiceFromInput(uint8_t inputIndex, uint32_t now) {
    // 原生模式只上报按压，不启动 PSRAM 录音，也不暂停键盘及显示刷新。
    if (keyboard_mode == KeyboardMode::USB && voiceTransportReady() &&
        oledTwin.startNativeVoice(inputIndex + 1)) return;
    releaseAllHid();
    encoderVolumeSteps = 0;
    // 即使接收端或麦克风尚未就绪，也要消费本次按压直到全部释放，避免用户
    // 一直按住时每隔错误提示周期重复启动失败的语音会话。
    voiceSuppressKeysUntilRelease = true;
    inputFeedback.reset();
    // 按住说话独占采样器和编码器，实时会话保留至传输结束或租约失效。
    oledRuntime.liveMic.pauseForVoice();
    const bool opus = keyboard_mode != KeyboardMode::USB && oledRuntime.voiceOpusRequested();
    if (voiceCapture.start(now, voiceTransportReady(), inputIndex + 1, opus)) {
        voiceTriggerInput = static_cast<int8_t>(inputIndex);
        voiceKeyReleaseStartedAt = 0;
    }
    display_dirty = true;
}

/**
 * @brief 语音独占期间仍检测物理按键触发源的松开边沿。
 *
 * 主循环在录音期间不会执行普通按键派发，因此这里直接读取触发键 GPIO，并使用
 * 独立的释放消抖计时。旋钮释放由 RotaryEncoder 的按钮状态机处理。
 */
void updateVoiceKeyRelease(uint32_t now) {
    if (!voiceCapture.recording() || voiceTriggerInput < 0 ||
        voiceTriggerInput >= VICO_KEY_COUNT) {
        voiceKeyReleaseStartedAt = 0;
        return;
    }

    if (digitalRead(KEY_PINS[voiceTriggerInput]) == LOW) {
        voiceKeyReleaseStartedAt = 0;
        return;
    }
    if (voiceKeyReleaseStartedAt == 0) {
        voiceKeyReleaseStartedAt = now;
        return;
    }
    if (now - voiceKeyReleaseStartedAt >= DEBOUNCE_MS) {
        voiceCapture.stop(now);
        voiceKeyReleaseStartedAt = 0;
    }
}

/**
 * @brief 将 EC11 旋转转换为音量短按，并派发可配置的旋钮按压动作。
 *
 * 旋钮按压与 KEY1～KEY8 共用 KeyBinding。默认是按住说话，也可配置为快捷键、
 * 系统功能或按住说话。录音期间丢弃旋转量，不发送其他 HID 动作。
 */
void updateEncoderMedia(uint32_t now) {
    const int8_t steps = RotaryEncoder::takeSteps();
    const RotaryEncoder::ButtonEvent buttonEvent = RotaryEncoder::updateButton(now);
    feedbackSteps = steps;
    if (buttonEvent != RotaryEncoder::ButtonEvent::NONE) {
        feedbackKnob = buttonEvent == RotaryEncoder::ButtonEvent::PRESSED;
    }
    if (steps != 0 || buttonEvent != RotaryEncoder::ButtonEvent::NONE) wakeOled();

    if (voiceCapture.active()) {
        encoderVolumeSteps = 0;
        encoderMediaAction = ConsumerAction::NONE;
        if (voiceTriggerInput == VICO_ENCODER_BUTTON_INDEX &&
            buttonEvent == RotaryEncoder::ButtonEvent::RELEASED && voiceCapture.recording()) {
            encoderButtonHeld = false;
            voiceCapture.stop(now);
        }
        return;
    }

    // 设置菜单独占旋转事件：顺时针向下、逆时针向上，不向主机发送音量报告。
    if (settingsMenu.active) {
        encoderButtonHeld = false;
        encoderVolumeSteps = 0;
        encoderMediaAction = ConsumerAction::NONE;
        if (steps != 0) handleSettingsEncoderSteps(steps);
        return;
    }

    if (buttonEvent == RotaryEncoder::ButtonEvent::PRESSED) {
        encoderButtonHeld = true;
        const KeyBinding &binding = keyProfiles.binding(VICO_ENCODER_BUTTON_INDEX);
        if (binding.action == KeyActionType::FN) {
            fn_pressed = true;
            fn_source_key = VICO_ENCODER_BUTTON_INDEX;
            rebuildHidState();
            return;
        }
        if (binding.action == KeyActionType::VOICE) {
            startVoiceFromInput(VICO_ENCODER_BUTTON_INDEX, now);
            return;
        }
        pressBinding(binding);
    } else if (buttonEvent == RotaryEncoder::ButtonEvent::RELEASED) {
        encoderButtonHeld = false;
        if (fn_source_key == VICO_ENCODER_BUTTON_INDEX) {
            fn_pressed = false;
            fn_source_key = -1;
        }
        rebuildHidState();
    }

    const bool connected = keyboard_mode == KeyboardMode::USB
        ? usb_mounted : bleKeyboard.isConnected();
    bool mediaKeyHeld = false;
    for (uint8_t i = 0; i < NUM_KEYS; ++i) {
        if (key_state[i] && !profile_switch_consumed[i] &&
            keyProfiles.binding(i).action == KeyActionType::CONSUMER) {
            mediaKeyHeld = true;
        }
    }
    if (encoderButtonHeld &&
        keyProfiles.binding(VICO_ENCODER_BUTTON_INDEX).action == KeyActionType::CONSUMER) {
        mediaKeyHeld = true;
    }
    if (!connected || settingsMenu.active || mediaKeyHeld) {
        // 菜单进入/按键变化已经调用 releaseAllHid()；离线时没有可发送的主机。
        if (!connected && keyboard_mode == KeyboardMode::BLE &&
            encoderMediaAction != ConsumerAction::NONE) {
            // BLE 库在断线后仍缓存媒体位；只清理旋钮所用位，防止重连带出旧动作。
            bleKeyboard.release(KEY_MEDIA_VOLUME_UP);
            bleKeyboard.release(KEY_MEDIA_VOLUME_DOWN);
            bleKeyboard.release(KEY_MEDIA_PLAY_PAUSE);
        }
        encoderVolumeSteps = 0;
        encoderMediaAction = ConsumerAction::NONE;
        // 只丢弃旋转输入。重置按压消抖会吞掉松开事件，导致主机一直收到音量长按。
        RotaryEncoder::discardRotation();
        return;
    }

    encoderVolumeSteps = constrain(static_cast<int>(encoderVolumeSteps) + steps, -32, 32);

    // USB 键盘与数字孪生共享端点，端点忙时下轮再发送，不能等待重试。
    if (keyboard_mode == KeyboardMode::USB && !tud_hid_ready()) return;
    if (encoderMediaAction != ConsumerAction::NONE) {
        if (now - encoderMediaAt < 20) return;
        if (keyboard_mode == KeyboardMode::USB) {
            if (!usbConsumer.release()) return;
        } else {
            switch (encoderMediaAction) {
                case ConsumerAction::VOLUME_UP: bleKeyboard.release(KEY_MEDIA_VOLUME_UP); break;
                case ConsumerAction::VOLUME_DOWN: bleKeyboard.release(KEY_MEDIA_VOLUME_DOWN); break;
                case ConsumerAction::PLAY_PAUSE: bleKeyboard.release(KEY_MEDIA_PLAY_PAUSE); break;
                default: break;
            }
        }
        encoderMediaAction = ConsumerAction::NONE;
        encoderMediaAt = now;
        return;
    }
    // 连续转动的每一步之间保留释放间隔，主机才能区分独立音量脉冲。
    if (now - encoderMediaAt < 12) return;
    const ConsumerAction action = encoderVolumeSteps > 0 ? ConsumerAction::VOLUME_UP
        : encoderVolumeSteps < 0 ? ConsumerAction::VOLUME_DOWN : ConsumerAction::NONE;
    if (action == ConsumerAction::NONE) return;
    if (keyboard_mode == KeyboardMode::USB) {
        if (!usbConsumer.press(usbConsumerUsage(action))) return;
    } else {
        pressConsumer(action);
    }
    encoderVolumeSteps += encoderVolumeSteps > 0 ? -1 : 1;
    encoderMediaAction = action;
    encoderMediaAt = now;
}

/** 根据物理按键状态重建完整 HID 报告，避免修饰键卡住。 */
void rebuildHidState() {
    releaseAllHid();
    for (uint8_t index = 0; index < NUM_KEYS; ++index) {
        if (!key_state[index] || profile_switch_consumed[index]) continue;
        pressBinding(keyProfiles.binding(index));
    }
    if (encoderButtonHeld) pressBinding(keyProfiles.binding(VICO_ENCODER_BUTTON_INDEX));
}

/** 激活键盘上选择的预设，并通知已连接的软件。 */
ProfileResult activateProfileFromKeyboard(uint8_t profileIndex) {
    const uint8_t previousProfile = keyProfiles.activeProfile();
    const ProfileResult result = keyProfiles.setActiveProfile(profileIndex);
    if (result == ProfileResult::OK && keyProfiles.activeProfile() != previousProfile) {
        oledTwin.notifyActiveProfileChanged();
        oledRuntime.notifyActiveProfileChanged();
    }
    return result;
}

void handleKeyPress(uint8_t index) {
    const KeyBinding &binding = keyProfiles.binding(index);
    if (binding.action == KeyActionType::FN) {
        fn_pressed = true;
        fn_source_key = index;
        rebuildHidState();
        return;
    }

    // KEY4 与 KEY8 保留为物理设置菜单组合，因此五套预设改用：
    // KEY1/2/3 -> P1/2/3，KEY7 -> P4，KEY6 -> P5。
    int8_t profileIndex = -1;
    if (index <= 2) profileIndex = index;
    else if (index == 6) profileIndex = 3;
    else if (index == 5) profileIndex = 4;

    if (fn_pressed && profileIndex >= 0) {
        profile_switch_consumed[index] = true;
        const ProfileResult result = activateProfileFromKeyboard(static_cast<uint8_t>(profileIndex));
        if (result == ProfileResult::OK) {
            profile_notice_until = millis() + 900;
            Serial.printf("Active profile changed to P%u\n", profileIndex + 1);
        }
        rebuildHidState();
        return;
    }

    // KEY5 只向后循环 OLED 页面，避免与 P4/P5 的快捷组合冲突。
    if (fn_pressed && index == 4) {
        profile_switch_consumed[index] = true;
        oledRuntime.cyclePage(1);
        display_dirty = true;
        rebuildHidState();
        return;
    }

    if (binding.action == KeyActionType::VOICE) {
        startVoiceFromInput(index, millis());
        return;
    }

    rebuildHidState();
}

void handleKeyRelease(uint8_t index) {
    if (voiceTriggerInput == static_cast<int8_t>(index) && voiceCapture.recording()) {
        voiceCapture.stop(millis());
    }
    if (index == fn_source_key) {
        fn_pressed = false;
        fn_source_key = -1;
    }
    profile_switch_consumed[index] = false;
    rebuildHidState();
}

// =============================================================================
// 开机画面与 USB 未连接提示
// =============================================================================

void showSplash() {
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);

    // 将 Claude 标志居中显示。
    display.drawBitmap(
        (SCREEN_WIDTH - CLAUDE_LOGO_WIDTH) / 2,
        (SCREEN_HEIGHT - CLAUDE_LOGO_HEIGHT) / 2,
        CLAUDE_LOGO_64X32,
        CLAUDE_LOGO_WIDTH,
        CLAUDE_LOGO_HEIGHT,
        SSD1306_WHITE
    );

    commitOledFrame();
}

// =============================================================================
// 通用按键框绘制
// =============================================================================

void drawKeyBox(uint8_t index, bool pressed) {
    // 使用两行四列网格。
    // 每个按键框为 28×13 像素，间距为 2 像素。
    const uint8_t box_w = 28;
    const uint8_t box_h = 13;
    const uint8_t gap = 2;
    const uint8_t start_x = 4;
    const uint8_t start_y = 16;

    uint8_t col = index % 4;
    uint8_t row = index / 4;
    uint8_t x = start_x + col * (box_w + gap);
    uint8_t y = start_y + row * (box_h + gap);

    if (pressed) {
        // 按下：填充按键框并反转标签颜色。
        display.fillRect(x, y, box_w, box_h, SSD1306_WHITE);
        display.setTextColor(SSD1306_BLACK);
    } else {
        // 释放：绘制空心按键框。
        display.drawRect(x, y, box_w, box_h, SSD1306_WHITE);
        display.setTextColor(SSD1306_WHITE);
    }

    // 将按键标签居中。
    display.setTextSize(1);
    // 将 6×8 字体标签居中放入 28×13 按键框。
    char label[5] = {};
    KeyProfileManager::labelForBinding(
        keyProfiles.binding(index),
        label,
        sizeof(label)
    );
    const uint8_t label_width = strlen(label) * 6;
    uint8_t text_x = x + (box_w - label_width) / 2;
    uint8_t text_y = y + (box_h - 8) / 2;
    display.setCursor(text_x, text_y);
    display.print(label);
}

void renderUsbConnectionPrompt() {
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);
    display.setTextSize(1);

    display.setCursor(40, 0);
    display.print("USB MODE");
    display.setCursor(104, 0);
    if (batteryMonitor.valid()) display.printf("%3u%%", batteryMonitor.percent());
    else display.print(" --%");
    display.drawLine(0, 11, 127, 11, SSD1306_WHITE);

    // 使用四帧动画让 USB 插头逐渐靠近主机端口。
    const uint8_t plug_x = 18 + usb_prompt_frame * 16;
    const uint8_t center_y = 31;

    display.drawLine(0, center_y, plug_x, center_y, SSD1306_WHITE);
    display.drawRect(plug_x, 24, 14, 15, SSD1306_WHITE);
    display.drawLine(plug_x + 14, 27, plug_x + 19, 27, SSD1306_WHITE);
    display.drawLine(plug_x + 14, 35, plug_x + 19, 35, SSD1306_WHITE);

    // 主机侧 USB 端口。
    display.drawRoundRect(96, 19, 31, 25, 3, SSD1306_WHITE);
    display.drawRect(103, 26, 17, 11, SSD1306_WHITE);
    display.drawLine(107, 29, 116, 29, SSD1306_WHITE);
    display.drawLine(107, 34, 116, 34, SSD1306_WHITE);

    display.setCursor(31, 54);
    display.print("PLUG IN USB");
    commitOledFrame();
}

// =============================================================================
// 设备端设置菜单
// =============================================================================
// KEY2/KEY6 上下移动，KEY4 确认，KEY5 返回，KEY8 退出。设置修改后立即写入
// DeviceSettings，并通过 Vendor HID/GATT 通知桌面软件保持双向一致。

void applyOledSettings() {
    const uint8_t contrast = static_cast<uint8_t>(
        deviceSettings.data().oledBrightness * 255UL / 100UL
    );
    display.ssd1306_command(SSD1306_SETCONTRAST);
    display.ssd1306_command(contrast);
}

void applyRgbSettings() {
    const auto &settings = deviceSettings.data();
    rbgLedSetEffect(settings.rgbEffect);
    rbgLedSetBrightness(settings.rgbBrightness);
    rbgLedSetSpeed(settings.rgbSpeed);
    rbgLedSetColor(settings.rgbRed, settings.rgbGreen, settings.rgbBlue);
    rbgLedSetRandomColor(settings.rgbRandomColor);
    rbgLedSetEnabled(settings.rgbEnabled);
}

uint8_t settingsItemCount(SettingsScreen screen) {
    switch (screen) {
        case SettingsScreen::MAIN: return 9;
        case SettingsScreen::PROFILE: return 6;
        case SettingsScreen::OLED: return 6;
        case SettingsScreen::OLED_PAGE: return OLED_PAGE_COUNT + 1;
        case SettingsScreen::RGB: return 5;
        case SettingsScreen::RGB_EFFECT: return RBG_EFFECT_COUNT + 1;
        case SettingsScreen::CONNECTION: return 4;
        case SettingsScreen::USB_MIC: return 2;
        case SettingsScreen::DEVICE_INFO: return 10;
        case SettingsScreen::FACTORY_RESET: return 2;
        case SettingsScreen::KEY_TEST: return 0;
    }
    return 0;
}

const char *settingsTitle(SettingsScreen screen) {
    switch (screen) {
        case SettingsScreen::MAIN: return "VICO SETTINGS";
        case SettingsScreen::PROFILE: return "PROFILE";
        case SettingsScreen::OLED: return "OLED";
        case SettingsScreen::OLED_PAGE: return "DISPLAY CONTENT";
        case SettingsScreen::RGB: return "RGB LIGHT";
        case SettingsScreen::RGB_EFFECT: return "RGB EFFECT";
        case SettingsScreen::CONNECTION: return "CONNECTION";
        case SettingsScreen::USB_MIC:
            if (settingsMenu.micResult == ProfileResult::BUSY) return "BUSY - TRY LATER";
            if (settingsMenu.micResult != ProfileResult::OK) return "SAVE FAILED";
            return settingsMenu.micTarget ? "ENABLE USB MIC?" : "DISABLE USB MIC?";
        case SettingsScreen::KEY_TEST: return "KEY TEST";
        case SettingsScreen::DEVICE_INFO: return "DEVICE INFO";
        case SettingsScreen::FACTORY_RESET: return "FACTORY RESET";
    }
    return "SETTINGS";
}

void settingsItemLabel(
    SettingsScreen screen,
    uint8_t index,
    char *destination,
    size_t destinationSize
) {
    static const char *const MAIN_ITEMS[] = {
        "PROFILE", "OLED", "RGB LIGHT", "CONNECTION",
        "USB MIC", "KEY TEST", "DEVICE INFO", "FACTORY RESET", "EXIT",
    };
    static const char *const SLEEP_LABELS[] = {
        "ALWAYS ON", "1 MIN", "5 MIN", "10 MIN",
    };
    static const char *const PAGE_LABELS[] = {
        "BRAND", "CODING", "SYSTEM", "CLOCK", "DEVICE", "PIXEL ART", "GIF ANIM",
    };

    destination[0] = '\0';
    switch (screen) {
        case SettingsScreen::MAIN:
            if (index == USB_MIC_MENU_INDEX) {
                snprintf(destination, destinationSize, "USB MIC %s", UsbMicrophone::configured() ? "ON" : "OFF");
            } else {
                snprintf(destination, destinationSize, "%s", MAIN_ITEMS[index]);
            }
            break;
        case SettingsScreen::USB_MIC:
            // 弹窗使用独立的双按钮布局，不绘制普通菜单列表。
            break;
        case SettingsScreen::PROFILE:
            if (index < VICO_PROFILE_COUNT) {
                snprintf(
                    destination,
                    destinationSize,
                    "P%u%s",
                    index + 1,
                    index == keyProfiles.activeProfile() ? "  ACTIVE" : ""
                );
            } else {
                snprintf(destination, destinationSize, "BACK");
            }
            break;
        case SettingsScreen::OLED:
            if (index == 0) snprintf(destination, destinationSize, "CONTENT %s", PAGE_LABELS[deviceSettings.data().oledPage]);
            if (index == 1) snprintf(destination, destinationSize, "BRIGHTNESS %u%%", deviceSettings.data().oledBrightness);
            if (index == 2) snprintf(destination, destinationSize, "SLEEP %s", SLEEP_LABELS[deviceSettings.data().oledSleepOption]);
            if (index == 3) snprintf(destination, destinationSize, "TWIN %s", deviceSettings.data().oledTwinEnabled ? "ON" : "OFF");
            if (index == 4) snprintf(destination, destinationSize, "CLAUDE AUTO %s", deviceSettings.data().oledAutoClaude ? "ON" : "OFF");
            if (index == 5) snprintf(destination, destinationSize, "BACK");
            break;
        case SettingsScreen::OLED_PAGE:
            if (index < OLED_PAGE_COUNT) {
                snprintf(
                    destination,
                    destinationSize,
                    "%s%s",
                    index == deviceSettings.data().oledPage ? "* " : "  ",
                    PAGE_LABELS[index]
                );
            } else {
                snprintf(destination, destinationSize, "BACK");
            }
            break;
        case SettingsScreen::RGB:
            if (index == 0) snprintf(destination, destinationSize, "FX %s", rbgLedGetEffectName());
            if (index == 1) snprintf(destination, destinationSize, "BRIGHTNESS %u%%", deviceSettings.data().rgbBrightness);
            if (index == 2) snprintf(destination, destinationSize, "SPEED %u%%", deviceSettings.data().rgbSpeed);
            if (index == 3) snprintf(destination, destinationSize, "LIGHT %s", deviceSettings.data().rgbEnabled ? "ON" : "OFF");
            if (index == 4) snprintf(destination, destinationSize, "BACK");
            break;
        case SettingsScreen::RGB_EFFECT:
            if (index < RBG_EFFECT_COUNT) {
                snprintf(
                    destination,
                    destinationSize,
                    "%s%s",
                    index == deviceSettings.data().rgbEffect ? "* " : "  ",
                    rbgLedEffectName(index)
                );
            } else {
                snprintf(destination, destinationSize, "BACK");
            }
            break;
        case SettingsScreen::CONNECTION:
            if (index == 0) snprintf(destination, destinationSize, "MODE %s", keyboard_mode == KeyboardMode::USB ? "USB" : "BLE");
            if (index == 1) snprintf(destination, destinationSize, "USB %s", usb_mounted ? "CONNECTED" : "NOT CONNECTED");
            if (index == 2) snprintf(destination, destinationSize, "BLE %s", bleKeyboard.isConnected() ? "CONNECTED" : "NOT CONNECTED");
            if (index == 3) snprintf(destination, destinationSize, "GPIO38 %s", mode_switch_raw_usb ? "HIGH" : "LOW");
            break;
        case SettingsScreen::DEVICE_INFO:
            if (index == 0) snprintf(destination, destinationSize, "FW %s", VicoFirmwareVersion::TEXT);
            if (index == 1) snprintf(destination, destinationSize, "PROTOCOL 2");
            if (index == 2) snprintf(destination, destinationSize, "PROFILE P%u", keyProfiles.activeProfile() + 1);
            if (index == 3) snprintf(destination, destinationSize, "MODE %s", keyboard_mode == KeyboardMode::USB ? "USB" : "BLE");
            if (index == 4) snprintf(destination, destinationSize, "LINK %s", (usb_mounted || bleKeyboard.isConnected()) ? "CONNECTED" : "OFFLINE");
            if (index == 5) snprintf(destination, destinationSize, "USB 3343:83CF");
            if (index == 6) snprintf(destination, destinationSize, "BLE VICO KEYBOARD");
            if (index == 7) snprintf(destination, destinationSize, "BATTERY %s", batteryMonitor.valid() ? "OK" : "NOT FOUND");
            if (index == 8) {
                if (batteryMonitor.valid()) snprintf(destination, destinationSize, "BAT %u%% %uMV", batteryMonitor.percent(), batteryMonitor.millivolts());
                else snprintf(destination, destinationSize, "BAT --%% ----MV");
            }
            if (index == 9) snprintf(destination, destinationSize, "NVS OK");
            break;
        case SettingsScreen::FACTORY_RESET:
            snprintf(destination, destinationSize, "%s", index == 0 ? "NO - CANCEL" : "YES - RESET ALL");
            break;
        case SettingsScreen::KEY_TEST:
            break;
    }
}

void drawSettingsList(
    SettingsScreen screen,
    uint8_t selection,
    int16_t xOffset,
    int16_t scroll,
    int16_t highlightY
) {
    const uint8_t count = settingsItemCount(screen);

    for (uint8_t item = 0; item < count; ++item) {
        const int16_t y = SettingsMenuAnimation::LIST_TOP +
            item * SettingsMenuAnimation::ROW_HEIGHT - scroll;
        if (y <= 10 || y >= SCREEN_HEIGHT) continue;

        display.setTextColor(SSD1306_WHITE);
        char label[22] = {};
        settingsItemLabel(screen, item, label, sizeof(label));
        display.setCursor(xOffset + 5, y + 2);
        display.print(item == selection ? "> " : "  ");
        display.print(label);
    }

    // 最后用反色方式绘制选中框。框移动经过文字时会自然反色，不会出现黑字悬空。
    display.fillRoundRect(xOffset, highlightY, 124, 12, 2, SSD1306_INVERSE);

    // 超过四项时显示细滚动条，让用户明确当前位置和列表长度。
    if (count > SettingsMenuAnimation::VISIBLE_ROWS) {
        constexpr int16_t trackTop = SettingsMenuAnimation::LIST_TOP;
        constexpr int16_t trackHeight = 49;
        const int16_t thumbHeight = trackHeight * SettingsMenuAnimation::VISIBLE_ROWS / count;
        const int16_t maxScroll =
            (count - SettingsMenuAnimation::VISIBLE_ROWS) * SettingsMenuAnimation::ROW_HEIGHT;
        const int16_t thumbY = trackTop + (trackHeight - thumbHeight) * scroll / maxScroll;
        display.drawFastVLine(xOffset + 126, trackTop, trackHeight, SSD1306_WHITE);
        display.fillRect(xOffset + 125, thumbY, 3, thumbHeight, SSD1306_WHITE);
    }
}

void drawSettingsScreen(
    SettingsScreen screen,
    uint8_t selection,
    int16_t xOffset,
    int16_t scroll,
    int16_t highlightY
) {
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setTextWrap(false);
    display.setCursor(xOffset, 0);
    display.print(settingsTitle(screen));
    display.drawLine(xOffset, 10, xOffset + 127, 10, SSD1306_WHITE);

    if (screen == SettingsScreen::KEY_TEST) {
        for (uint8_t index = 0; index < NUM_KEYS; ++index) {
            // KEY TEST 使用固定布局；页面滑动时通过整体平移画布坐标。
            const uint8_t column = index % 4;
            const uint8_t row = index / 4;
            const int16_t x = xOffset + column * 32;
            const int16_t y = 15 + row * 18;
            display.drawRect(x, y, 29, 15, SSD1306_WHITE);
            if (key_state[index]) display.fillRect(x + 2, y + 2, 25, 11, SSD1306_WHITE);
            display.setTextColor(key_state[index] ? SSD1306_BLACK : SSD1306_WHITE);
            display.setCursor(x + 7, y + 4);
            display.printf("K%u", index + 1);
        }
        display.setTextColor(SSD1306_WHITE);
        display.setCursor(xOffset, 54);
        display.print("K5 BACK  K8 EXIT");
    } else {
        drawSettingsList(screen, selection, xOffset, scroll, highlightY);
    }
}

/** @brief 原生麦克风切换确认框。默认字体每字符 6×8，正文每行最多 19 个字符。 */
void drawUsbMicDialog() {
    const bool restart = oledTwin.micChangeNeedsRestart();
    display.setTextSize(1);
    display.setTextWrap(false);
    const auto center = [](int16_t x, int16_t y, const char *text) {
        display.setCursor(x - 3 * static_cast<int16_t>(std::strlen(text)), y);
        display.print(text);
    };

    display.drawRoundRect(2, 0, 124, 64, 6, SSD1306_WHITE);
    if (oledTwin.restartPending()) {
        display.setTextColor(SSD1306_WHITE);
        center(64, 21, "Restarting...");
        center(64, 35, "Keep USB connected");
        return;
    }

    // 反白标题栏，正文说明本次确认的实际影响。
    display.fillRoundRect(2, 0, 124, 12, 6, SSD1306_WHITE);
    display.fillRect(2, 6, 124, 6, SSD1306_WHITE);
    display.setTextColor(SSD1306_BLACK);
    center(64, 2, settingsTitle(SettingsScreen::USB_MIC));
    display.setTextColor(SSD1306_WHITE);
    if (restart) {
        center(64, 14, "USB descriptors");
        center(64, 23, "will change.");
        center(64, 32, "Windows rescans");
        center(64, 41, "after restart.");
    } else {
        center(64, 17, "Applies next time");
        center(64, 27, "you use USB.");
        center(64, 37, "No restart needed.");
    }

    for (uint8_t i = 0; i < 2; ++i) {
        const bool selected = settingsMenu.selection == i;
        const int16_t x = 34 + 60 * i;
        if (selected) display.fillRoundRect(x - 28, 50, 56, 11, 3, SSD1306_WHITE);
        display.setTextColor(selected ? SSD1306_BLACK : SSD1306_WHITE);
        center(x, 52, i == 0 ? "CANCEL" : (restart ? "RESTART" : "SAVE"));
    }
    display.setTextColor(SSD1306_WHITE);
}

void renderSettingsMenu() {
    display.clearDisplay();
    const uint32_t now = millis();
    if (settingsMenu.screen == SettingsScreen::USB_MIC) {
        drawUsbMicDialog();
    } else if (settingsMenuAnimation.transitionActive()) {
        drawSettingsScreen(
            static_cast<SettingsScreen>(settingsMenuAnimation.fromScreen()),
            settingsMenuAnimation.fromSelection(),
            settingsMenuAnimation.outgoingOffset(now),
            settingsMenuAnimation.fromScroll(),
            settingsMenuAnimation.fromHighlightY()
        );
        drawSettingsScreen(
            settingsMenu.screen,
            settingsMenu.selection,
            settingsMenuAnimation.incomingOffset(now),
            settingsMenuAnimation.scroll(),
            settingsMenuAnimation.highlightY()
        );
    } else {
        drawSettingsScreen(
            settingsMenu.screen,
            settingsMenu.selection,
            0,
            settingsMenuAnimation.scroll(),
            settingsMenuAnimation.highlightY()
        );
    }
    commitOledFrame();
}

void openSettingsScreen(
    SettingsScreen screen,
    int8_t direction = 1,
    uint8_t initialSelection = 0
) {
    const uint32_t now = millis();
    const SettingsScreen previousScreen = settingsMenu.screen;
    const uint8_t previousSelection = settingsMenu.selection;
    // 弹窗直接浮现或关闭，不参与子菜单的横向滑动。
    if (screen == SettingsScreen::USB_MIC || previousScreen == SettingsScreen::USB_MIC) {
        settingsMenuAnimation.begin(now, initialSelection, settingsItemCount(screen));
    } else {
        settingsMenuAnimation.startPageTransition(
            now,
            static_cast<uint8_t>(previousScreen),
            previousSelection,
            settingsItemCount(previousScreen),
            initialSelection,
            settingsItemCount(screen),
            direction
        );
    }
    settingsMenu.screen = screen;
    settingsMenu.selection = initialSelection;
    display_dirty = true;
}

void enterSettingsMenu() {
    oledRuntime.liveMic.stop();
    releaseAllHid();
    wakeOled();
    settingsMenu.active = true;
    settingsMenu.waitForRelease = true;
    settingsMenu.screen = SettingsScreen::MAIN;
    settingsMenu.selection = 0;
    settingsMenuAnimation.begin(millis(), settingsMenu.selection, settingsItemCount(settingsMenu.screen));
    profile_notice_until = 0;
    display_dirty = true;
    Serial.println("Settings menu opened");
}

void exitSettingsMenu() {
    releaseAllHid();
    settingsMenu.active = false;
    settingsMenu.waitForRelease = false;
    settingsMenu.screen = SettingsScreen::MAIN;
    settingsMenu.selection = 0;
    display_dirty = true;
    powerManager.noteActivity(millis());
    Serial.println("Settings menu closed");
}

void settingsBack() {
    if (settingsMenu.screen == SettingsScreen::MAIN) {
        exitSettingsMenu();
    } else if (settingsMenu.screen == SettingsScreen::OLED_PAGE) {
        openSettingsScreen(SettingsScreen::OLED, -1, 0);
    } else if (settingsMenu.screen == SettingsScreen::RGB_EFFECT) {
        openSettingsScreen(SettingsScreen::RGB, -1, 0);
    } else if (settingsMenu.screen == SettingsScreen::USB_MIC) {
        openSettingsScreen(SettingsScreen::MAIN, -1, USB_MIC_MENU_INDEX);
    } else {
        openSettingsScreen(SettingsScreen::MAIN, -1);
    }
}

uint8_t nextQuarterStep(uint8_t value) {
    return value >= 100 ? 25 : value + 25;
}

void selectSettingsItem() {
    auto &settings = deviceSettings.edit();

    if (settingsMenu.screen == SettingsScreen::MAIN) {
        switch (settingsMenu.selection) {
            case 0: openSettingsScreen(SettingsScreen::PROFILE); return;
            case 1: openSettingsScreen(SettingsScreen::OLED); return;
            case 2: openSettingsScreen(SettingsScreen::RGB); return;
            case 3: openSettingsScreen(SettingsScreen::CONNECTION); return;
            case USB_MIC_MENU_INDEX:
                // 只预览目标值。默认选中取消，确认前不写 NVS、不打断当前连接。
                settingsMenu.micTarget = !UsbMicrophone::configured();
                settingsMenu.micResult = ProfileResult::OK;
                openSettingsScreen(SettingsScreen::USB_MIC);
                return;
            case 5: openSettingsScreen(SettingsScreen::KEY_TEST); return;
            case 6: openSettingsScreen(SettingsScreen::DEVICE_INFO); return;
            case 7: openSettingsScreen(SettingsScreen::FACTORY_RESET); return;
            case 8: exitSettingsMenu(); return;
        }
    }

    if (settingsMenu.screen == SettingsScreen::PROFILE) {
        if (settingsMenu.selection < VICO_PROFILE_COUNT) {
            activateProfileFromKeyboard(settingsMenu.selection);
        } else {
            settingsBack();
        }
    } else if (settingsMenu.screen == SettingsScreen::OLED) {
        if (settingsMenu.selection == 0) {
            openSettingsScreen(
                SettingsScreen::OLED_PAGE,
                1,
                settings.oledPage
            );
            return;
        } else if (settingsMenu.selection == 1) {
            settings.oledBrightness = nextQuarterStep(settings.oledBrightness);
            applyOledSettings();
        } else if (settingsMenu.selection == 2) {
            settings.oledSleepOption = (settings.oledSleepOption + 1) % 4;
        } else if (settingsMenu.selection == 3) {
            settings.oledTwinEnabled = !settings.oledTwinEnabled;
        } else if (settingsMenu.selection == 4) {
            settings.oledAutoClaude = !settings.oledAutoClaude;
            oledRuntime.setPageSettings(static_cast<OledPage>(settings.oledPage), settings.oledAutoClaude);
        } else {
            settingsBack();
        }
        deviceSettings.save();
    } else if (settingsMenu.screen == SettingsScreen::OLED_PAGE) {
        if (settingsMenu.selection < OLED_PAGE_COUNT) {
            settings.oledPage = settingsMenu.selection;
            oledRuntime.setPageSettings(
                static_cast<OledPage>(settings.oledPage),
                settings.oledAutoClaude
            );
            deviceSettings.save();
        }
        settingsBack();
        return;
    } else if (settingsMenu.screen == SettingsScreen::RGB) {
        if (settingsMenu.selection == 0) {
            openSettingsScreen(
                SettingsScreen::RGB_EFFECT,
                1,
                settings.rgbEffect
            );
            return;
        } else if (settingsMenu.selection == 1) {
            settings.rgbBrightness = nextQuarterStep(settings.rgbBrightness);
        } else if (settingsMenu.selection == 2) {
            settings.rgbSpeed = settings.rgbSpeed >= 200 ? 50 : settings.rgbSpeed + 50;
        } else if (settingsMenu.selection == 3) {
            settings.rgbEnabled = !settings.rgbEnabled;
        } else {
            settingsBack();
        }
        applyRgbSettings();
        deviceSettings.save();
    } else if (settingsMenu.screen == SettingsScreen::RGB_EFFECT) {
        if (settingsMenu.selection < RBG_EFFECT_COUNT) {
            settings.rgbEffect = settingsMenu.selection;
            applyRgbSettings();
            deviceSettings.save();
        }
        settingsBack();
        return;
    } else if (settingsMenu.screen == SettingsScreen::USB_MIC) {
        if (settingsMenu.selection == 0) {
            settingsBack();
            return;
        }
        settingsMenu.micResult = oledTwin.configureUsbMic(settingsMenu.micTarget);
        if (settingsMenu.micResult != ProfileResult::OK) {
            settingsMenu.selection = 0;
        } else if (!oledTwin.restartPending()) {
            settingsBack();
        }
    } else if (settingsMenu.screen == SettingsScreen::CONNECTION ||
               settingsMenu.screen == SettingsScreen::DEVICE_INFO) {
        settingsBack();
    } else if (settingsMenu.screen == SettingsScreen::FACTORY_RESET) {
        if (settingsMenu.selection == 1) {
            const uint8_t previousProfile = keyProfiles.activeProfile();
            keyProfiles.factoryReset();
            if (keyProfiles.activeProfile() != previousProfile) {
                oledTwin.notifyActiveProfileChanged();
                oledRuntime.notifyActiveProfileChanged();
            }
            deviceSettings.factoryReset();
            oledRuntime.clearCustomBitmap();
            // 用户动画属于设备个性化数据，恢复出厂时同时删除 SPIFFS 双槽。
            oledAnimation.deleteStoredAnimation(millis());
            oledAnimationActive = false;
            oledRuntime.configure(
                static_cast<OledPage>(deviceSettings.data().oledPage),
                deviceSettings.data().oledAutoClaude
            );
            applyOledSettings();
            applyRgbSettings();
            Serial.println("Factory settings restored");
        }
        settingsBack();
    }
    display_dirty = true;
}

void handleSettingsKeyPress(uint8_t index) {
    // 固定菜单控制键有意忽略当前用户预设。
    if (index == 7) { // KEY8：退出
        exitSettingsMenu();
        return;
    }
    if (index == 4) { // KEY5：返回
        settingsBack();
        return;
    }
    // 页面滑动仅持续 180ms；期间忽略导航键可避免连续确认造成层级错乱。
    if (settingsMenuAnimation.transitionActive()) return;
    if (settingsMenu.screen == SettingsScreen::KEY_TEST) {
        display_dirty = true;
        return;
    }

    const uint8_t count = settingsItemCount(settingsMenu.screen);
    if (index == 5 && count > 0) { // KEY6：向上
        settingsMenu.selection = settingsMenu.selection == 0
            ? count - 1
            : settingsMenu.selection - 1;
    } else if (index == 1 && count > 0) { // KEY2：向下
        settingsMenu.selection = (settingsMenu.selection + 1) % count;
    } else if (index == 3) { // KEY4：确认
        selectSettingsItem();
    }
    display_dirty = true;
}

/**
 * @brief 使用旋钮移动设置菜单选项。
 *
 * RotaryEncoder 正数表示顺时针，映射为向下；负数映射为向上。累计多步会一次
 * 消费，但仍由菜单动画从当前位置平滑追赶到目标位置。
 */
void handleSettingsEncoderSteps(int8_t steps) {
    if (steps == 0 || settingsMenuAnimation.transitionActive() ||
        settingsMenu.screen == SettingsScreen::KEY_TEST) {
        return;
    }

    const uint8_t count = settingsItemCount(settingsMenu.screen);
    if (count == 0) return;

    int16_t target = static_cast<int16_t>(settingsMenu.selection) + steps;
    target %= count;
    if (target < 0) target += count;
    settingsMenu.selection = static_cast<uint8_t>(target);
    display_dirty = true;
}

// =============================================================================
// OLED 运行时页面绘制
// =============================================================================
// 所有页面只读取 OledRuntimeSnapshot，不直接访问 BLE/USB 接收缓冲区。
// Coding 页面动画使用 millis() 计算当前帧，不维护额外动画队列。

const char *claudeStateDisplay(ClaudeState state) {
    switch (state) {
        case ClaudeState::READY: return "READY";
        case ClaudeState::WORKING: return "THINK";
        case ClaudeState::TOOL: return "TOOL";
        case ClaudeState::WAITING: return "INPUT";
        case ClaudeState::DONE: return "DONE";
        case ClaudeState::ERROR_STATE: return "ERROR";
        default: return "OFFLINE";
    }
}

const char *claudeActivityHint(ClaudeState state) {
    switch (state) {
        case ClaudeState::READY: return "WAITING FOR PROMPT";
        case ClaudeState::WORKING: return "CLAUDE IS THINKING";
        case ClaudeState::TOOL: return "RUNNING TOOL";
        case ClaudeState::WAITING: return "USER INPUT NEEDED";
        case ClaudeState::DONE: return "TASK FINISHED";
        case ClaudeState::ERROR_STATE: return "CHECK CLAUDE LOG";
        default: return "START CLAUDE CODE";
    }
}

void printClipped(const char *text, uint8_t maximumCharacters) {
    if (text == nullptr) return;
    for (uint8_t index = 0; text[index] != '\0' && index < maximumCharacters; ++index) {
        display.write(text[index]);
    }
}

/** @brief 在指定位置绘制固定四字符宽度的真实电池百分比。 */
void drawBatteryPercent(uint8_t x, uint8_t y) {
    display.setCursor(x, y);
    if (batteryMonitor.valid()) display.printf("%3u%%", batteryMonitor.percent());
    else display.print(" --%");
}

void drawClaudeOrbitPixel(uint8_t position) {
    constexpr uint8_t x = 94;
    constexpr uint8_t y = 11;
    constexpr uint8_t width = 34;
    constexpr uint8_t height = 20;
    if (position < width) {
        display.drawPixel(x + position, y, SSD1306_WHITE);
    } else if (position < width + height - 1) {
        display.drawPixel(x + width - 1, y + position - width + 1, SSD1306_WHITE);
    } else if (position < width * 2 + height - 2) {
        display.drawPixel(x + width - 2 - (position - width - height + 1), y + height - 1, SSD1306_WHITE);
    } else {
        display.drawPixel(x, y + height - 2 - (position - width * 2 - height + 2), SSD1306_WHITE);
    }
}

void drawClaudeThinkingAnimation(ClaudeState state) {
    if (state != ClaudeState::WORKING) return;
    constexpr uint8_t perimeter = 2 * (34 + 20) - 4;
    constexpr uint8_t segmentLength = 14;
    // 128×64 帧是参考项目 128×32 帧的两倍，降低刷新频率以减少 I2C 占用。
    const uint8_t frame = static_cast<uint8_t>(((millis() / 180) * 6) % perimeter);
    for (uint8_t index = 0; index < segmentLength; ++index) {
        drawClaudeOrbitPixel((frame + index) % perimeter);
    }
}

void drawRuntimeHeader(const char *title) {
    display.setTextColor(SSD1306_WHITE);
    display.setTextSize(1);
    display.setCursor(0, 0);
    display.print(title);
    drawBatteryPercent(104, 0);
    display.drawLine(0, 10, 127, 10, SSD1306_WHITE);
}

void drawMetricRow(const char *label, uint8_t value, uint8_t y) {
    display.setCursor(0, y);
    display.print(label);
    if (value <= 100) {
        display.setCursor(24, y);
        display.printf("%3u", value);
        display.drawRect(47, y, 80, 8, SSD1306_WHITE);
        const uint8_t width = static_cast<uint8_t>(value * 76UL / 100UL);
        if (width > 0) display.fillRect(49, y + 2, width, 4, SSD1306_WHITE);
    } else {
        display.setCursor(24, y);
        display.print(" --");
        display.drawRect(47, y, 80, 8, SSD1306_WHITE);
    }
}

/** @brief 将指定动画阶段映射到 0～1，并限制阶段边界。 */
float brandPhase(uint32_t elapsed, uint32_t start, uint32_t duration) {
    if (elapsed <= start) return 0.0f;
    if (elapsed >= start + duration) return 1.0f;
    return static_cast<float>(elapsed - start) / static_cast<float>(duration);
}

/** @brief 起止速度均为零的平滑插值，避免图形突然启动或停止。 */
float brandSmoothstep(float progress) {
    return progress * progress * (3.0f - 2.0f * progress);
}

/** @brief 快速进入、柔和减速的插值，用于品牌文字从左侧滑入。 */
float brandEaseOutCubic(float progress) {
    const float remaining = 1.0f - progress;
    return 1.0f - remaining * remaining * remaining;
}

/** @brief 按时间轴逐段绘制品牌页右侧折线。 */
void drawBrandGraph(float progress) {
    static constexpr int16_t POINTS[][2] = {
        {83, 28}, {90, 23}, {97, 32}, {104, 20}, {111, 29}, {124, 22},
    };
    constexpr uint8_t POINT_COUNT = sizeof(POINTS) / sizeof(POINTS[0]);
    constexpr uint8_t SEGMENT_COUNT = POINT_COUNT - 1;
    if (progress <= 0.0f) return;
    if (progress > 1.0f) progress = 1.0f;

    const float scaled = progress * SEGMENT_COUNT;
    uint8_t completed = static_cast<uint8_t>(scaled);
    if (completed > SEGMENT_COUNT) completed = SEGMENT_COUNT;
    for (uint8_t index = 0; index < completed; ++index) {
        display.drawLine(
            POINTS[index][0], POINTS[index][1],
            POINTS[index + 1][0], POINTS[index + 1][1],
            SSD1306_WHITE
        );
    }

    if (completed >= SEGMENT_COUNT) return;
    const float local = scaled - completed;
    const int16_t endX = static_cast<int16_t>(
        POINTS[completed][0] +
        (POINTS[completed + 1][0] - POINTS[completed][0]) * local + 0.5f
    );
    const int16_t endY = static_cast<int16_t>(
        POINTS[completed][1] +
        (POINTS[completed + 1][1] - POINTS[completed][1]) * local + 0.5f
    );
    display.drawLine(
        POINTS[completed][0], POINTS[completed][1],
        endX, endY,
        SSD1306_WHITE
    );
}

/**
 * @brief 绘制品牌页；进入页面后的第一秒使用约 30 FPS 开屏动画。
 *
 * 动画由顶部线条展开、VICO 滑入、折线生长和标语像素揭示组成。全部图形
 * 都实时绘制，不占用 SPIFFS，也不会为动画维护多帧位图。
 */
void renderBrandRuntimePage(uint32_t now) {
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);
    display.setTextWrap(false);

    if (!brandIntroAnimation.active()) {
        display.setTextSize(1);
        display.setCursor(1, 1);
        display.print(keyboard_mode == KeyboardMode::USB ? "USB" : "BLE");
        drawBatteryPercent(104, 1);
        display.drawLine(0, 10, 127, 10, SSD1306_WHITE);
        display.setTextSize(2);
        display.setCursor(4, 15);
        display.print("VICO");
        drawBrandGraph(1.0f);
        display.setTextSize(1);
        display.setCursor(5, 40);
        display.print("CREATE YOUR FLOW");
        commitOledFrame();
        return;
    }

    const uint32_t elapsed = brandIntroAnimation.elapsed(now);

    // 状态栏先出现，分隔线在最初 240ms 内从左向右平滑展开。
    if (elapsed >= 35) {
        display.setTextSize(1);
        display.setCursor(1, 1);
        display.print(keyboard_mode == KeyboardMode::USB ? "USB" : "BLE");
    }
    if (elapsed >= 90) drawBatteryPercent(104, 1);
    const float headerProgress = brandSmoothstep(brandPhase(elapsed, 0, 240));
    const int16_t headerEnd = static_cast<int16_t>(127.0f * headerProgress + 0.5f);
    if (headerEnd > 0) display.drawLine(0, 10, headerEnd, 10, SSD1306_WHITE);

    // VICO 从屏幕左侧滑入，使用 ease-out 让收尾更柔和。
    const float wordProgress = brandEaseOutCubic(brandPhase(elapsed, 70, 410));
    const int16_t wordX = static_cast<int16_t>(-38.0f + 42.0f * wordProgress + 0.5f);
    display.setTextSize(2);
    display.setCursor(wordX, 15);
    display.print("VICO");

    // 右侧折线在文字进入后逐像素生长，而不是按整段跳变。
    const float graphProgress = brandSmoothstep(brandPhase(elapsed, 230, 520));
    drawBrandGraph(graphProgress);

    // 标语先完整绘制，再用黑色遮罩逐像素揭示，得到比逐字符更顺滑的效果。
    const float subtitleProgress = brandSmoothstep(brandPhase(elapsed, 500, 390));
    display.setTextSize(1);
    display.setCursor(5, 40);
    display.print("CREATE YOUR FLOW");
    constexpr int16_t SUBTITLE_WIDTH = 96;
    const int16_t revealed = static_cast<int16_t>(SUBTITLE_WIDTH * subtitleProgress + 0.5f);
    if (revealed < SUBTITLE_WIDTH) {
        display.fillRect(5 + revealed, 39, SUBTITLE_WIDTH - revealed + 1, 10, SSD1306_BLACK);
    }

    commitOledFrame();
}

void renderClaudeRuntimePage(const OledRuntimeSnapshot &runtime) {
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);
    display.setTextSize(1);

    // Coding 页只保留与 Claude 工作流直接相关的信息。
    display.setCursor(0, 0);
    display.print("CLAUDE CODE");
    display.setCursor(82, 0);
    if (keyboard_mode == KeyboardMode::USB) display.print(usb_mounted ? "USB" : "---");
    else display.print(bleKeyboard.isConnected() ? "BLE" : "ADV");
    drawBatteryPercent(104, 0);
    display.drawLine(0, 9, 127, 9, SSD1306_WHITE);

    // 大状态文字和 Claude 图标形成第一视觉层级；思考时线段沿图标外圈流动。
    display.setTextSize(2);
    display.setCursor(0, 14);
    display.print(claudeStateDisplay(runtime.claudeState));
    display.setTextSize(1);
    display.drawBitmap(96, 13, CLAUDE_LOGO_32X16,
        CLAUDE_LOGO_SMALL_WIDTH, CLAUDE_LOGO_SMALL_HEIGHT, SSD1306_WHITE);
    drawClaudeThinkingAnimation(runtime.claudeState);
    display.drawLine(0, 32, 127, 32, SSD1306_WHITE);

    display.setCursor(0, 35);
    if (runtime.tool[0] != '\0') {
        display.print("TOOL ");
        printClipped(runtime.tool, 15);
    } else {
        printClipped(claudeActivityHint(runtime.claudeState), 21);
    }
    display.setCursor(0, 45);
    printClipped(runtime.text[0] != '\0' ? runtime.text : "Waiting for task", 21);

    display.setCursor(0, 55);
    if (runtime.activeSessions > 0) {
        const uint32_t age = runtime.activityAgeSeconds +
            (runtime.activityAgeReceivedAt == 0 ? 0 : (millis() - runtime.activityAgeReceivedAt) / 1000);
        display.printf("S:%u  LAST %02lu:%02lu", runtime.activeSessions, age / 60, age % 60);
    } else {
        display.print("HOOK READY");
    }
    commitOledFrame();
}

void renderSystemRuntimePage(const OledRuntimeSnapshot &runtime) {
    display.clearDisplay();
    drawRuntimeHeader("SYSTEM MONITOR");
    const bool fresh = runtime.computerOnline && millis() - runtime.receivedAt < 5000;
    drawMetricRow("CPU", fresh ? runtime.cpu : 0xFF, 15);
    drawMetricRow("GPU", fresh ? runtime.gpu : 0xFF, 28);
    drawMetricRow("RAM", fresh ? runtime.memory : 0xFF, 41);
    display.setCursor(0, 55);
    if (fresh && runtime.temperature <= 100) display.printf("TEMP %uC", runtime.temperature);
    else display.print(fresh ? "TEMP --" : "PC OFFLINE");
    display.setCursor(98, 55);
    display.printf("%02u:%02u", runtime.hour, runtime.minute);
    commitOledFrame();
}

void renderClockRuntimePage(const OledRuntimeSnapshot &runtime) {
    display.clearDisplay();
    drawRuntimeHeader("CLOCK");
    if (runtime.receivedAt == 0) {
        display.setCursor(35, 23);
        display.print("SYNC TIME");
        display.setCursor(17, 39);
        display.print("CONNECT VICO APP");
        commitOledFrame();
        return;
    }
    display.setTextSize(3);
    display.setCursor(18, 17);
    display.printf("%02u:%02u", runtime.hour, runtime.minute);
    display.setTextSize(1);
    static const char *const WEEKDAYS[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    display.setCursor(29, 50);
    display.printf("%02u-%02u  %s", runtime.month, runtime.day, WEEKDAYS[runtime.weekday]);
    commitOledFrame();
}

void renderDeviceRuntimePage() {
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);

    // 顶栏：标题和当前连接模式。
    display.setTextSize(1);
    display.setCursor(0, 0);
    display.print("Vico ESP32-S3");
    display.setCursor(84, 0);
    display.printf("P%u", keyProfiles.activeProfile() + 1);
    display.setCursor(104, 0);
    display.print(keyboard_mode == KeyboardMode::USB ? "USB" :
        (bleKeyboard.isConnected() ? "BLE" : "..."));
    display.drawLine(0, 12, 127, 12, SSD1306_WHITE);
    for (uint8_t index = 0; index < NUM_KEYS; ++index) drawKeyBox(index, key_state[index]);
    display.setCursor(0, 54);
    if (batteryMonitor.valid()) display.printf("BAT %u%%  %uMV", batteryMonitor.percent(), batteryMonitor.millivolts());
    else display.print("BATTERY NOT FOUND");
    commitOledFrame();
}

void renderCustomRuntimePage() {
    display.clearDisplay();
    display.drawBitmap(0, 0, oledRuntime.customBitmap(), 128, 64, SSD1306_WHITE);
    commitOledFrame();
}

/** @brief 将 SPIFFS 动画或内置回退动画的当前帧复制到 OLED。 */
void renderAnimationRuntimePage() {
    std::memcpy(
        display.getBuffer(),
        oledAnimation.frame(),
        OledAnimation::FRAME_BYTES
    );
    commitOledFrame();
}

void renderRuntimePage() {
    const uint32_t now = millis();
    const OledRuntimeSnapshot runtime = oledRuntime.snapshot();
    switch (oledRuntime.effectivePage(now)) {
        case OledPage::BRAND: renderBrandRuntimePage(now); break;
        case OledPage::CLAUDE: renderClaudeRuntimePage(runtime); break;
        case OledPage::SYSTEM: renderSystemRuntimePage(runtime); break;
        case OledPage::CLOCK: renderClockRuntimePage(runtime); break;
        case OledPage::DEVICE: renderDeviceRuntimePage(); break;
        case OledPage::CUSTOM: renderCustomRuntimePage(); break;
        case OledPage::ANIMATION: renderAnimationRuntimePage(); break;
    }
}

/**
 * @brief 返回品牌页此刻是否真正占据 OLED。
 *
 * 必须把设置菜单、语音、USB 提示、预设提示和休眠都视为“离开品牌页”，
 * 这样这些高优先级画面结束后返回品牌页时才会重新播放开屏动画。
 */
bool brandRuntimePageIsVisible(uint32_t now) {
    const bool profileNoticeActive = profile_notice_until != 0 &&
        static_cast<int32_t>(profile_notice_until - now) > 0;
    return !oledTwin.music.screen() && !voiceCapture.active() && !oledRuntime.liveMic.active() &&
        !settingsMenu.active &&
        !oled_sleeping &&
        !power_idle_active &&
        !profileNoticeActive &&
        !(keyboard_mode == KeyboardMode::USB && !usb_mounted) &&
        oledRuntime.effectivePage(now) == OledPage::BRAND;
}

/** @brief 绘制录音、排空或错误状态；语音会话期间覆盖普通 OLED 页面。 */
void renderVoiceCapturePage() {
    display.clearDisplay();
    display.setTextColor(SSD1306_WHITE);
    display.setTextSize(1);
    display.setCursor(0, 0);
    display.print("VOICE INPUT");
    display.setCursor(103, 0);
    display.print(keyboard_mode == KeyboardMode::USB ? "USB" : "BLE");
    display.drawLine(0, 12, 127, 12, SSD1306_WHITE);

    if (voiceCapture.recording()) {
        const uint32_t elapsed = voiceCapture.recordedMilliseconds(millis());
        display.setCursor(0, 18);
        display.printf("RECORDING  %02lu:%02lu", elapsed / 60000, (elapsed / 1000) % 60);
        display.drawRect(0, 32, 128, 10, SSD1306_WHITE);
        const uint8_t fill = static_cast<uint8_t>(voiceCapture.levelPercent() * 124 / 100);
        if (fill > 0) display.fillRect(2, 34, fill, 6, SSD1306_WHITE);
        display.setCursor(8, 52);
        display.print("RELEASE KEY TO SEND");
    } else if (voiceCapture.state() == VoiceCapture::State::ERROR_NOTICE) {
        display.setCursor(20, 22);
        display.print("VOICE NOT READY");
        display.setCursor(4, 42);
        display.print("CONNECT APP / CHECK MIC");
    } else {
        display.setCursor(22, 22);
        display.print("SENDING AUDIO");
        const uint32_t total = voiceCapture.capturedBytes();
        const uint8_t percent = total == 0
            ? 100
            : static_cast<uint8_t>(min<uint32_t>(100, voiceCapture.sentBytes() * 100 / total));
        display.drawRect(0, 37, 128, 10, SSD1306_WHITE);
        if (percent > 0) display.fillRect(2, 39, percent * 124 / 100, 6, SSD1306_WHITE);
        display.setCursor(52, 52);
        display.printf("%u%%", percent);
    }
    commitOledFrame();
}

// =============================================================================
// OLED 顶层页面调度
// =============================================================================
// 设置菜单、USB 插线提示和预设切换提示拥有更高显示优先级；其余时间交给
// OledRuntime::effectivePage() 决定品牌、Coding、性能等运行时页面。

void renderKeyStatus() {
    if (voiceCapture.active()) {
        renderVoiceCapturePage();
        return;
    }
    if (oledRuntime.liveMic.streaming()) {
        display.clearDisplay();
        display.setTextColor(SSD1306_WHITE);
        display.setCursor(0, 1);
        display.setTextSize(1);
        display.print("BLE MIC   OPUS 16K");
        display.drawLine(0, 12, 127, 12, SSD1306_WHITE);
        display.setCursor(40, 23);
        display.setTextSize(2);
        display.print("LIVE");
        display.setTextSize(1);
        display.setCursor(8, 51);
        display.print("STOP IN VICODECK");
        commitOledFrame();
        return;
    }
    if (settingsMenu.active) {
        renderSettingsMenu();
        return;
    }
    if (keyboard_mode == KeyboardMode::USB && !usb_mounted) {
        renderUsbConnectionPrompt();
        return;
    }

    if (profile_notice_until != 0 &&
        static_cast<int32_t>(profile_notice_until - millis()) > 0) {
        display.clearDisplay();
        display.setTextColor(SSD1306_WHITE);
        display.setTextSize(1);
        display.setCursor(31, 13);
        display.print("ACTIVE PROFILE");
        display.setTextSize(3);
        display.setCursor(46, 30);
        display.printf("P%u", keyProfiles.activeProfile() + 1);
        commitOledFrame();
        return;
    }

    // 临时图层让位于语音、菜单和系统提示，结束时原来的 OLED 页无需重新配置。
    const auto &music = oledTwin.music;
    if (music.screen()) {
        display.clearDisplay();
        display.drawBitmap(0, 0, music.bitmap, 128, 64, SSD1306_WHITE);
        if (music.spectrum()) {
            for (int i = 0; i < 8; ++i) {
                const int h = 1 + music.bands[i] * 32 / 255;
                display.fillRect(i * 16 + 2, 58 - h, 12, h, SSD1306_WHITE);
            }
        }
        if (music.progress) display.fillRect(0, 62, music.progress, 2, SSD1306_WHITE);
        commitOledFrame();
        return;
    }
    renderRuntimePage();
}

// =============================================================================
// Arduino 初始化入口
// =============================================================================

/** @brief 初始化串口、设置、OLED、按键、灯带以及开机选择的 HID 模式。 */
void setup() {
    Serial.begin(115200);
    pinMode(MODE_SELECT_PIN, INPUT_PULLDOWN);
    delay(10);
    keyboard_mode = digitalRead(MODE_SELECT_PIN) == HIGH
        ? KeyboardMode::USB
        : KeyboardMode::BLE;
    mode_switch_raw_usb = keyboard_mode == KeyboardMode::USB;
    mode_switch_changed_at = millis();

    Serial.printf(
        "=== Vico Keyboard ESP32-S3 (%s mode) ===\n",
        keyboard_mode == KeyboardMode::USB ? "USB" : "BLE"
    );

    // 初始化 I2C 和 OLED。
    Wire.begin(I2C_SDA, I2C_SCL);
    if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
        Serial.println("[FAIL] SSD1306 init failed!");
        while (true) delay(1000);
    }
    Serial.println("SSD1306 init OK");

    // SPIFFS 只保存动画资源；挂载或文件校验失败时自动使用内置宇航员示例。
    oledAnimation.begin(millis());

    deviceSettings.begin();
    UsbMicrophone::loadSettings();
    oledRuntime.begin();
    oledRuntime.attachVoiceCapture(&voiceCapture);
    oledRuntime.configure(
        static_cast<OledPage>(deviceSettings.data().oledPage),
        deviceSettings.data().oledAutoClaude
    );
    applyOledSettings();
    powerManager.noteActivity(millis());

    // 在键盘接口启动前加载五套可编辑预设。
    keyProfiles.begin();
    oledRuntime.attachKeyProfiles(&keyProfiles);

    // 初始化按键输入引脚。
    for (uint8_t i = 0; i < NUM_KEYS; i++) {
        pinMode(KEY_PINS[i], INPUT_PULLUP);
    }

    // 初始化 EC11：A/B 双相中断，按压开关由主循环消抖。
    RotaryEncoder::begin();
    // 初始化 RGB 灯带。
    rbgLedInit();
    applyRgbSettings();

    // GPIO14通过100K/100K分压读取单节锂电池；初值同时提供给BLE和USB协议。
    batteryMonitor.begin();
    bleKeyboard.setBatteryLevel(batteryMonitor.valid() ? batteryMonitor.percent() : 0);
    oledTwin.notifyBatteryChanged(
        batteryMonitor.valid() ? batteryMonitor.percent() : 0,
        batteryMonitor.valid() ? batteryMonitor.millivolts() : 0
    );

    startKeyboardInterface(keyboard_mode);
    // 麦克风 I2S 在首次按住说话或系统请求录音时才安装。
    voiceCapture.begin();

    // 跳过 Claude Code 开机画面；若默认页面是品牌页，则从开屏动画第 0 帧开始。
    const uint32_t initialDisplayAt = millis();
    brandPageVisible = brandRuntimePageIsVisible(initialDisplayAt);
    if (brandPageVisible) brandIntroAnimation.begin(initialDisplayAt);
    renderKeyStatus();
    display_dirty = false;

    // 深睡唤醒的按键只负责启动设备；全部释放后才允许发送新的 HID 输入。
    sleep_wake_suppress_keys_until_release = PowerManager::wokeFromDeepSleep();
}

// =============================================================================
// Arduino 主循环
// =============================================================================
// 执行顺序经过刻意安排：先推进灯效和连接状态，再扫描/发送按键，之后才绘制
// OLED 和发送数字孪生分片，使显示与后台通信不会抢在键盘输入之前。

/** 完成 HID 派发后再发送一份物理快照；录音期间由语音协议接管。 */
static void updateInputFeedback(uint32_t now) {
    if (voiceCapture.active() || !voiceTransportReady()) {
        inputFeedback.reset();
        return;
    }
    uint8_t mask = 0;
    for (uint8_t i = 0; i < NUM_KEYS; ++i) {
        if (key_state[i]) mask |= 1U << i;
    }
    inputFeedback.sample(now, mask, feedbackKnob, feedbackSteps);
    const auto *report = inputFeedback.front();
    if (!report) return;
    const uint8_t payload[] = {report->keys, report->knob, report->delta};
    const bool sent = keyboard_mode == KeyboardMode::USB
        ? oledTwin.sendInputState(payload) : oledRuntime.sendInputState(payload);
    if (sent) inputFeedback.sent();
}

/** @brief 非阻塞调度连接、按键、设置、OLED、RGB 和数字孪生任务。 */
void loop() {
    // 已确认重启后只排空 HID 应答，避免在短暂的等待期间又启动录音或切换模式。
    if (oledTwin.restartPending()) {
        oledTwin.update(keyboard_mode == KeyboardMode::USB && usb_mounted);
        delay(1);
        return;
    }
    // 语音会话期间冻结拨片切换，避免传输中途销毁当前 USB/BLE 接口。
    if (!voiceCapture.active()) updateModeSwitch();
    unsigned long now = millis();
    updateUsbConnectionState(now);
    UsbMicrophone::service(keyboard_mode == KeyboardMode::USB && usb_mounted);

    // 只有按住说话会独占输入；无线麦克风模式继续扫描按键、处理拨片和音量。
    bool liveMicStarted = false;
    if (keyboard_mode == KeyboardMode::BLE) {
        const bool wasActive = oledRuntime.liveMic.active();
        const bool wasStreaming = oledRuntime.liveMic.streaming();
        oledRuntime.updateLiveMic(!settingsMenu.active);
        liveMicStarted = !wasStreaming && oledRuntime.liveMic.streaming();
        if (liveMicStarted || (wasActive && !oledRuntime.liveMic.active())) {
            wakeOled();
            display_dirty = true;
        }
        now = millis();
    }

    // 语音独占期间仍需观察触发按键何时松开；随后派发旋钮按压与旋转事件。
    updateVoiceKeyRelease(now);
    updateEncoderMedia(now);
    // 即使按住期间切换了预设或进入菜单，也以最初的物理触发源为准。
    static uint32_t nativeReleasedAt = 0;
    const uint8_t trigger = oledTwin.nativeTrigger();
    if (!trigger || (trigger == VICO_ENCODER_BUTTON_INDEX + 1
        ? feedbackKnob : digitalRead(KEY_PINS[trigger - 1]) == LOW)) {
        nativeReleasedAt = 0;
    } else if (!nativeReleasedAt) {
        nativeReleasedAt = now;
    } else if (now - nativeReleasedAt >= DEBOUNCE_MS) {
        oledTwin.stopNativeVoice();
        nativeReleasedAt = 0;
    }
    if (voiceCapture.active()) {
        // 语音会话期间停止临时灯效，防止灯光卡在最后一帧。
        if (oledTwin.music.lights()) {
            oledTwin.music.reset();
            rbgLedUpdate();
        }
        // 先标记品牌页已离开，语音结束后回到品牌页时从第 0 帧重新进入。
        if (brandPageVisible) {
            brandPageVisible = false;
            brandIntroAnimation.stop();
        }
        // 拔线时待发送的语音可能永远排不空，退出独占流程后才能继续管理休眠。
        if (!voiceTransportReady() && voiceCapture.state() != VoiceCapture::State::ERROR_NOTICE) {
            voiceCapture.abort(VoiceCapture::ErrorCode::TRANSPORT_UNAVAILABLE);
        }

        voiceCapture.update(now);
        if (keyboard_mode == KeyboardMode::USB) {
            oledTwin.update(usb_mounted);
        } else {
            oledRuntime.updateBleVoice(now);
        }

        if (voiceCapture.takeDisplayDirty()) display_dirty = true;
        if (display_dirty) {
            display_dirty = false;
            renderKeyStatus();
        }

        // END/ERROR 包发送完成后恢复输入状态；会话期间产生的物理按键边沿全部丢弃。
        if (!voiceCapture.active()) {
            resetKeyTracking();
            display_dirty = true;
        }
        return;
    }

    if (profile_notice_until != 0 &&
        static_cast<int32_t>(now - profile_notice_until) >= 0) {
        profile_notice_until = 0;
        display_dirty = true;
    }

    // 非阻塞更新 RGB 灯效。
    if (oledTwin.music.update(now)) {
        if (oledTwin.music.screen() && oled_sleeping) wakeOled();
        if (!settingsMenu.active && !profile_notice_until) display_dirty = true;
    }
    rbgLedUpdate(oledTwin.music.lights() ? oledTwin.music.rgb : nullptr);

    // 扫描全部按键并进行消抖。
    bool changed = false;
    for (uint8_t i = 0; i < NUM_KEYS; i++) {
        bool raw = (digitalRead(KEY_PINS[i]) == LOW);

        if (raw != key_state[i] && (now - last_change[i]) >= DEBOUNCE_MS) {
            key_state[i] = raw;
            last_change[i] = now;
            // 空闲态会临时关闭灯带。按下边沿先恢复用户的 RGB 总开关，再触发
            // 对应灯珠，保证唤醒设备的第一次按键也能显示按键渐隐效果。
            if (raw) {
                wakeOled();
                rbgLedTriggerKey(i);
            }
            changed = true;
        }
    }

    if (voiceSuppressKeysUntilRelease) {
        bool anyPressed = false;
        for (uint8_t i = 0; i < NUM_KEYS; ++i) {
            anyPressed |= key_state[i];
            last_reported[i] = key_state[i];
        }
        if (!anyPressed) voiceSuppressKeysUntilRelease = false;
        // 语音期间发生的所有按键边沿都被视为已消费，不允许恢复后补发。
        changed = false;
    }

    if (sleep_wake_suppress_keys_until_release) {
        bool anyPressed = false;
        for (uint8_t i = 0; i < NUM_KEYS; ++i) {
            anyPressed |= key_state[i];
            last_reported[i] = key_state[i];
        }
        anyPressed |= digitalRead(RotaryEncoder::PIN_SWITCH) == LOW;
        if (!anyPressed) sleep_wake_suppress_keys_until_release = false;
        changed = false;
    }

    if (changed) wakeOled();

    // KEY4 + KEY8 是物理系统组合键，不受用户映射影响。
    if (!settingsMenu.active && key_state[3] && key_state[7] &&
        (!last_reported[3] || !last_reported[7])) {
        enterSettingsMenu();
    }

    if (changed) {
        if (settingsMenu.active) {
            if (settingsMenu.waitForRelease) {
                bool anyPressed = false;
                for (bool pressed : key_state) anyPressed |= pressed;
                settingsMenu.waitForRelease = anyPressed;
            } else {
                for (uint8_t i = 0; i < NUM_KEYS; i++) {
                    if (key_state[i] && !last_reported[i]) {
                        handleSettingsKeyPress(i);
                        if (!settingsMenu.active) break;
                    }
                }
            }
        } else {
            // 正常模式通过 USB 或蓝牙 HID 发送当前预设。
            for (uint8_t i = 0; i < NUM_KEYS; i++) {
                if (key_state[i] && !last_reported[i]) {
                    handleKeyPress(i);
                } else if (!key_state[i] && last_reported[i]) {
                    handleKeyRelease(i);
                }
                // 语音动作立即取得独占权，不再派发同一轮扫描中的其他按键。
                if (voiceCapture.active()) break;
            }
        }

        for (uint8_t i = 0; i < NUM_KEYS; i++) {
            last_reported[i] = key_state[i];
        }
        display_dirty = true;
    }

    // 旋钮唤醒可能刷新活动时间，重新取时避免后续休眠计算使用较早的 now。
    now = millis();
    updateInputFeedback(now);

    // 按键扫描和HID发送完成后再做低频ADC采样，避免电池测量增加输入路径延迟。
    // 只有百分比、有效状态或至少10mV的显示值变化时，才刷新OLED和通知主机。
    if (batteryMonitor.update(now)) {
        display_dirty = true;
        if (keyboard_mode == KeyboardMode::BLE) {
            bleKeyboard.setBatteryLevel(batteryMonitor.valid() ? batteryMonitor.percent() : 0);
        }
        oledTwin.notifyBatteryChanged(
            batteryMonitor.valid() ? batteryMonitor.percent() : 0,
            batteryMonitor.valid() ? batteryMonitor.millivolts() : 0
        );
    }

    updateOledSleep(now);

    if (oledRuntime.takeDirty()) display_dirty = true;

    // 只在品牌页真正“进入”时启动一次动画。普通运行数据、电量或连接状态更新
    // 只重绘当前帧，不会把开屏动画反复重置到第 0 帧。
    const bool brandVisibleNow = brandRuntimePageIsVisible(now);
    if (brandVisibleNow != brandPageVisible) {
        brandPageVisible = brandVisibleNow;
        if (brandPageVisible) brandIntroAnimation.begin(now);
        else brandIntroAnimation.stop();
        display_dirty = true;
    }
    if (brandPageVisible && brandIntroAnimation.update(now)) display_dirty = true;

    // 菜单动画仅在达到下一帧间隔时请求 OLED 重绘，不阻塞本轮按键和通信任务。
    if (settingsMenu.active && settingsMenu.screen != SettingsScreen::USB_MIC && settingsMenuAnimation.update(
            now,
            settingsMenu.selection,
            settingsItemCount(settingsMenu.screen))) {
        display_dirty = true;
    }
    OledPage changedPage = OledPage::BRAND;
    bool changedAutoClaude = true;
    if (oledRuntime.takeSettingsChange(changedPage, changedAutoClaude)) {
        wakeOled();
        auto &settings = deviceSettings.edit();
        settings.oledPage = static_cast<uint8_t>(changedPage);
        settings.oledAutoClaude = changedAutoClaude;
        deviceSettings.save();
        oledTwin.notifyRuntimeSettingsChanged(changedPage, changedAutoClaude);
        display_dirty = true;
    }

    // USB Vendor HID 与蓝牙 GATT 共用同一份 RGB 设置包。
    // 灯效立即应用；停止调整 750ms 后再合并写入 NVS，避免频繁擦写 Flash。
    static bool rgbSettingsSavePending = false;
    static uint32_t rgbSettingsChangedAt = 0;
    RgbRuntimeSettings changedRgb = {};
    if (oledRuntime.takeRgbSettingsChange(changedRgb)) {
        wakeOled();
        auto &settings = deviceSettings.edit();
        settings.rgbEffect = changedRgb.effect;
        settings.rgbBrightness = changedRgb.brightness;
        settings.rgbSpeed = changedRgb.speed;
        settings.rgbEnabled = changedRgb.enabled;
        settings.rgbRed = changedRgb.red;
        settings.rgbGreen = changedRgb.green;
        settings.rgbBlue = changedRgb.blue;
        settings.rgbRandomColor = changedRgb.randomColor;
        applyRgbSettings();
        rgbSettingsSavePending = true;
        rgbSettingsChangedAt = now;
    }
    if (rgbSettingsSavePending && now - rgbSettingsChangedAt >= 750) {
        deviceSettings.save();
        rgbSettingsSavePending = false;
    }

    // Coding 页面思考动画约 5.5 FPS；其他状态每秒刷新一次 LAST 时间。
    static uint32_t lastClaudeAnimationAt = 0;
    const OledRuntimeSnapshot animationRuntime = oledRuntime.snapshot();
    if (!settingsMenu.active && !oledTwin.music.screen() && oledRuntime.effectivePage(now) == OledPage::CLAUDE) {
        const uint32_t refreshInterval = animationRuntime.claudeState == ClaudeState::WORKING ? 180 : 1000;
        if (now - lastClaudeAnimationAt >= refreshInterval) {
            lastClaudeAnimationAt = now;
            display_dirty = true;
        }
    }

    // GIF 动画从 SPIFFS 逐帧读取并按文件中的时长非阻塞播放；没有用户动画时
    // 使用内置宇航员示例。这里只在播放器产生新帧时请求 OLED 重绘。
    const bool animationVisible =
        !oledRuntime.liveMic.active() &&
        !oledTwin.music.screen() &&
        !settingsMenu.active &&
        !oled_sleeping &&
        !power_idle_active &&
        profile_notice_until == 0 &&
        !(keyboard_mode == KeyboardMode::USB && !usb_mounted) &&
        oledRuntime.effectivePage(now) == OledPage::ANIMATION;
    if (animationVisible) {
        if (!oledAnimationActive) {
            oledAnimationActive = true;
            oledAnimation.restart(now);
        }
        if (oledAnimation.update(now)) display_dirty = true;
    } else {
        // 再次进入页面时从第 0 帧开始，避免从循环中间突然出现。
        oledAnimationActive = false;
    }

    if (oledTwin.takeAnimationChanged()) {
        oledAnimationActive = false;
        display_dirty = true;
    }

    // 前面的 GATT/USB 设置处理可能已经刷新活动时间，因此这里重新读取时钟。
    now = millis();
    updatePowerSaving(now);
    now = millis();

    // 不进入显式 Light-sleep，保留 BLE HID/GATT、USB 枚举和物理输入检测。
    if (power_idle_active) {
        delay(10);
        return;
    }

    // 采音页面是静态画面，不让后台动画反复占用 I2C 总线。
    if (oledRuntime.liveMic.streaming()) display_dirty = liveMicStarted;

    // 蓝牙未连接时定期刷新界面。
    if (keyboard_mode == KeyboardMode::BLE && !bleKeyboard.isConnected() &&
        !settingsMenu.active) {
        static unsigned long last_draw = 0;
        // 品牌开屏动画会以约 30 FPS 设置 display_dirty；其他页面仍维持原来的
        // 500ms 离线刷新节拍，避免无意义地占用 I2C 总线。
        if (display_dirty || now - last_draw > 500) {
            last_draw = now;
            display_dirty = false;
            renderKeyStatus();
        }
        return;
    }

    // 按键状态变化后刷新 OLED。
    if (display_dirty) {
        display_dirty = false;
        renderKeyStatus();
    }

    // 仅在按键报告和 OLED 绘制完成后处理数字孪生流量。
    // 每次循环中，update() 最多发送一份 63 字节 Vendor HID 报告。
    oledTwin.update(keyboard_mode == KeyboardMode::USB && usb_mounted);

    if (oledTwin.takeProfileChanged()) {
        wakeOled();
        releaseAllHid();
        resetKeyTracking();
        profile_notice_until = millis() + 900;
        display_dirty = true;
    }

    // 蓝牙 GATT 与 USB 预设事务采用相同的提交后刷新流程。只在完整预设
    // 已通过 CRC 校验并写入 NVS 后重建 HID 状态，按键扫描不会看到半套配置。
    if (oledRuntime.takeProfileChanged()) {
        wakeOled();
        releaseAllHid();
        resetKeyTracking();
        profile_notice_until = millis() + 900;
        display_dirty = true;
    }
}

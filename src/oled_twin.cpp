/**
 * @file oled_twin.cpp
 * @brief 实现 USB Vendor HID 命令处理和 SSD1306 帧分片发送状态机。
 */

#include "oled_twin.h"
#include "usb_microphone.h"
#include "firmware_version.h"

#include <cstring>
#include "tusb.h"

namespace {
// =============================================================================
// 协议与固件能力常量
// =============================================================================
constexpr uint8_t PROTOCOL_VERSION = 4;
constexpr uint8_t PROFILE_VERSION = 2;
constexpr uint8_t DISPLAY_WIDTH = 128;
constexpr uint8_t DISPLAY_HEIGHT = 64;
constexpr uint8_t SSD1306_PAGE_LAYOUT = 1;
}

// =============================================================================
// 生命周期、事件合并与帧捕获
// =============================================================================

void OledTwinTransport::begin(
    KeyProfileManager *profiles,
    OledRuntime *runtime,
    VoiceCapture *voiceCapture,
    OledAnimation *animation
) {
    if (started_) return;

    profiles_ = profiles;
    runtime_ = runtime;
    voiceCapture_ = voiceCapture;
    animation_ = animation;

    // 一张自定义像素画会连续发送 42 份报告。接收队列必须能完整容纳
    // 一次突发传输，否则 TinyUSB 来不及逐包处理时会丢失中间分片。
    vendor_.setRxBufferSize(4096);
    vendor_.begin();
    started_ = true;
}

bool OledTwinTransport::takeProfileChanged() {
    const bool changed = profileChanged_;
    profileChanged_ = false;
    return changed;
}

bool OledTwinTransport::takeAnimationChanged() {
    const bool changed = animationChanged_;
    animationChanged_ = false;
    return changed;
}

void OledTwinTransport::notifyActiveProfileChanged() {
    // 只保留一个合并事件。如果端点就绪前用户多次切换，
    // 主机只需要最终的活动槽位。
    if (profiles_ != nullptr) profileEventPending_ = true;
}

void OledTwinTransport::notifyRuntimeSettingsChanged(OledPage page, bool autoClaude) {
    runtimePage_ = static_cast<uint8_t>(page);
    runtimeAutoClaude_ = autoClaude;
    runtimeSettingsEventPending_ = true;
}

void OledTwinTransport::notifyBatteryChanged(uint8_t percent, uint16_t millivolts) {
    batteryPercent_ = percent > 100 ? 100 : percent;
    batteryMillivolts_ = millivolts;
    // begin()前调用只设置握手初值；端点启动后才需要排队主动事件。
    if (started_) batteryEventPending_ = true;
}

void OledTwinTransport::resetSession() {
    music.reset();
    nativeReady_ = false;
    nativeTrigger_ = 0;
    sentNativePress_ = false;
    subscribed_ = false;
    controlPacketPending_ = false;
    profileEventPending_ = false;
    runtimeSettingsEventPending_ = false;
    batteryEventPending_ = false;
    txState_ = TxState::IDLE;
    txOffset_ = 0;
    if (animation_ != nullptr) animation_->cancelUpload();

    // 丢弃属于刚断开主机的命令。
    while (started_ && vendor_.available() > 0) vendor_.read();
}

void OledTwinTransport::captureFrame(const uint8_t *frame, size_t length) {
    if (frame == nullptr || length != FRAME_BYTES) return;

    std::memcpy(latestFrame_, frame, FRAME_BYTES);
    latestFramePending_ = true;
}

bool OledTwinTransport::sendInputState(const uint8_t *payload) {
    // 与键盘和 OLED 共用端点，忙时由主循环下次重试，不阻塞 HID 输入。
    if (!voiceReady() || controlPacketPending_ || !tud_hid_ready() ||
        millis() - lastReportAt_ < REPORT_INTERVAL_MS) return false;
    return sendPacket(Command::INPUT_STATE, payload, 3);
}

// 原生模式下只发送按住说话的控制信号，音频由 Windows 打开的 UAC 端点传输。
bool OledTwinTransport::startNativeVoice(uint8_t trigger) {
    if (!voiceReady() || !nativeReady_) return false;
    if (!nativeTrigger_ && !restartAt_) {
        nativeTrigger_ = trigger;
        ++nativeSequence_;
    }
    return true;
}

ProfileResult OledTwinTransport::configureUsbMic(bool enabled) {
    if (restartPending() || nativeTrigger_ || (voiceCapture_ && voiceCapture_->active()) ||
        (animation_ && animation_->uploadActive())) {
        return ProfileResult::BUSY;
    }
    if (enabled == UsbMicrophone::configured() &&
        (!started_ || enabled == UsbMicrophone::enabled())) return ProfileResult::OK;
    if (!UsbMicrophone::saveEnabled(enabled)) return ProfileResult::STORAGE_ERROR;

    // 从未启动过 USB 时，首次 USB.begin() 会直接采用新设置。否则即使已切回
    // 蓝牙，TinyUSB 仍会复用旧描述符，必须重启才能增删音频接口。
    if (micChangeNeedsRestart()) restartAt_ = millis() + 400;
    return ProfileResult::OK;
}

void OledTwinTransport::update(bool usbMounted) {
    // 先留出 HID 应答时间，再重新枚举整套 USB 描述符。
    if (restartAt_ && static_cast<int32_t>(millis() - restartAt_) >= 0) {
        tud_disconnect();
        delay(100);
        ESP.restart();
    }
    if (!started_ || !usbMounted) return;

    // 语音会话独占 Vendor HID 输入报告。其间不读取配置命令，也不发送
    // OLED、预设、电池等事件，确保音频获得完整端点带宽。
    if (voiceCapture_ != nullptr && voiceCapture_->active()) {
        if (!subscribed_ || !tud_hid_ready()) return;
        if (millis() - lastReportAt_ < REPORT_INTERVAL_MS) return;
        sendVoicePacket();
        return;
    }

    if (!controlPacketPending_ && !restartAt_) processHostCommand();

    // TinyUSB 只公开一个共享 HID 端点。等待端点就绪可避免阻塞式重试，
    // 并让键盘报告保持最高优先级。
    if (!tud_hid_ready()) return;
    if (millis() - lastReportAt_ < REPORT_INTERVAL_MS) return;

    if (controlPacketPending_) {
        sendControlPacket();
        return;
    }

    // 发送失败时下一轮重试；按住期间的心跳让主机在掉线时能及时释放麦克风。
    if (nativeReady_ && (sentNativePress_ != (nativeTrigger_ != 0) ||
        (nativeTrigger_ && (sentNativeSequence_ != nativeSequence_ || millis() - nativeSentAt_ >= 500)))) {
        const uint8_t event[] = {nativeTrigger_, nativeSequence_};
        if (sendPacket(Command::NATIVE_VOICE, event, sizeof(event))) {
            sentNativePress_ = nativeTrigger_ != 0;
            sentNativeSequence_ = nativeSequence_;
            nativeSentAt_ = millis();
        }
        return;
    }

    // 设备发起的状态变化比显示帧更重要，并在按键扫描路径之外发送。
    if (profileEventPending_) {
        if (sendProfileChanged()) profileEventPending_ = false;
        return;
    }

    if (runtimeSettingsEventPending_) {
        if (sendRuntimeSettingsChanged()) runtimeSettingsEventPending_ = false;
        return;
    }

    if (batteryEventPending_) {
        if (sendBatteryChanged()) batteryEventPending_ = false;
        return;
    }

    if (!subscribed_) return;
    if (txState_ == TxState::IDLE && latestFramePending_) startLatestFrame();
    if (txState_ != TxState::IDLE) sendFramePacket();
}

// =============================================================================
// 主机命令解析与配置事务
// =============================================================================
// 每次只处理一份完整的 63 字节报告。预设更新命令调用 KeyProfileManager 的
// 原子事务接口，运行时包则交给 OledRuntime 统一解析。

void OledTwinTransport::processHostCommand() {
    if (vendor_.available() < REPORT_BYTES) return;

    uint8_t packet[REPORT_BYTES] = {};
    if (vendor_.read(packet, REPORT_BYTES) != REPORT_BYTES) return;
    if (!validatePacket(packet, REPORT_BYTES)) return;

    const auto command = static_cast<Command>(packet[0]);
    const uint8_t payloadLength = packet[1];

    switch (command) {
        case Command::HELLO:
            queueHelloAck();
            break;

        case Command::DISPLAY_SUBSCRIBE:
            if (payloadLength >= 1) {
                subscribed_ = packet[2] != 0;
                if (!subscribed_) music.reset();
                // 旧版软件只发一个字节，继续走原来的 PCM 分片通道。
                nativeReady_ = subscribed_ && payloadLength >= 2 && packet[3] == 1 && UsbMicrophone::enabled();
                if (!nativeReady_) {
                    nativeTrigger_ = 0;
                    sentNativePress_ = false;
                }
                txState_ = TxState::IDLE;
                txOffset_ = 0;
                if (subscribed_) latestFramePending_ = true;
            }
            break;

        case Command::SET_USB_MIC: {
            ProfileResult result = ProfileResult::INVALID_BINDING;
            if (subscribed_ && payloadLength == 2 && packet[2] == 1 && packet[3] <= 1) {
                result = configureUsbMic(packet[3] != 0);
            }
            queueCommandAck(command, result, 0xff);
            break;
        }

        case Command::PROFILE_BEGIN: {
            ProfileResult result = ProfileResult::INVALID_BINDING;
            const uint8_t profileIndex = payloadLength >= 2 ? packet[3] : 0xFF;
            if (profiles_ != nullptr && payloadLength >= 2 && packet[2] == PROFILE_VERSION) {
                result = profiles_->beginUpdate(profileIndex);
            }
            queueCommandAck(command, result, profileIndex);
            break;
        }

        case Command::PROFILE_SET_KEY: {
            const uint8_t profileIndex = payloadLength >= 1 ? packet[2] : 0xFF;
            const uint8_t keyIndex = payloadLength >= 2 ? packet[3] : 0xFF;
            ProfileResult result = ProfileResult::INVALID_BINDING;
            if (profiles_ != nullptr && payloadLength >= 7) {
                const KeyBinding binding = {
                    static_cast<KeyActionType>(packet[4]),
                    packet[5],
                    packet[6],
                    static_cast<uint16_t>(packet[7] | (packet[8] << 8)),
                };
                result = profiles_->setPendingKey(profileIndex, keyIndex, binding);
            }
            queueCommandAck(command, result, profileIndex);
            break;
        }

        case Command::PROFILE_COMMIT: {
            const uint8_t profileIndex = payloadLength >= 1 ? packet[2] : 0xFF;
            ProfileResult result = ProfileResult::INVALID_BINDING;
            if (profiles_ != nullptr && payloadLength >= 6) {
                const bool activate = packet[3] != 0;
                const uint32_t expectedCrc =
                    static_cast<uint32_t>(packet[4]) |
                    (static_cast<uint32_t>(packet[5]) << 8) |
                    (static_cast<uint32_t>(packet[6]) << 16) |
                    (static_cast<uint32_t>(packet[7]) << 24);
                result = profiles_->commitUpdate(profileIndex, expectedCrc, activate);
                if (result == ProfileResult::OK) profileChanged_ = true;
            }
            queueCommandAck(command, result, profileIndex);
            break;
        }

        case Command::PROFILE_SET_ACTIVE: {
            const uint8_t profileIndex = payloadLength >= 1 ? packet[2] : 0xFF;
            const ProfileResult result = profiles_ != nullptr && payloadLength >= 1
                ? profiles_->setActiveProfile(profileIndex)
                : ProfileResult::INVALID_SLOT;
            if (result == ProfileResult::OK) profileChanged_ = true;
            queueCommandAck(command, result, profileIndex);
            break;
        }

        case Command::ANIMATION_BEGIN: {
            const AnimationResult result = animation_ != nullptr && payloadLength >= 8
                ? animation_->beginUpload(readUint32(packet + 2), readUint32(packet + 6))
                : AnimationResult::INVALID_SIZE;
            queueAnimationAck(command, result);
            break;
        }

        case Command::ANIMATION_CHUNK: {
            const AnimationResult result = animation_ != nullptr && payloadLength >= 5
                ? animation_->writeUploadChunk(
                    readUint32(packet + 2),
                    packet + 6,
                    payloadLength - 4
                )
                : AnimationResult::OFFSET_MISMATCH;
            queueAnimationAck(command, result);
            break;
        }

        case Command::ANIMATION_COMMIT: {
            const AnimationResult result = animation_ != nullptr
                ? animation_->commitUpload()
                : AnimationResult::IO_ERROR;
            if (result == AnimationResult::OK) animationChanged_ = true;
            queueAnimationAck(command, result);
            break;
        }

        case Command::ANIMATION_DELETE: {
            const AnimationResult result = animation_ != nullptr
                ? animation_->deleteStoredAnimation(millis())
                : AnimationResult::IO_ERROR;
            if (result == AnimationResult::OK) animationChanged_ = true;
            queueAnimationAck(command, result);
            break;
        }

        case Command::ANIMATION_CANCEL:
            if (animation_ != nullptr) animation_->cancelUpload();
            queueAnimationAck(command, AnimationResult::OK);
            break;

        case Command::MUSIC_CHUNK:
            if (subscribed_) music.chunk(packet + 2, payloadLength, calculateCrc32);
            break;
        case Command::MUSIC_TICK:
            if (subscribed_) music.tick(packet + 2, payloadLength, millis());
            break;
        case Command::RUNTIME_UPDATE:
            if (runtime_ != nullptr) runtime_->applyPacket(packet + 2, payloadLength);
            break;

        default:
            // 自定义 OLED 上传命令单独进行版本管理。
            break;
    }
}

// =============================================================================
// 控制响应和主动事件组包
// =============================================================================

void OledTwinTransport::queueHelloAck() {
    constexpr uint8_t profileCrcOffset = 13;
    constexpr uint8_t batteryOffset = profileCrcOffset + VICO_PROFILE_COUNT * 4;
    constexpr uint8_t animationOffset = batteryOffset + 3;
    uint8_t payload[animationOffset + 16] = {
        PROTOCOL_VERSION,
        DISPLAY_WIDTH,
        DISPLAY_HEIGHT,
        SSD1306_PAGE_LAYOUT,
        VicoFirmwareVersion::MAJOR,
        VicoFirmwareVersion::MINOR,
        VicoFirmwareVersion::PATCH,
        'V', 'I', 'C', 'O',
        VICO_PROFILE_COUNT,
        static_cast<uint8_t>(profiles_ != nullptr ? profiles_->activeProfile() : 0),
    };

    for (uint8_t profile = 0; profile < VICO_PROFILE_COUNT; ++profile) {
        const uint32_t crc = profiles_ != nullptr
            ? profiles_->storedProfileCrc(profile)
            : 0;
        writeUint32(payload + profileCrcOffset + profile * 4, crc);
    }
    payload[batteryOffset] = batteryPercent_;
    writeUint16(payload + batteryOffset + 1, batteryMillivolts_);
    payload[animationOffset] = animation_ != nullptr ? 0x01 : 0x00;
    writeUint32(
        payload + animationOffset + 1,
        animation_ != nullptr ? OledAnimation::MAX_FILE_BYTES : 0
    );
    payload[animationOffset + 5] =
        animation_ != nullptr && animation_->hasStoredAnimation() ? 1 : 0;
    writeUint32(
        payload + animationOffset + 6,
        animation_ != nullptr ? animation_->storedSize() : 0
    );
    writeUint32(
        payload + animationOffset + 10,
        animation_ != nullptr ? animation_->storedCrc() : 0
    );
    payload[animationOffset + 14] = 0x80 | (UsbMicrophone::enabled() ? 1 : 0);
    payload[animationOffset + 15] = 1;  // USB 音乐临时图层协议版本，旧版软件忽略此字段。

    std::memset(controlPacket_, 0, REPORT_BYTES);
    controlPacket_[0] = static_cast<uint8_t>(Command::HELLO_ACK);
    controlPacket_[1] = sizeof(payload);
    std::memcpy(controlPacket_ + 2, payload, sizeof(payload));
    controlPacket_[REPORT_BYTES - 1] = packetChecksum(controlPacket_);
    controlPacketPending_ = true;
}

void OledTwinTransport::queueCommandAck(
    Command command,
    ProfileResult result,
    uint8_t profileIndex
) {
    const uint8_t payload[] = {
        static_cast<uint8_t>(command),
        static_cast<uint8_t>(result),
        profileIndex,
        static_cast<uint8_t>(profiles_ != nullptr ? profiles_->activeProfile() : 0),
    };

    std::memset(controlPacket_, 0, REPORT_BYTES);
    controlPacket_[0] = static_cast<uint8_t>(Command::COMMAND_ACK);
    controlPacket_[1] = sizeof(payload);
    std::memcpy(controlPacket_ + 2, payload, sizeof(payload));
    controlPacket_[REPORT_BYTES - 1] = packetChecksum(controlPacket_);
    controlPacketPending_ = true;
}

void OledTwinTransport::queueAnimationAck(Command command, AnimationResult result) {
    const uint8_t payload[] = {
        static_cast<uint8_t>(command),
        static_cast<uint8_t>(result),
        0,
        0,
    };

    std::memset(controlPacket_, 0, REPORT_BYTES);
    controlPacket_[0] = static_cast<uint8_t>(Command::COMMAND_ACK);
    controlPacket_[1] = sizeof(payload);
    std::memcpy(controlPacket_ + 2, payload, sizeof(payload));
    controlPacket_[REPORT_BYTES - 1] = packetChecksum(controlPacket_);
    controlPacketPending_ = true;
}

// =============================================================================
// OLED 帧发送状态机
// =============================================================================
// 一帧依次发送 FRAME_BEGIN、若干 FRAME_CHUNK 和 FRAME_END。发送期间如果产生
// 新画面，只覆盖 latestFrame_，不会破坏正在传输的 txFrame_。

void OledTwinTransport::startLatestFrame() {
    std::memcpy(txFrame_, latestFrame_, FRAME_BYTES);
    latestFramePending_ = false;
    activeFrameId_ = nextFrameId_++;
    activeFrameCrc_ = calculateCrc32(txFrame_, FRAME_BYTES);
    txOffset_ = 0;
    txState_ = TxState::BEGIN;
}

bool OledTwinTransport::sendControlPacket() {
    if (vendor_.write(controlPacket_, REPORT_BYTES) != REPORT_BYTES) return false;

    controlPacketPending_ = false;
    lastReportAt_ = millis();
    return true;
}

bool OledTwinTransport::sendProfileChanged() {
    const uint8_t payload[] = {
        static_cast<uint8_t>(profiles_ != nullptr ? profiles_->activeProfile() : 0),
    };
    return sendPacket(Command::PROFILE_ACTIVE_CHANGED, payload, sizeof(payload));
}

bool OledTwinTransport::sendRuntimeSettingsChanged() {
    const uint8_t payload[] = { runtimePage_, runtimeAutoClaude_ ? uint8_t{1} : uint8_t{0} };
    return sendPacket(Command::RUNTIME_SETTINGS_CHANGED, payload, sizeof(payload));
}

bool OledTwinTransport::sendBatteryChanged() {
    const uint8_t payload[] = {
        batteryPercent_,
        static_cast<uint8_t>(batteryMillivolts_ & 0xFF),
        static_cast<uint8_t>(batteryMillivolts_ >> 8),
    };
    return sendPacket(Command::BATTERY_STATUS_CHANGED, payload, sizeof(payload));
}

bool OledTwinTransport::sendVoicePacket() {
    uint8_t payload[MAX_PAYLOAD_BYTES] = {};
    size_t payloadLength = 0;
    if (voiceCapture_ == nullptr ||
        !voiceCapture_->buildNextPacket(payload, sizeof(payload), payloadLength)) {
        return false;
    }
    if (!sendPacket(Command::VOICE_PACKET, payload, static_cast<uint8_t>(payloadLength))) return false;
    voiceCapture_->markPacketSent(payloadLength);
    return true;
}

bool OledTwinTransport::sendFramePacket() {
    uint8_t payload[MAX_PAYLOAD_BYTES] = {};
    uint8_t payloadLength = 0;
    Command command = Command::FRAME_BEGIN;

    switch (txState_) {
        case TxState::BEGIN:
            command = Command::FRAME_BEGIN;
            writeUint16(payload, activeFrameId_);
            writeUint16(payload + 2, FRAME_BYTES);
            writeUint32(payload + 4, activeFrameCrc_);
            payload[8] = SSD1306_PAGE_LAYOUT;
            payloadLength = 9;
            break;

        case TxState::CHUNKS: {
            command = Command::FRAME_CHUNK;
            const uint16_t remaining = FRAME_BYTES - txOffset_;
            const uint8_t chunkLength = remaining > FRAME_CHUNK_BYTES
                ? FRAME_CHUNK_BYTES
                : static_cast<uint8_t>(remaining);
            writeUint16(payload, activeFrameId_);
            writeUint16(payload + 2, txOffset_);
            std::memcpy(payload + 4, txFrame_ + txOffset_, chunkLength);
            payloadLength = 4 + chunkLength;
            break;
        }

        case TxState::END:
            command = Command::FRAME_END;
            writeUint16(payload, activeFrameId_);
            writeUint32(payload + 2, activeFrameCrc_);
            payloadLength = 6;
            break;

        case TxState::IDLE:
            return false;
    }

    if (!sendPacket(command, payload, payloadLength)) return false;

    if (txState_ == TxState::BEGIN) {
        txState_ = TxState::CHUNKS;
    } else if (txState_ == TxState::CHUNKS) {
        txOffset_ += payloadLength - 4;
        if (txOffset_ >= FRAME_BYTES) txState_ = TxState::END;
    } else if (txState_ == TxState::END) {
        txState_ = TxState::IDLE;
    }
    return true;
}

bool OledTwinTransport::sendPacket(
    Command command,
    const uint8_t *payload,
    uint8_t payloadLength
) {
    if (payloadLength > MAX_PAYLOAD_BYTES) return false;

    uint8_t packet[REPORT_BYTES] = {};
    packet[0] = static_cast<uint8_t>(command);
    packet[1] = payloadLength;
    if (payloadLength > 0) std::memcpy(packet + 2, payload, payloadLength);
    packet[REPORT_BYTES - 1] = packetChecksum(packet);

    if (vendor_.write(packet, REPORT_BYTES) != REPORT_BYTES) return false;
    lastReportAt_ = millis();
    return true;
}

// =============================================================================
// 包校验与小端序编码工具
// =============================================================================

bool OledTwinTransport::validatePacket(const uint8_t *packet, size_t length) {
    if (packet == nullptr || length != REPORT_BYTES) return false;
    if (packet[1] > MAX_PAYLOAD_BYTES) return false;
    return packet[REPORT_BYTES - 1] == packetChecksum(packet);
}

uint8_t OledTwinTransport::packetChecksum(const uint8_t *packet) {
    uint8_t checksum = 0;
    for (uint8_t index = 0; index < REPORT_BYTES - 1; ++index) {
        checksum ^= packet[index];
    }
    return checksum;
}

uint32_t OledTwinTransport::calculateCrc32(const uint8_t *data, size_t length) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t index = 0; index < length; ++index) {
        crc ^= data[index];
        for (uint8_t bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

void OledTwinTransport::writeUint16(uint8_t *destination, uint16_t value) {
    destination[0] = value & 0xFF;
    destination[1] = value >> 8;
}

void OledTwinTransport::writeUint32(uint8_t *destination, uint32_t value) {
    destination[0] = value & 0xFF;
    destination[1] = (value >> 8) & 0xFF;
    destination[2] = (value >> 16) & 0xFF;
    destination[3] = (value >> 24) & 0xFF;
}

uint32_t OledTwinTransport::readUint32(const uint8_t *source) {
    return static_cast<uint32_t>(source[0]) |
        (static_cast<uint32_t>(source[1]) << 8) |
        (static_cast<uint32_t>(source[2]) << 16) |
        (static_cast<uint32_t>(source[3]) << 24);
}

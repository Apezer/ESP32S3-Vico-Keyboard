#include <Arduino.h>
#include "ble_live_mic.h"
#include "microphone.h"

namespace {
constexpr uint32_t LEASE_MS = 4500;
constexpr uint8_t MAGIC = 0xA7, VERSION = 1;
constexpr uint8_t STREAMING = 1, AUDIO = 2, STOPPED = 3, PAUSED = 4;
// 旧固件的 1/0 表示等待旋钮确认；1/1 表示已开始或恢复实时采音。
constexpr uint8_t STREAM_READY = 1;
constexpr uint8_t MIC_BUSY = 1, UNPAIRED = 2, SMALL_MTU = 3, HARDWARE = 4, EXPIRED = 5;
constexpr size_t HEADER = 7;
}

/** @brief 仅允许已登记、已配对并加密的 GATT 连接申请；心跳不能开启麦克风。 */
void BleLiveMic::command(const uint8_t *data, NimBLEConnInfo &conn, bool registered) {
    const uint16_t id = data[4] | (uint16_t(data[5]) << 8);
    if (id < 1000 || id > 9999) return;
    const uint16_t owner = conn.getConnHandle();
    const uint32_t now = millis();
    const uint8_t error = !registered ? MIC_BUSY :
        !conn.isEncrypted() || !conn.isBonded() ? UNPAIRED :
        conn.getMTU() < HEADER + VoiceOpus::BYTES + 3 ? SMALL_MTU : 0;

    portENTER_CRITICAL(&lock_);
    if (data[3] == 1 && !request_.id) {
        // 重连时系统可能复用连接句柄和会话号，代次用于隔离旧的采音状态。
        request_.generation = ++generation_;
        request_.id = id;
        request_.owner = owner;
        request_.heartbeat = now;
        request_.error = error;
    } else if (id == request_.id && owner == request_.owner) {
        if (data[3] == 0 || (data[3] == 2 && error)) request_ = Lease{};
        else if (data[3] == 2 && now - request_.heartbeat < LEASE_MS)
            request_.heartbeat = now;
    }
    portEXIT_CRITICAL(&lock_);
}

void BleLiveMic::disconnect(uint16_t handle) {
    portENTER_CRITICAL(&lock_);
    if (handle == BLE_HS_CONN_HANDLE_NONE || request_.owner == handle) request_ = Lease{};
    portEXIT_CRITICAL(&lock_);
}

BleLiveMic::Lease BleLiveMic::snapshot() {
    portENTER_CRITICAL(&lock_);
    const Lease copy = request_;
    portEXIT_CRITICAL(&lock_);
    return copy;
}

bool BleLiveMic::valid() {
    const Lease lease = snapshot();
    return active() && lease.id && lease.generation == current_.generation &&
        millis() - lease.heartbeat < LEASE_MS;
}

bool BleLiveMic::status(uint8_t kind, uint8_t reason) {
    const uint8_t packet[] = {MAGIC, VERSION, kind, uint8_t(current_.id), uint8_t(current_.id >> 8), reason};
    return tx_ && valid() && tx_->notify(packet, sizeof(packet), current_.owner);
}

void BleLiveMic::stop(uint8_t reason) {
    if (streaming_) Microphone::stopVoice();
    streaming_ = false;
    statusPending_ = false;
    if (!active()) return;
    status(STOPPED, reason);
    portENTER_CRITICAL(&lock_);
    if (request_.generation == current_.generation) request_ = Lease{};
    portEXIT_CRITICAL(&lock_);
    current_ = Lease{};
}

void BleLiveMic::pauseForVoice() {
    if (!streaming_) return;
    Microphone::stopVoice();
    streaming_ = false;
    statusPending_ = !status(PAUSED, 0);
}

/** @brief 每次最多发送一帧；拥塞时直接跳过该帧，避免重传导致延迟不断累积。 */
void BleLiveMic::update(NimBLECharacteristic *tx, bool available, bool voiceActive) {
    tx_ = tx;
    if (!active()) {
        current_ = snapshot();
        if (!active()) return;
        if (current_.error) return stop(current_.error);
        if (!available || voiceActive) return stop(MIC_BUSY);
        sequence_ = 0;
    }
    if (!tx_ || !available || !valid()) return stop(EXPIRED);
    // 录音、排空和错误提示阶段都不碰共用的采样器与 Opus 编码器。
    if (voiceActive) {
        if (statusPending_) statusPending_ = !status(PAUSED, 0);
        return;
    }
    if (!streaming_) {
        uint16_t delaySamples = 0;
        if (!VoiceOpus::begin(delaySamples) || !valid() || !Microphone::startVoice())
            return stop(HARDWARE);
        // 恢复时丢弃上一次的半帧，序号仍按同一会话连续递增。
        filled_ = 0;
        streaming_ = true;
        statusPending_ = true;
    }
    if (statusPending_) {
        statusPending_ = !status(STREAMING, STREAM_READY);
        return;
    }

    filled_ += Microphone::readVoice(pcm_ + filled_, VoiceOpus::SAMPLES - filled_);
    if (filled_ != VoiceOpus::SAMPLES) return;
    filled_ = 0;
    uint8_t packet[HEADER + VoiceOpus::BYTES] = {
        MAGIC, VERSION, AUDIO, uint8_t(current_.id), uint8_t(current_.id >> 8),
        uint8_t(sequence_), uint8_t(sequence_ >> 8)
    };
    ++sequence_;
    if (!VoiceOpus::encode(pcm_, packet + HEADER)) return stop(HARDWARE);
    if (valid()) tx_->notify(packet, sizeof(packet), current_.owner);
}

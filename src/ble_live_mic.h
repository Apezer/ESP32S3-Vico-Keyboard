#pragma once
#include <NimBLEDevice.h>
#include "voice_opus.h"

/**
 * @brief 临时 BLE 麦克风。回调只维护连接租约，采音、编码和停机仅由主循环执行。
 * 与按住说话共用采样器和编码器，但不创建录音文件、不等待整段录音校验。
 */
class BleLiveMic {
public:
    void command(const uint8_t *data, NimBLEConnInfo &conn, bool registered);
    void disconnect(uint16_t handle);
    void update(NimBLECharacteristic *tx, bool available, bool voiceActive);
    /** @brief 按住说话开始前交出采样器，仍允许原连接续租或结束实时会话。 */
    void pauseForVoice();
    void stop(uint8_t reason = 0);
    bool active() const { return current_.id != 0; }
    bool streaming() const { return streaming_; }

private:
    struct Lease {
        uint32_t generation = 0;
        uint16_t id = 0;
        uint16_t owner = BLE_HS_CONN_HANDLE_NONE;
        uint32_t heartbeat = 0;
        uint8_t error = 0;
    };
    portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
    uint32_t generation_ = 0;
    Lease request_;
    Lease current_;
    NimBLECharacteristic *tx_ = nullptr;
    uint16_t sequence_ = 0;
    int16_t pcm_[VoiceOpus::SAMPLES] = {};
    size_t filled_ = 0;
    bool streaming_ = false;
    bool statusPending_ = false;

    Lease snapshot();
    bool valid();
    bool status(uint8_t kind, uint8_t reason);
};

// 主机端注入时钟、采样器和通知通道，直接测试实际固件的生命周期。
#include <cassert>
#include "ble_live_mic.h"
#include "microphone.h"

static bool micOn, voiceOwnsMic, failStatus, partialRead, failStart;
static uint8_t kind, reason;
static uint32_t frames;
bool Microphone::startVoice() {
    assert(!micOn && !voiceOwnsMic);
    if (failStart) return false;
    return micOn = true;
}
void Microphone::stopVoice() { assert(micOn && !voiceOwnsMic); micOn = false; }
size_t Microphone::readVoice(int16_t *, size_t count) {
    assert(micOn && !voiceOwnsMic && count == VoiceOpus::SAMPLES);
    return partialRead ? 120 : count;
}
bool VoiceOpus::begin(uint16_t &) { assert(!voiceOwnsMic); return true; }
bool VoiceOpus::encode(const int16_t *, uint8_t *) { assert(!voiceOwnsMic); return micOn; }
bool NimBLECharacteristic::notify(const uint8_t *data, size_t size, uint16_t handle) {
    assert(handle == 7 && data[0] == 0xa7 && data[1] == 1);
    assert(data[3] == 0xd2 && data[4] == 4);
    kind = data[2];
    if (kind == 2) {
        assert(size == 47 && (data[5] | data[6] << 8) == uint16_t(frames));
        frames++;
        return frames != 2; // 模拟发送失败，序号仍应前进
    }
    assert(size == 6);
    reason = data[5];
    if (failStatus) {
        failStatus = false;
        return false;
    }
    return true;
}

int main() {
    BleLiveMic mic;
    NimBLECharacteristic tx;
    NimBLEConnInfo owner, other;
    other.handle = 8;
    uint8_t start[] = {0x56, 1, 10, 1, 0xd2, 4};
    uint8_t beat[] = {0x56, 1, 10, 2, 0xd2, 4};
    uint8_t stop[] = {0x56, 1, 10, 0, 0xd2, 4};
    auto update = [&](){ mic.update(&tx, true, voiceOwnsMic); };
    auto begin = [&](){ mic.command(start, owner, true); update(); };
    auto pause = [&](){
        mic.pauseForVoice();
        assert(!micOn && mic.active() && !mic.streaming() && kind == 4 && reason == 0);
        // 模拟 VoiceCapture 已接管采样器和编码器，实时通道此时不能操作二者。
        micOn = voiceOwnsMic = true;
    };
    mic.command(beat, owner, true);
    update();
    assert(!mic.active() && !micOn);
    mic.command(start, owner, false);
    update();
    assert(!mic.active() && !micOn && kind == 3 && reason == 1);
    owner.encrypted = false;
    begin();
    assert(!mic.active() && !micOn && kind == 3 && reason == 2);
    owner.encrypted = true;
    owner.bonded = false;
    begin();
    assert(!mic.active() && kind == 3 && reason == 2);
    owner.bonded = true;
    owner.mtu = 49;
    begin();
    assert(!mic.active() && reason == 3);
    owner.mtu = 50;
    failStart = true;
    begin();
    assert(!mic.active() && !micOn && kind == 3 && reason == 4);
    failStart = false;

    // 开始通知拥塞时，先重试状态，再发送音频。覆盖时钟和序号回绕。
    fakeClock() = UINT32_MAX - 100;
    failStatus = true;
    begin();
    assert(mic.streaming() && micOn && kind == 1 && reason == 1);
    update();
    assert(kind == 1 && reason == 1 && frames == 0);
    for (int i = 0; i < 65538; ++i) {
        fakeClock() += 20;
        if (i % 50 == 0) mic.command(beat, owner, true);
        update();
    }
    assert(frames == 65538);

    // 按住说话优先：丢弃半帧；在录音和排空期间续租；恢复后序号保留。
    partialRead = true;
    update();
    partialRead = false;
    failStatus = true;
    pause();
    for (int i = 0; i < 18; ++i) {
        fakeClock() += 1000;
        mic.command(beat, owner, true);
        update();
        assert(mic.active() && !mic.streaming() && kind == 4);
    }
    micOn = voiceOwnsMic = false;
    failStatus = true;
    update();
    update();
    assert(mic.streaming() && micOn && kind == 1 && reason == 1);
    update();
    assert(frames == 65539);

    // 其他连接不能关闭或续租，即使会话号相同。
    mic.command(stop, other, true);
    update();
    assert(mic.streaming());
    fakeClock() += 3000;
    mic.command(beat, other, true);
    fakeClock() += 1600;
    update();
    assert(!micOn && !mic.active());

    // 复用同一连接句柄时，清理旧会话不得误删新的显式启动。
    begin();
    mic.disconnect(7);
    begin();
    assert(!micOn);
    update();
    assert(mic.streaming() && micOn);
    owner.encrypted = false;
    mic.command(beat, owner, true);
    update();
    assert(!micOn && !mic.active());
    owner.encrypted = true;

    // 暂停时软件关闭、租约过期或断线都不能停止按住说话，也不能事后复活。
    for (int i = 0; i < 3; ++i) {
        begin();
        pause();
        if (i == 0) mic.command(stop, owner, true);
        if (i == 1) fakeClock() += 4500;
        if (i == 2) mic.disconnect(7);
        update();
        assert(!mic.active() && micOn);
        begin();
        assert(!mic.active() && micOn && kind == 3 && reason == 1);
        micOn = voiceOwnsMic = false;
        mic.command(beat, owner, true);
        update();
        assert(!mic.active() && !micOn);
    }
    begin();
    mic.command(stop, owner, true);
    update();
    assert(!mic.active() && !micOn);
}

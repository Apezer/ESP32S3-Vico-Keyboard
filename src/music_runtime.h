#pragma once

#include <cstdint>
#include <cstring>

/**
 * @brief USB 音乐临时图层。所有读写都在主循环执行，不进入 BLE、NVS 或 SPIFFS。
 * 两个缓存分别保存已提交画面和正在接收的分片，断包时绝不显示半张图。
 */
class MusicRuntime {
public:
    static constexpr size_t BYTES = 128 * 64 / 8;
    static constexpr uint8_t SCREEN = 1, LIGHT = 2, SPECTRUM = 4;
    static constexpr uint32_t TIMEOUT_MS = 2300;
    using Checksum = uint32_t (*)(const uint8_t *, size_t);

    // 0x42: 图像 CRC32、字节偏移（均小端）、最多 54 字节的行优先黑白位图。
    void chunk(const uint8_t *data, size_t length, Checksum checksum) {
        if (length <= 6 || length > 60) return;
        const uint32_t id = read32(data);
        const size_t offset = data[4] | (data[5] << 8);
        if (!offset) {
            received_ = 0;
            pendingId_ = id;
        }
        if (id != pendingId_ || offset != received_ || offset + length - 6 > BYTES) return;
        std::memcpy(pending_ + offset, data + 6, length - 6);
        received_ += length - 6;
        if (received_ == BYTES && checksum(pending_, BYTES) == id) {
            // 等到对应心跳到来再交换，保证位图、模式和进度属于同一帧。
            pendingReady_ = true;
            readyId_ = id;
        } else {
            pendingReady_ = false;
        }
    }

    // 0x43: 标志、进度像素、对应位图 CRC32、KEY1~8 的 RGB、八段能量。
    void tick(const uint8_t *data, size_t length, uint32_t now) {
        if (length != 38 || (data[0] & ~7) || data[1] > 128 ||
            ((data[0] & SPECTRUM) && !(data[0] & SCREEN))) return;
        if (!data[0]) { reset(); return; }
        const uint32_t id = read32(data + 2);
        if ((data[0] & SCREEN) && pendingReady_ && readyId_ == id) {
            std::memcpy(bitmap, pending_, BYTES);
            dirty_ |= !valid_ || id != bitmapId_;
            bitmapId_ = id;
            valid_ = true;
            pendingReady_ = false;
        }
        uint8_t next = data[0];
        if (!valid_ || id != bitmapId_) next &= ~(SCREEN | SPECTRUM);
        if ((next ^ flags_) & (SCREEN | SPECTRUM)) dirty_ = true;
        if ((next & SCREEN) && progress != data[1]) dirty_ = true;
        if ((next & SPECTRUM) && std::memcmp(bands, data + 30, 8)) spectrumDirty_ = true;
        flags_ = next;
        progress = data[1];
        std::memcpy(rgb, data + 6, 24);
        std::memcpy(bands, data + 30, 8);
        lastTick_ = now;
    }

    void reset() {
        dirty_ |= screen();
        flags_ = 0;
        received_ = 0;
        pendingReady_ = spectrumDirty_ = false;
    }

    // 丢失心跳后恢复原有设置。限制频谱重绘，避免 I2C 占用过多按键扫描时间。
    bool update(uint32_t now) {
        if (flags_ && now - lastTick_ >= TIMEOUT_MS) reset();
        if (!dirty_ && !(spectrumDirty_ && spectrum() && now - drawnAt_ >= 80)) return false;
        dirty_ = spectrumDirty_ = false;
        drawnAt_ = now;
        return true;
    }
    bool screen() const { return flags_ & SCREEN; }
    bool lights() const { return flags_ & LIGHT; }
    bool spectrum() const { return flags_ & SPECTRUM; }

    uint8_t bitmap[BYTES]{}, rgb[24]{}, bands[8]{}, progress = 0;

private:
    static uint32_t read32(const uint8_t *p) {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    }
    uint8_t pending_[BYTES]{}, flags_ = 0;
    size_t received_ = 0;
    uint32_t pendingId_ = 0, readyId_ = 0, bitmapId_ = 0, lastTick_ = 0, drawnAt_ = 0;
    bool valid_ = false, pendingReady_ = false, dirty_ = false, spectrumDirty_ = false;
};

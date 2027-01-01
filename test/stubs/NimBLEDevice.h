#pragma once
#include <Arduino.h>
#include <stddef.h>

constexpr uint16_t BLE_HS_CONN_HANDLE_NONE = 0xffff;
struct NimBLEConnInfo {
    uint16_t handle = 7, mtu = 50;
    bool encrypted = true, bonded = true;
    uint16_t getConnHandle() const { return handle; }
    uint16_t getMTU() const { return mtu; }
    bool isBonded() const { return bonded; }
    bool isEncrypted() const { return encrypted; }
};
struct NimBLECharacteristic {
    bool notify(const uint8_t *, size_t, uint16_t);
};

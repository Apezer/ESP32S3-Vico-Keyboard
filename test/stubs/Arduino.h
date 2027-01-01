#pragma once
#include <stdint.h>

// 仅供主机端测试使用，不参与固件构建。
using portMUX_TYPE = int;
constexpr int portMUX_INITIALIZER_UNLOCKED = 0;
constexpr int LOW = 0, INPUT_PULLUP = 1, CHANGE = 2;
inline void portENTER_CRITICAL(int*) {}
inline void portEXIT_CRITICAL(int*) {}
inline void portENTER_CRITICAL_ISR(int*) {}
inline void portEXIT_CRITICAL_ISR(int*) {}
inline void pinMode(int, int) {}
inline int digitalPinToInterrupt(int pin) { return pin; }
inline void attachInterrupt(int, void (*)(), int) {}
inline uint32_t &fakeClock() { static uint32_t now = 0; return now; }
inline uint32_t millis() { return fakeClock(); }
int digitalRead(int pin);

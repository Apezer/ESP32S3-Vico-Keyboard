#pragma once
#include <stdint.h>

// 仅供主机端 EC11 测试使用，不参与固件构建。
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
inline uint32_t millis() { return 0; }
int digitalRead(int pin);

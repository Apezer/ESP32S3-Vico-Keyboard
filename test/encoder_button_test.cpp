// g++ -std=c++11 -Itest/stubs test/encoder_button_test.cpp src/rotary_encoder.cpp
#include "../src/rotary_encoder.h"
#include <cassert>
#include <initializer_list>

static bool pressed = false;
int digitalRead(int pin) {
    return pin == RotaryEncoder::PIN_SWITCH && pressed ? LOW : 1;
}

int main() {
    using namespace RotaryEncoder;
    begin();
    for (uint32_t start : {100u, 1500u}) {
        pressed = true;
        assert(updateButton(start) == ButtonEvent::NONE);
        assert(updateButton(start + 25) == ButtonEvent::PRESSED);
        // 按住期间持续清空旋转输入，模拟松开时一次触点回弹。
        for (uint32_t t = 26; t < 1029; ++t) {
            pressed = t < 1000 || t == 1003;
            assert(updateButton(start + t) == ButtonEvent::NONE);
            discardRotation();
        }
        assert(updateButton(start + 1029) == ButtonEvent::RELEASED);
        assert(updateButton(start + 1030) == ButtonEvent::NONE);
    }
}

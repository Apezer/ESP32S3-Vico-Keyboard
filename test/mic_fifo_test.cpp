// 主机测试：g++ -std=c++17 -O2 test/mic_fifo_test.cpp -o .pio/mic_fifo_test.exe
#include "../src/mic_fifo.h"
#include <cassert>
#include <cstdio>

// 每次 DMA 提交 64 个样本；USB 每毫秒读取一个包。用连续编号验证没有丢样或重复。
static void continuous(int rate) {
    UsbMicFifo stream;
    int16_t input[64], output[Microphone::USB_MAX_SAMPLES];
    int phase = 0, sent = 0, received = 0;
    for (int ms = 0; ms < 600000; ++ms) {
        phase += rate;
        if (phase >= 64000) {
            phase -= 64000;
            for (auto &v : input) v = static_cast<int16_t>(++sent);
            stream.push(input, 64);
        }
        const size_t count = stream.packet(output);
        assert(count >= 15 && count <= 17);
        if (!received && !output[0]) continue;
        for (size_t i = 0; i < count; ++i)
            assert(output[i] == static_cast<int16_t>(++received));
    }
    assert(received > 0 && sent - received < 320);
    stream.clear();
    assert(stream.packet(output) == 16);
    for (int i = 0; i < 16; ++i) assert(output[i] == 0);
}

int main() {
    continuous(16000);
    continuous(15984);
    continuous(16016);
    MicFifo<4> fifo;
    int16_t input[] = {1, 2, 3, 4, 5};
    int16_t output[4];
    fifo.push(input, 5);
    assert(fifo.pop(output, 4) == 4 && output[0] == 2 && output[3] == 5);
    assert(fifo.pop(output, 4) == 0);
    puts("Mic FIFO OK: 3 x 600s simulated, drift +/-1000 ppm, reset, overflow");
}

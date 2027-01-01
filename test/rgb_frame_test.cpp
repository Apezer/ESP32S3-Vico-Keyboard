// 主机测试：g++ -std=c++17 -Itest/stubs -Ilib/FastLED_min test/rgb_frame_test.cpp -o .pio/rgb_frame_test
#include <cassert>
#include <FastLED_min.h>
#include "../src/rbg_led.h"

static CRGB pixels[RBG_LED_COUNT];
static uint8_t brightness;
static int writes;
static bool failInstall = true;

int rmt_config(const rmt_config_t* config) {
    assert(config->gpio_num == RBG_LED_PIN && config->channel == RMT_CHANNEL_0);
    assert(config->clk_div == 1 && config->tx_config.idle_output_en);
    assert(config->tx_config.idle_level == RMT_IDLE_LEVEL_LOW);
    // 整帧和驱动的结束标记都要装得下，否则 ESP-IDF 需要在帧中断补数据。
    assert(config->mem_block_num == 5);
    assert(config->mem_block_num * RMT_MEM_ITEM_NUM > RBG_LED_COUNT * 24);
    return ESP_OK;
}

int rmt_driver_install(rmt_channel_t, int, int) { return failInstall ? -1 : ESP_OK; }

int rmt_write_items(rmt_channel_t channel, const rmt_item32_t* data, int count, bool wait) {
    assert(channel == RMT_CHANNEL_0 && wait);
    assert(count == RBG_LED_COUNT * 24);
    int index = 0;
    for (const auto& pixel : pixels) {
        const uint8_t grb[] = {pixel.g, pixel.r, pixel.b};
        for (uint8_t component : grb) {
            const int value = component * brightness / 256;
            for (int bit = 7; bit >= 0; --bit) {
                const auto& item = data[index++];
                assert(item.level0 == 1 && item.level1 == 0);
                assert(item.duration0 == ((value & (1 << bit)) ? 53 : 28));
                // 最后一位才允许复位，反复刷新也不能把上次的复位时间再累加。
                assert(item.duration0 + item.duration1 == 100 + (index == count ? 24000 : 0));
            }
        }
    }
    ++writes;
    return ESP_OK;
}

int main() {
    auto& strip = FastLED_min<RBG_LED_PIN>;
    assert(!strip.addLeds(pixels, 0));
    assert(!strip.addLeds(pixels, RBG_LED_COUNT));
    strip.show();
    assert(writes == 0);
    failInstall = false;
    assert(FASTLED_MIN_SETUP(RBG_LED_PIN, pixels, RBG_LED_COUNT));
    for (int frame = 0; frame < 1024; ++frame) {
        brightness = frame < 256 ? 255 : static_cast<uint8_t>(frame);
        strip.setBrightness(brightness);
        for (int i = 0; i < RBG_LED_COUNT; ++i) {
            pixels[i] = CRGB(frame + i, frame * 3 + i, frame * 7 + i);
        }
        strip.show();
        assert(writes == frame + 1);
    }
    strip.clear();
    strip.show();
    assert(writes == 1025);
}

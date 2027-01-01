/*
 * FastLED_min - Minimal WS2812B Library for ESP32
 * Memory efficient alternative to FastLED
 * Uses ESP32 RMT peripheral for precise timing
 * 
 * Based on FastLED's proven timing values
 * Supports: WS2812B, WS2812, WS2811 compatible LEDs
 */

#ifndef FASTLED_MIN_H
#define FASTLED_MIN_H

#include <Arduino.h>
#include <driver/rmt.h>
#include <memory>
#include <new>

class CRGB {
public:
  union {
    struct {
      uint8_t r;
      uint8_t g;
      uint8_t b;
    };
    uint8_t raw[3];
  };
  
  // Constructors
  CRGB() : r(0), g(0), b(0) {}
  CRGB(uint8_t red, uint8_t green, uint8_t blue) : r(red), g(green), b(blue) {}
  
  // Named colors
  static const CRGB Black;
  static const CRGB Red;
  static const CRGB Green;
  static const CRGB Blue;
  static const CRGB Yellow;
  static const CRGB Cyan;
  static const CRGB Magenta;
  static const CRGB White;
  static const CRGB Orange;
  static const CRGB Purple;
  static const CRGB Pink;
  
  // Operators
  CRGB& operator=(const CRGB& rhs) {
    r = rhs.r;
    g = rhs.g;
    b = rhs.b;
    return *this;
  }
  
  // Array access
  uint8_t& operator[](uint8_t index) {
    return raw[index];
  }
};

// Define named colors
inline const CRGB CRGB::Black = CRGB(0, 0, 0);
inline const CRGB CRGB::Red = CRGB(255, 0, 0);
inline const CRGB CRGB::Green = CRGB(0, 255, 0);
inline const CRGB CRGB::Blue = CRGB(0, 0, 255);
inline const CRGB CRGB::Yellow = CRGB(255, 255, 0);
inline const CRGB CRGB::Cyan = CRGB(0, 255, 255);
inline const CRGB CRGB::Magenta = CRGB(255, 0, 255);
inline const CRGB CRGB::White = CRGB(255, 255, 255);
inline const CRGB CRGB::Orange = CRGB(255, 165, 0);
inline const CRGB CRGB::Purple = CRGB(128, 0, 128);
inline const CRGB CRGB::Pink = CRGB(255, 192, 203);

template<uint8_t DATA_PIN>
class CFastLED_min {
private:
  // 80 MHz APB 时钟，每个数据位固定 100 拍（1.25 µs），高低电平互补。
  static constexpr uint16_t BIT_TICKS = 100;
  static constexpr uint16_t ZERO_HIGH = 28;  // 350 ns
  static constexpr uint16_t ONE_HIGH = 53;   // 662.5 ns
  static constexpr uint16_t RESET_TICKS = 300 * 80;  // 帧末保持低电平至少 300 µs
  static constexpr size_t BITS_PER_LED = 24;
  static_assert(RESET_TICKS + BIT_TICKS < (1U << 15), "RMT duration overflow");

  CRGB* leds;
  uint16_t numLeds;
  uint8_t brightness;
  rmt_channel_t rmtChannel;
  bool initialized;
  std::unique_ptr<rmt_item32_t[]> frame;

  // 只写入缓冲区。按 GRB、高位在前排列，保留原有亮度缩放方式。
  void encodePixel(const CRGB& pixel, rmt_item32_t* items) const {
    const uint32_t g = (pixel.g * brightness) >> 8;
    const uint32_t r = (pixel.r * brightness) >> 8;
    const uint32_t b = (pixel.b * brightness) >> 8;
    const uint32_t color = (g << 16) | (r << 8) | b;
    for (size_t i = 0; i < BITS_PER_LED; ++i) {
      const uint16_t high = (color & (0x800000UL >> i)) ? ONE_HIGH : ZERO_HIGH;
      items[i].level0 = 1;
      items[i].duration0 = high;
      items[i].level1 = 0;
      items[i].duration1 = BIT_TICKS - high;
    }
  }
  
public:
  CFastLED_min() : leds(nullptr), numLeds(0), brightness(255), 
                   rmtChannel(RMT_CHANNEL_0), initialized(false) {}
  
  bool addLeds(CRGB* ledArray, uint16_t count) {
    if (initialized || !ledArray || !count) return false;
    // 仅初始化时申请一次，8 颗灯占 768 字节。刷新时不分配内存、不占主循环栈。
    const size_t itemCount = count * BITS_PER_LED;
    frame.reset(new (std::nothrow) rmt_item32_t[itemCount]);
    if (!frame) return false;

    rmt_config_t config = {};
    config.rmt_mode = RMT_MODE_TX;
    config.channel = rmtChannel;
    config.gpio_num = (gpio_num_t)DATA_PIN;
    config.clk_div = 1;  // 80MHz
    // 预留驱动追加的结束标记。S3 每块 48 项，192 位 + 结束标记需 5 块。
    // 从通道 0 开始连续占用，整帧无需中断补数据；更长灯带由驱动分段填充。
    const size_t blocks = itemCount / RMT_MEM_ITEM_NUM + 1;
    config.mem_block_num = blocks < SOC_RMT_CHANNELS_PER_GROUP ? blocks : SOC_RMT_CHANNELS_PER_GROUP;
    config.tx_config.loop_en = false;
    config.tx_config.carrier_en = false;
    config.tx_config.idle_output_en = true;
    config.tx_config.idle_level = RMT_IDLE_LEVEL_LOW;
    
    if (rmt_config(&config) != ESP_OK || rmt_driver_install(config.channel, 0, 0) != ESP_OK) {
      frame.reset();
      return false;
    }
    leds = ledArray;
    numLeds = count;
    initialized = true;
    return true;
  }
  
  void setBrightness(uint8_t b) {
    brightness = b;
  }
  
  void show() {
    if (!initialized) return;
    for (uint16_t i = 0; i < numLeds; i++) {
      encodePixel(leds[i], frame.get() + i * BITS_PER_LED);
    }
    // 只有最后一位延长低电平。一次提交整帧，杜绝逐灯等待引入的帧内空档。
    const size_t count = numLeds * BITS_PER_LED;
    frame[count - 1].duration1 += RESET_TICKS;
    rmt_write_items(rmtChannel, frame.get(), count, true);
  }
  
  void clear() {
    if (leds == nullptr) return;
    for (uint16_t i = 0; i < numLeds; i++) {
      leds[i] = CRGB::Black;
    }
  }
  
  CRGB& operator[](uint16_t index) {
    return leds[index];
  }
};

// Global instance (FastLED-style API)
template<uint8_t DATA_PIN>
CFastLED_min<DATA_PIN> FastLED_min;

// Macro for easy setup (FastLED-style)
#define FASTLED_MIN_SETUP(PIN, LEDS, COUNT) \
  FastLED_min<PIN>.addLeds(LEDS, COUNT)

#endif // FASTLED_MIN_H

#pragma once
#include <stdint.h>

// 模拟本项目所用 ESP32-S3 的 RMT 接口。测试只检查提交的波形，不模拟硬件中断。
constexpr int ESP_OK = 0;
constexpr int RMT_MEM_ITEM_NUM = 48, SOC_RMT_CHANNELS_PER_GROUP = 8;
constexpr int RMT_CHANNEL_0 = 0, RMT_MODE_TX = 0, RMT_IDLE_LEVEL_LOW = 0;
using rmt_channel_t = int;
using gpio_num_t = int;

struct rmt_item32_t {
    uint32_t duration0 : 15;
    uint32_t level0 : 1;
    uint32_t duration1 : 15;
    uint32_t level1 : 1;
};

struct rmt_config_t {
    int rmt_mode, channel, gpio_num, clk_div, mem_block_num;
    struct {
        bool loop_en, carrier_en, idle_output_en;
        int idle_level;
    } tx_config;
};

int rmt_config(const rmt_config_t* config);
int rmt_driver_install(rmt_channel_t channel, int, int);
int rmt_write_items(rmt_channel_t channel, const rmt_item32_t* data, int count, bool wait);

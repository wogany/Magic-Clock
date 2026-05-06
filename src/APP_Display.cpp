#include "APP_Display.h"
#include "BSP_Ws2812b.h"

namespace {
    // 每个数字使用 15 个灯珠，按文档中的映射表定义 0-9 的字模（1=点亮, 0=熄灭）
    const uint8_t DIGIT_MAP[10][15] = {
        // 0
        {1,1,1,1,0,1,1,0,1,1,0,1,1,1,1},
        // 1
        {1,1,1,0,1,0,0,1,0,0,1,1,0,1,0},
        // 2
        {1,1,1,0,0,1,1,1,1,1,0,0,1,1,1},
        // 3
        {1,1,1,1,0,0,1,1,1,1,0,0,1,1,1},
        // 4
        {0,0,1,1,0,0,1,1,1,1,0,1,1,0,1},
        // 5
        {1,1,1,1,0,0,1,1,1,0,0,1,1,1,1},
        // 6
        {1,1,1,1,0,1,1,1,1,0,0,1,1,1,1},
        // 7
        {0,0,1,1,0,0,0,0,1,1,0,0,1,1,1},
        // 8
        {1,1,1,1,0,1,1,1,1,1,0,1,1,1,1},
        // 9
        {1,1,1,1,0,0,1,1,1,1,0,1,1,1,1}
    };

    bool s_started = false;
}

void APP_Display::begin() {
    // APP 层仅做初始化标记；实际像素由 BSP_Ws2812b 管理。
    s_started = true;
}

void APP_Display::displayDigit(uint8_t digit, uint16_t baseIndex, uint32_t color) {
    if (!s_started) return;
    if (digit > 9) return;
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) return;

    // 对 15 个像素进行设置
    for (uint16_t i = 0; i < 15; ++i) {
        uint16_t idx = baseIndex + i;
        if (DIGIT_MAP[digit][i]) {
            strip->setPixelColor(idx, color);
        } else {
            strip->setPixelColor(idx, 0);
        }
    }
}

void APP_Display::clear(uint16_t baseIndex) {
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) return;
    for (uint16_t i = 0; i < 15; ++i) strip->setPixelColor(baseIndex + i, 0);
}

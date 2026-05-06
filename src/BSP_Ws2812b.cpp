#include "BSP_Ws2812b.h"

// 简化实现：只负责管理底层 Adafruit_NeoPixel 实例，避免重复封装库 API
namespace {
    Adafruit_NeoPixel* s_strip = nullptr;
    uint16_t s_pixels = 0;
    uint8_t s_pin = 10;
    neoPixelType s_type = NEO_GRB + NEO_KHZ800;
    bool s_ready = false;
}

void BSP_Ws2812b::begin(uint16_t pixels, uint8_t pin, neoPixelType type) {
    if (s_ready && s_strip) {
        s_strip->clear();
        s_strip->show();
        delete s_strip;
        s_strip = nullptr;
        s_ready = false;
    }

    s_pixels = pixels;
    s_pin = pin;
    s_type = type;

    s_strip = new Adafruit_NeoPixel(s_pixels, s_pin, s_type);
    if (!s_strip) return;
    s_strip->begin();
    s_strip->show();
    s_ready = true;
}

void BSP_Ws2812b::end() {
    if (!s_ready) return;
    if (s_strip) {
        s_strip->clear();
        s_strip->show();
        delete s_strip;
        s_strip = nullptr;
    }
    s_ready = false;
    s_pixels = 0;
}

Adafruit_NeoPixel* BSP_Ws2812b::getStrip() {
    return s_strip;
}

bool BSP_Ws2812b::isReady() {
    return s_ready;
}

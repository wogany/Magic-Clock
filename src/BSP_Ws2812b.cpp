#include "BSP_Ws2812b.h"
#include <math.h>

// 简化实现：只负责管理底层 Adafruit_NeoPixel 实例，避免重复封装库 API
namespace {
    Adafruit_NeoPixel* s_strip = nullptr;
    uint16_t s_pixels = 0;
    uint8_t s_pin = 10;
    neoPixelType s_type = NEO_GRB + NEO_KHZ800;
    bool s_ready = false;
    // gamma 查找表（8-bit -> 8-bit）
    uint8_t s_gammaTable[256];
    float s_gamma = 2.2f;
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
    // 初始化 gamma 查找表（默认 2.2）
    for (int i = 0; i < 256; ++i) {
        s_gammaTable[i] = (uint8_t)(powf((i / 255.0f), s_gamma) * 255.0f + 0.5f);
    }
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

uint32_t BSP_Ws2812b::colorCorrected(uint8_t r, uint8_t g, uint8_t b) {
    uint8_t rr = s_gammaTable[r];
    uint8_t gg = s_gammaTable[g];
    uint8_t bb = s_gammaTable[b];
    if (s_strip) return s_strip->Color(rr, gg, bb);
    // 若尚未初始化，按 RGB 组合返回（假定 0x00RRGGBB）
    return ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bb;
}

void BSP_Ws2812b::setGamma(float gamma) {
    if (gamma <= 0.0f) return;
    s_gamma = gamma;
    for (int i = 0; i < 256; ++i) {
        s_gammaTable[i] = (uint8_t)(powf((i / 255.0f), s_gamma) * 255.0f + 0.5f);
    }
}

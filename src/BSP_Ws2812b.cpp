/**
 * @file BSP_Ws2812b.cpp
 * @brief BSP 层 WS2812b 灯带驱动
 *
 * 管理底层 Adafruit_NeoPixel 实例的创建与释放，提供 gamma 校正的颜色计算。
 * 设计原则：薄封装，不重复包装 Adafruit_NeoPixel 的 API。
 */

#include "BSP_Ws2812b.h"
#include <math.h>

namespace {
    Adafruit_NeoPixel* s_strip = nullptr;   ///< 底层灯带驱动实例
    uint16_t s_pixels = 0;                  ///< 灯珠数量
    uint8_t s_pin = 10;                     ///< 数据引脚编号
    neoPixelType s_type = NEO_GRB + NEO_KHZ800; ///< 像素信号类型
    bool s_ready = false;                   ///< 模块初始化完成标志（true=已初始化）
    uint8_t s_gammaTable[256];              ///< gamma 校正查找表（输入8-bit → 输出8-bit）
    float s_gamma = 2.2f;                   ///< 当前 gamma 值（默认 2.2）
}

/**
 * @brief 初始化灯带
 * @param [in] pixels 灯珠数量
 * @param [in] pin    数据引脚编号
 * @param [in] type   像素信号类型
 * @note 若已初始化，会先清除并释放旧实例再重新创建
 */
void BSP_Ws2812b::begin(uint16_t pixels, uint8_t pin, neoPixelType type) {
    // 重复初始化时先释放旧资源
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

    // 构建 gamma 校正查找表
    for (int i = 0; i < 256; ++i) {
        s_gammaTable[i] = (uint8_t)(powf((i / 255.0f), s_gamma) * 255.0f + 0.5f);
    }
    s_ready = true;
}

/**
 * @brief 释放灯带资源，熄灭所有灯珠
 */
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

/**
 * @brief 获取底层 Adafruit_NeoPixel 实例指针
 * @return 灯带指针，未初始化时返回 nullptr
 */
Adafruit_NeoPixel* BSP_Ws2812b::getStrip() {
    return s_strip;
}

/**
 * @brief 查询模块是否已初始化
 * @return true 表示已初始化
 */
bool BSP_Ws2812b::isReady() {
    return s_ready;
}

/**
 * @brief 计算 gamma 校正后的颜色值
 * @param [in] r 红色分量（0-255）
 * @param [in] g 绿色分量（0-255）
 * @param [in] b 蓝色分量（0-255）
 * @return 校正后的 32-bit 颜色值
 */
uint32_t BSP_Ws2812b::colorCorrected(uint8_t r, uint8_t g, uint8_t b) {
    uint8_t rr = s_gammaTable[r];
    uint8_t gg = s_gammaTable[g];
    uint8_t bb = s_gammaTable[b];
    if (s_strip) return s_strip->Color(rr, gg, bb);
    // BSP 未初始化时按 0x00RRGGBB 格式拼接返回
    return ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bb;
}

/**
 * @brief 更新 gamma 值并重建查找表
 * @param [in] gamma 新的 gamma 值，须大于 0
 */
void BSP_Ws2812b::setGamma(float gamma) {
    if (gamma <= 0.0f) return;
    s_gamma = gamma;
    // 重建 gamma 校正查找表
    for (int i = 0; i < 256; ++i) {
        s_gammaTable[i] = (uint8_t)(powf((i / 255.0f), s_gamma) * 255.0f + 0.5f);
    }
}

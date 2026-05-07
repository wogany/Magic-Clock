#ifndef BSP_WS2812B_H
#define BSP_WS2812B_H

#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include <stdint.h>

/**
 * @file BSP_Ws2812b.h
 * @brief BSP 层 WS2812b 驱动框架（薄封装，避免重复包装库 API）
 *
 * 仅负责：初始化/释放底层 `Adafruit_NeoPixel` 实例，并提供 `getStrip()` 获取底层对象。
 * 建议：直接使用 `BSP_Ws2812b::getStrip()` 调用 Adafruit_NeoPixel 的 API 实现业务逻辑。
 */

class BSP_Ws2812b {
public:
    /**
     * @brief 初始化灯板
     * @param pixels [in] 灯珠数量，默认 90
     * @param pin [in] 数据引脚，默认 10
     * @param type [in] 像素类型，默认 NEO_GRB + NEO_KHZ800
     */
    static void begin(uint16_t pixels = 90, uint8_t pin = 10, neoPixelType type = NEO_GRB + NEO_KHZ800);

    /**
     * @brief 释放资源
     */
    static void end();

    /**
     * @brief 返回底层 Adafruit_NeoPixel 指针（未初始化返回 nullptr）
     */
    static Adafruit_NeoPixel* getStrip();

    /**
     * @brief 模块是否已初始化
     */
    static bool isReady();

    /**
     * @brief 返回带 gamma 校正的颜色值（使用内部 gamma 表）
     * @param r [in] 红色分量（0-255）
     * @param g [in] 绿色分量（0-255）
     * @param b [in] 蓝色分量（0-255）
     * @return 校正后的 32 位颜色值
     */
    static uint32_t colorCorrected(uint8_t r, uint8_t g, uint8_t b);

    /**
     * @brief 设置 gamma 值并重建查找表（默认 2.2）
     * @param gamma [in] gamma 值
     */
    static void setGamma(float gamma);

private:
    BSP_Ws2812b() = delete;
};

#endif // BSP_WS2812B_H

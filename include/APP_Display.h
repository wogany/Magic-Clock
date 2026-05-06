#ifndef APP_DISPLAY_H
#define APP_DISPLAY_H

#include <Arduino.h>
#include <Adafruit_NeoPixel.h>

/**
 * @brief APP 层：数字显示（基于项目文档中的 0-9 字模）
 *
 * 说明：每个数字占用 15 个灯珠，显示器按组连续排列。
 */
class APP_Display {
public:
    /**
     * @brief 初始化显示模块（在 BSP_Ws2812b::begin() 之后调用）
     */
    static void begin();

    /**
     * @brief 在指定基点显示单个数字（0-9）
     * @param digit 要显示的数字（0-9）
     * @param baseIndex 灯带上的起始像素索引（数字占用 15 个像素）
     * @param color 颜色值（使用 Adafruit_NeoPixel::Color(r,g,b) 生成）
     */
    static void displayDigit(uint8_t digit, uint16_t baseIndex, uint32_t color);

    /**
     * @brief 清除指定数字区域（15 个像素）
     */
    static void clear(uint16_t baseIndex);
};

#endif // APP_DISPLAY_H

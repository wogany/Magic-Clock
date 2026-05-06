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

    /**
     * @brief 表示用于渲染整个显示帧的结构体（由 APP 层填充）
     */
    struct DisplayState {
        bool powerOn;             // 开/关
        bool brightnessMode;      // 是否处于亮度调节界面
        uint8_t brightnessIndex;  // 亮度档位索引（0..BRIGHTNESS_COUNT-1）
        uint8_t targetBrightness; // 目标亮度（0-255），APP 层可计算呼吸效果后传入
        bool breathingMode;       // 是否启用呼吸
        uint8_t paletteIndex;     // 配色索引
        bool is24Hour;            // 是否 24 小时制
        uint8_t hour;
        uint8_t minute;
        uint8_t second;
    };

    /**
     * @brief 渲染整帧：由 APP 层构建 DisplayState 并调用，APP_Display 负责写入像素、差分比较并在必要时调用一次 show()
     */
    static void render(const DisplayState& state);
    /**
     * @brief 返回配色表数量（供 APP 层循环使用）
     */
    static uint8_t getPaletteCount();
};

#endif // APP_DISPLAY_H

/**
 * @file APP_Display.h
 * @brief APP 层：数字显示渲染模块（基于 0-9 字模，每位 15 像素）
 *
 * 负责数字到像素的映射、配色方案、差分刷新、后台显示任务。
 */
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
     * @brief 释放显示模块资源（停止显示任务、释放缓冲区、删除同步原语）
     */
    static void end();

    /**
     * @brief 在指定基点显示单个数字（0-9）
     * @param digit [in] 要显示的数字（0-9）
     * @param baseIndex [in] 灯带上的起始像素索引（每位数字占用 15 像素）
     * @param color [in] 颜色值（Adafruit_NeoPixel::Color() 生成）
     */
    static void displayDigit(uint8_t digit, uint16_t baseIndex, uint32_t color);

    /**
     * @brief 清除指定数字区域（15 个像素）
     * @param baseIndex [in] 起始像素索引
     */
    static void clear(uint16_t baseIndex);

    /**
     * @brief 显示帧状态结构体（由 APP 层填充）
     */
    struct DisplayState {
        bool powerOn;             ///< 开/关机状态（true=开机）
        bool brightnessMode;      ///< 亮度调节界面标志（true=调节中）
        uint8_t brightnessIndex;  ///< 亮度档位索引（0..BRIGHTNESS_COUNT-1）
        uint8_t targetBrightness; ///< 目标亮度（0-255），可含呼吸效果
        bool breathingMode;       ///< 呼吸灯使能（true=启用）
        uint8_t paletteIndex;     ///< 配色方案索引
        bool is24Hour;            ///< 24小时制标志（true=24h）
        uint8_t hour;             ///< 时（0-23）
        uint8_t minute;           ///< 分（0-59）
        uint8_t second;           ///< 秒（0-59）
    };

    /**
     * @brief 渲染整帧：由 APP 层构建 DisplayState 并调用，负责像素写入与差分 show
     * @param state [in] 显示帧状态
     */
    static void render(const DisplayState& state);

    /**
     * @brief 将显示状态提交到显示任务队列（覆盖式），由后台任务节拍渲染
     * @param state [in] 显示帧状态
     */
    static void submitState(const DisplayState& state);
    /**
     * @brief 返回配色表数量（供 APP 层循环使用）
     */
    static uint8_t getPaletteCount();
};

#endif // APP_DISPLAY_H

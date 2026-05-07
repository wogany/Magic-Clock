/**
 * @file APP_Clock.h
 * @brief APP 层：时钟应用状态机
 *
 * 支持 KEY1 开/关机，开机时显示实时 NTP 时间。
 * 依赖 BSP_Wifi / BSP_Ws2812b / APP_Display。
 */
#ifndef APP_CLOCK_H
#define APP_CLOCK_H

#include <Arduino.h>
#include "BSP_Button.h"
#include "BSP_Nvs.h"

/**
 * APP_Clock: 时钟应用状态机
 * - 支持按键 KEY1 开/关机
 * - 开机时显示实时 NTP 时间（依赖 BSP_Wifi/BSP_Ws2812b/APP_Display）
 */
class APP_Clock {
public:
    enum class State { OFF, ON }; ///< 时钟状态枚举

    /**
     * @brief 初始化时钟模块：注册按键回调、从 NVS 恢复设置
     */
    static void begin();

    /**
     * @brief 时钟主循环：更新呼吸灯亮度、提交显示帧
     */
    static void loop();

    /**
     * @brief 按键回调，供 BSP_Button 使用
     * @param id [in] 按键 Id
     * @param ev [in] 按键事件类型
     */
    static void onButton(uint8_t id, BSP_Button::Event ev);

    /**
     * @brief 获取当前是否为 24 小时制显示
     * @return true 表示 24 小时制，false 表示 12 小时制
     */
    static bool is24Hour();

    /**
     * @brief 切换并保存 12/24 小时制设置
     */
    static void toggleHourMode();

    /**
     * @brief 获取当前时钟状态
     * @return State 枚举值
     */
    static State getState();

private:
    static volatile State s_state;   ///< 时钟状态（OFF/ON）
    static volatile bool s_24Hour;   ///< 24小时制标志（true=24h, false=12h）
};

#endif // APP_CLOCK_H

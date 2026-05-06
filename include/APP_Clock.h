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
    enum class State { OFF, ON };

    static void begin();
    static void loop();

    // 按键回调，供 BSP_Button 使用（签名与 BSP_Button::ButtonCallback 保持一致）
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

    static State getState();
private:
    static volatile State s_state;
    // 24 小时制标志（true=24h, false=12h）
    static volatile bool s_24Hour;
};

#endif // APP_CLOCK_H

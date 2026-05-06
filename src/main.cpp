#include <Arduino.h>
// APP 显示示例：在 6 组灯（每组 15 像素）上以 3 秒间隔循环显示数字 0-9，亮度 30
#include "BSP_Ws2812b.h"
#include "APP_Display.h"
#include "APP_Clock.h"
#include "BSP_Button.h"
#include "BSP_Wifi.h"

// 切换到 APP_Clock 模式：KEY1 控制开关机，开机显示实时 NTP 时间

void setup() {
    Serial.begin(115200);
    delay(100);

    // 初始化灯带：6 组 * 15 = 90 像素，数据引脚 10
    const uint16_t groups = 6;
    const uint16_t pixels = groups * 15;
    BSP_Ws2812b::begin(pixels, 10);
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) {
        printf("错误：灯带初始化失败\n");
        while (true) vTaskDelay(pdMS_TO_TICKS(1000));
    }

    // 统一亮度为 30
    strip->setBrightness(30);
    strip->clear();
    strip->show();

    APP_Display::begin();

    // 初始化按键模块并绑定回调（APP_Clock 内部会 attach）
    BSP_Button::begin();
    APP_Clock::begin();

    // 启动 WiFi 连接（用于 NTP 时间同步）
    BSP_Wifi::begin("507", "507507507507");

    // 所有初始化完成后激活按键功能（避免初始化期间被误触发）
    BSP_Button::setActive(true);
    printf("System init complete: buttons activated\n");
}

void loop() {
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) { vTaskDelay(pdMS_TO_TICKS(1000)); return; }

    // 运行 APP 时钟逻辑
    APP_Clock::loop();
    vTaskDelay(pdMS_TO_TICKS(200));
}

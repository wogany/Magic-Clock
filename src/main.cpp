/**
 * @file main.cpp
 * @brief Magic-Clock 主入口：初始化各模块并运行主循环
 *
 * 系统功能：
 * - KEY1 长按控制开关机，开机后显示实时 NTP 时间
 * - KEY2 短按切换 12/24 小时制，长按校准网络时间
 * - KEY3 短按切换配色，长按切换呼吸灯
 * - KEY4 短按调节亮度，长按启动配网模式
 * - 无 WiFi 凭证时自动进入 AP 配网模式
 */
#include <Arduino.h>
#include <Preferences.h>
#include "BSP_Ws2812b.h"
#include "config.h"
#include "APP_Display.h"
#include "APP_Clock.h"
#include "APP_Provision.h"
#include "BSP_Button.h"
#include "BSP_Wifi.h"
#include "BSP_Nvs.h"

static bool s_provisionAlreadyTriggered = false; ///< 自动配网触发标志（true=已触发，防重入）

/**
 * @brief Arduino 初始化入口：初始化所有 BSP/APP 模块，读取 NVS 凭证，自动配网
 */
void setup() {
    Serial.begin(115200);
    delay(100);

    // 初始化灯带：使用 config 常量计算总像素数，数据引脚 10
    BSP_Ws2812b::begin(DISPLAY_TOTAL_PIXELS, 10);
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

    // 初始化 NVS
    BSP_Nvs::begin();

    // 初始化配网模块
    APP_Provision::begin();

    // 初始化按键模块并绑定回调（APP_Clock 内部会 attach）
    BSP_Button::begin();
    APP_Clock::begin();

    // 从 NVS 读取 WiFi 凭证
    char ssid[64] = {0};
    char pass[64] = {0};
    Preferences* prefs = BSP_Nvs::getPreferences();
    bool hasCredentials = false;
    
    if (prefs) {
        String nvsSSID = prefs->getString("wifi_ssid", "");
        String nvsPass = prefs->getString("wifi_pass", "");
        if (nvsSSID.length() > 0) {
            strncpy(ssid, nvsSSID.c_str(), sizeof(ssid) - 1);
            strncpy(pass, nvsPass.c_str(), sizeof(pass) - 1);
            hasCredentials = true;
            printf("main: Found WiFi credentials in NVS (SSID=%s)\n", ssid);
        }
    }
    
    if (hasCredentials) {
        // 启动 WiFi 连接（用于 NTP 时间同步）
        printf("main: Starting WiFi connection with NVS credentials\n");
        BSP_Wifi::begin(ssid, pass);
    } else {
        // 无凭证，直接启动配网模式
        printf("main: No WiFi credentials in NVS, starting provisioning mode\n");
        APP_Provision::startProvisioning();
        s_provisionAlreadyTriggered = true;
    }

    // 所有初始化完成后激活按键功能（避免初始化期间被误触发）
    BSP_Button::setActive(true);
    printf("System init complete: buttons activated\n");
}

/**
 * @brief Arduino 主循环：检测 WiFi 连接失败、运行时钟逻辑
 */
void loop() {
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) { vTaskDelay(pdMS_TO_TICKS(1000)); return; }

    // 检测 WiFi 连接是否超时失败，如果失败则启动配网模式
    if (!s_provisionAlreadyTriggered && 
        BSP_Wifi::isReady() && 
        BSP_Wifi::hasConnectionFailed() && 
        APP_Provision::getState() == APP_Provision::State::idle) {
        printf("main: WiFi connection failed, starting provisioning mode\n");
        APP_Provision::startProvisioning();
        s_provisionAlreadyTriggered = true;
    }

    // 运行 APP 时钟逻辑
    APP_Clock::loop();
    vTaskDelay(pdMS_TO_TICKS(200));
}

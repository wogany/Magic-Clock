#include "APP_Clock.h"
#include "APP_Display.h"
#include "BSP_Ws2812b.h"
#include "BSP_Wifi.h"
#include "BSP_Nvs.h"
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

volatile APP_Clock::State APP_Clock::s_state = APP_Clock::State::OFF;
// 24 小时制标志（默认 true）
volatile bool APP_Clock::s_24Hour = true;

// NVS 键名
static const char* NVS_KEY_24 = "use24h";
static const char* NVS_KEY_PALETTE = "palette";
// 校准任务状态
static volatile bool s_calibrating = false;

// 配色方案（来自 docs/配色方案.md）
struct Palette {
    uint8_t hr, hg, hb; // hour color RGB
    uint8_t mr, mg, mb; // minute color RGB
    uint8_t sr, sg, sb; // second color RGB
};
static const Palette PALETTES[] = {
    {45,108,223, 70,195,219, 243,241,105},
    {249,237,105, 240,138,93, 184,59,94},
    {111,231,221, 52,144,222, 102,57,166}
};
static const uint8_t PALETTE_COUNT = sizeof(PALETTES)/sizeof(PALETTES[0]);
static volatile uint8_t s_paletteIndex = 0;

// 后台校准任务：启动 NTP 并等待一次时间可用，然后打印结果并退出
static void calibrateTimeTask(void* pv)
{
    // 标记为正在校准
    s_calibrating = true;

    // 启动 NTP（使用默认 pool）
    BSP_Wifi::startNTP("pool.ntp.org", 8*3600, 0);

    // 等待时间可用，超时设为 15 秒
    const int maxMs = 15000;
    int waited = 0;
    while (waited < maxMs)
    {
        time_t t = BSP_Wifi::getTime();
        if (t != 0)
        {
            // 成功获取时间，打印并退出（移除闪烁反馈）
            String ts = BSP_Wifi::getTimeString();
            const char* cts = ts.length() ? ts.c_str() : "N/A";
            printf("APP_Clock: time calibrated: %s\n", cts);
            s_calibrating = false;
            vTaskDelete(nullptr);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
        waited += 500;
    }

    // 超时仍未获取到时间
    printf("APP_Clock: time calibration timeout\n");
    s_calibrating = false;
    vTaskDelete(nullptr);
}

void APP_Clock::begin() {
    // 绑定按键回调
    BSP_Button::attachCallback(onButton);
    // 初始化 NVS 并读取 12/24 小时制偏好
    BSP_Nvs::begin();
    Preferences* prefs = BSP_Nvs::getPreferences();
    if (prefs) {
        // 默认使用 24 小时制
        s_24Hour = prefs->getBool(NVS_KEY_24, true);
        // 读取配色索引，默认 0
        s_paletteIndex = static_cast<uint8_t>(prefs->getUInt(NVS_KEY_PALETTE, 0));
        printf("APP_Clock: hour mode loaded: %s\n", s_24Hour ? "24h" : "12h");
    }
}

void APP_Clock::loop() {
    // 处理按键事件队列（BSP 层负责中断与队列）
    BSP_Button::processEvents();

    if (s_state == State::ON) {
        // 如果 WiFi 已连接且 NTP 有时间，显示时间（小时和分钟）
        if (BSP_Wifi::isConnected() && BSP_Wifi::getTime() != 0) {
                // 显示完整时分秒：HH:MM:SS，分别映射到组 0..5（每组 15 像素）
                time_t now = BSP_Wifi::getTime();
                struct tm tmstruct;
                localtime_r(&now, &tmstruct);
                int hour = tmstruct.tm_hour;
                // 根据 12/24 小时制转换
                if (!s_24Hour) {
                    int h = hour % 12;
                    if (h == 0) h = 12; // 12 小时制中 0 点显示为 12
                    hour = h;
                }
                int minute = tmstruct.tm_min;
                int second = tmstruct.tm_sec;

                Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
                if (strip) {
                    // 根据当前配色表选择每类数字的颜色
                    Palette p = PALETTES[s_paletteIndex % PALETTE_COUNT];
                    uint32_t colorHour = strip->Color(p.hr, p.hg, p.hb);
                    uint32_t colorMin = strip->Color(p.mr, p.mg, p.mb);
                    uint32_t colorSec = strip->Color(p.sr, p.sg, p.sb);
                    // 先读取当前像素缓存以检测是否发生变化
                    uint16_t total = strip->numPixels();
                    uint32_t* old = new uint32_t[total];
                    for (uint16_t i = 0; i < total; ++i) old[i] = strip->getPixelColor(i);

                    // 小时十位、小时个位 -> 组 0,1
                    APP_Display::displayDigit((hour/10)%10, 0*15, colorHour);
                    APP_Display::displayDigit(hour%10, 1*15, colorHour);
                    // 分钟十位、分钟个位 -> 组 2,3
                    APP_Display::displayDigit((minute/10)%10, 2*15, colorMin);
                    APP_Display::displayDigit(minute%10, 3*15, colorMin);
                    // 秒十位、秒个位 -> 组 4,5
                    APP_Display::displayDigit((second/10)%10, 4*15, colorSec);
                    APP_Display::displayDigit(second%10, 5*15, colorSec);

                    // 比较并在有变化时刷新
                    bool changed = false;
                    for (uint16_t i = 0; i < total; ++i) {
                        if (strip->getPixelColor(i) != old[i]) { changed = true; break; }
                    }
                    if (changed) strip->show();
                    delete[] old;
                }
        }
    }
}

void APP_Clock::onButton(uint8_t id, BSP_Button::Event ev) {
    // KEY2 短按：切换 12/24 小时制并记忆
    if (id == BSP_Button::BT2 && ev == BSP_Button::EVENT_SHORT_PRESS) {
        // 切换并保存
        Preferences* prefs = BSP_Nvs::getPreferences();
        s_24Hour = !s_24Hour;
        if (prefs) prefs->putBool(NVS_KEY_24, s_24Hour);
        printf("APP_Clock: BT2 SHORT_PRESS -> toggle hour mode: %s\n", s_24Hour ? "24h" : "12h");
        return;
    }

    // KEY2 长按：非阻塞地校准一次网络时间
    if (id == BSP_Button::BT2 && ev == BSP_Button::EVENT_LONG_PRESS) {
        if (!BSP_Wifi::isConnected()) {
            printf("APP_Clock: BT2 LONG_PRESS -> wifi not connected, cannot calibrate\n");
            return;
        }
        if (s_calibrating) {
            printf("APP_Clock: BT2 LONG_PRESS -> calibration already in progress\n");
            return;
        }
        // 创建后台任务执行一次校准
        BaseType_t res = xTaskCreatePinnedToCore(calibrateTimeTask, "calibTime", 4096, nullptr, 2, nullptr, 1);
        if (res != pdPASS) {
            printf("APP_Clock: BT2 LONG_PRESS -> failed to start calibration task\n");
        } else {
            printf("APP_Clock: BT2 LONG_PRESS -> calibration started\n");
        }
        return;
    }

    // KEY3 短按：循环切换配色并持久化
    if (id == BSP_Button::BT3 && ev == BSP_Button::EVENT_SHORT_PRESS) {
        Preferences* prefs = BSP_Nvs::getPreferences();
        s_paletteIndex = (s_paletteIndex + 1) % PALETTE_COUNT;
        if (prefs) prefs->putUInt(NVS_KEY_PALETTE, s_paletteIndex);
        printf("APP_Clock: BT3 SHORT_PRESS -> palette %u\n", (unsigned)s_paletteIndex);
        return;
    }

    // 仅处理 KEY1 的长按（3 秒）作为开/关切换
    if (id != BSP_Button::BT1) return;
    if (ev != BSP_Button::EVENT_LONG_PRESS) return;

    if (s_state == State::OFF) {
        s_state = State::ON;
        // 开机后确保灯带亮度已设置
        Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
        if (strip) strip->setBrightness(30);
        // 若 WiFi 已连接，尝试启动 NTP
        if (BSP_Wifi::isConnected()) {
            BSP_Wifi::startNTP("pool.ntp.org", 8*3600, 0);
        }
        // 事件日志
        {
            String ts = BSP_Wifi::getTimeString();
            const char* cts = ts.length() ? ts.c_str() : "N/A";
            printf("APP_Clock: KEY1 LONG_PRESS -> ON (time=%s)\n", cts);
        }
    } else {
        s_state = State::OFF;
        // 关机时清除显示（清理前 4 组用于 HH:MM:SS 的前 4 组或更多）
        // 清除 6 组并仅在像素实际变化时刷新
        Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
        if (strip) {
            uint16_t total = strip->numPixels();
            uint32_t* old = new uint32_t[total];
            for (uint16_t i = 0; i < total; ++i) old[i] = strip->getPixelColor(i);

            APP_Display::clear(0);
            APP_Display::clear(1*15);
            APP_Display::clear(2*15);
            APP_Display::clear(3*15);
            APP_Display::clear(4*15);
            APP_Display::clear(5*15);

            bool changed = false;
            for (uint16_t i = 0; i < total; ++i) {
                if (strip->getPixelColor(i) != old[i]) { changed = true; break; }
            }
            if (changed) strip->show();
            delete[] old;
        }
        // 事件日志
        {
            String ts = BSP_Wifi::getTimeString();
            const char* cts = ts.length() ? ts.c_str() : "N/A";
            printf("APP_Clock: KEY1 LONG_PRESS -> OFF (time=%s)\n", cts);
        }
    }
}

APP_Clock::State APP_Clock::getState() {
    return s_state;
}

bool APP_Clock::is24Hour() {
    return s_24Hour;
}

void APP_Clock::toggleHourMode() {
    Preferences* prefs = BSP_Nvs::getPreferences();
    s_24Hour = !s_24Hour;
    if (prefs) prefs->putBool(NVS_KEY_24, s_24Hour);
}

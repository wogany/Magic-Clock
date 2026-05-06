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
static const char* NVS_KEY_BRIGHT = "brightness_idx";
// 亮度档位
static const uint8_t BRIGHTNESS_LEVELS[] = {30, 60, 90, 120, 150};
static const uint8_t BRIGHTNESS_COUNT = sizeof(BRIGHTNESS_LEVELS)/sizeof(BRIGHTNESS_LEVELS[0]);
static volatile uint8_t s_brightnessIndex = 0; // 索引到 BRIGHTNESS_LEVELS
static volatile bool s_brightnessMode = false; // 是否处于亮度调节界面
static uint32_t s_lastKey4Ms = 0; // 上次 KEY4 短按时间（ms）
static const uint32_t BRIGHTNESS_UI_TIMEOUT_MS = 3000; // 3s 无操作退出
// 亮度调节界面颜色 (#3f72af)
static const uint8_t BRIGHT_UI_R = 0x3f;
static const uint8_t BRIGHT_UI_G = 0x72;
static const uint8_t BRIGHT_UI_B = 0xaf;
// 每档对应的指示颜色：#E0F7FA、#80DEEA、#26C6DA、#0097A7、#006064
// 校准任务状态
static volatile bool s_calibrating = false;

// 配色索引与调色板索引（显示细节由 APP_Display 管理）
static volatile uint8_t s_paletteIndex = 0;
// 呼吸灯模式标记与时间追踪（系统业务：何时开启/关闭、周期由 APP_Clock 管理）
static volatile bool s_breathingMode = false;
static uint32_t s_breathStartMs = 0;
static uint32_t s_lastBreathUpdateMs = 0;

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

// 显示细节由 APP_Display 负责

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
        // 读取亮度索引，默认 0
        s_brightnessIndex = static_cast<uint8_t>(prefs->getUInt(NVS_KEY_BRIGHT, 0) % BRIGHTNESS_COUNT);
        printf("APP_Clock: hour mode loaded: %s\n", s_24Hour ? "24h" : "12h");
    }
    // 灯带硬件由 APP_Display 负责首次渲染与亮度设置；这里仅保持系统状态
}

void APP_Clock::loop() {
    // 处理按键事件队列（BSP 层负责中断与队列）
    BSP_Button::processEvents();

    // 先处理亮度界面超时：若 3s 无 KEY4 操作则退出亮度界面
    if (s_brightnessMode) {
        uint32_t nowMs = millis();
        if (nowMs - s_lastKey4Ms > BRIGHTNESS_UI_TIMEOUT_MS) {
            s_brightnessMode = false;
            printf("APP_Clock: exit brightness UI (timeout)\n");
        }
    }

    // 构建显示状态并交由 APP_Display 负责渲染（APP_Display 处理像素写入、差分比较与单次 show）
    APP_Display::DisplayState ds{};
    ds.powerOn = (s_state == State::ON);
    ds.brightnessMode = s_brightnessMode;
    ds.brightnessIndex = s_brightnessIndex;
    ds.breathingMode = s_breathingMode;
    ds.paletteIndex = s_paletteIndex;
    ds.is24Hour = s_24Hour;

    // 计算当前时间（若可用）并填充到显示状态
    if (BSP_Wifi::isConnected() && BSP_Wifi::getTime() != 0) {
        time_t now = BSP_Wifi::getTime();
        struct tm tmstruct;
        localtime_r(&now, &tmstruct);
        int hour = tmstruct.tm_hour;
        if (!s_24Hour) { int h = hour % 12; if (h == 0) h = 12; hour = h; }
        ds.hour = (uint8_t)hour;
        ds.minute = (uint8_t)tmstruct.tm_min;
        ds.second = (uint8_t)tmstruct.tm_sec;
    } else {
        ds.hour = ds.minute = ds.second = 0;
    }

    // 计算目标亮度（由系统逻辑决定，显示层只负责应用）
    uint8_t targetBrightness = BRIGHTNESS_LEVELS[s_brightnessIndex];
    if (s_breathingMode) {
        uint32_t nowMs = millis();
        if (s_breathStartMs == 0) s_breathStartMs = nowMs;
        uint32_t phase = (nowMs - s_breathStartMs) % 6000; // 6s 周期
        float factor = (phase < 3000) ? ((float)phase / 3000.0f) : ((float)(6000 - phase) / 3000.0f);
        uint8_t base = BRIGHTNESS_LEVELS[s_brightnessIndex];
        uint8_t cur = (uint8_t)(base * factor + 0.5f);
        targetBrightness = cur;
    }
    ds.targetBrightness = targetBrightness;

    APP_Display::render(ds);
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
        s_paletteIndex = (s_paletteIndex + 1) % APP_Display::getPaletteCount();
        if (prefs) prefs->putUInt(NVS_KEY_PALETTE, s_paletteIndex);
        printf("APP_Clock: BT3 SHORT_PRESS -> palette %u\n", (unsigned)s_paletteIndex);
        return;
    }

    // KEY3 长按：进入/退出呼吸灯模式
    if (id == BSP_Button::BT3 && ev == BSP_Button::EVENT_LONG_PRESS) {
        // 仅在开机状态下允许切换呼吸灯
        if (s_state == State::OFF) {
            printf("APP_Clock: BT3 LONG_PRESS -> ignored (power off)\n");
            return;
        }
        s_breathingMode = !s_breathingMode;
        if (s_breathingMode) {
            s_breathStartMs = millis();
            s_lastBreathUpdateMs = 0;
            printf("APP_Clock: BT3 LONG_PRESS -> breathing ON\n");
        } else {
            // 退出呼吸时恢复持久化的亮度档位（显示层将在下一次 render 中应用）
            printf("APP_Clock: BT3 LONG_PRESS -> breathing OFF\n");
        }
        return;
    }

    // KEY4 短按：进入或在亮度调节界面循环切换亮度
    if (id == BSP_Button::BT4 && ev == BSP_Button::EVENT_SHORT_PRESS) {
        // 如果当前不在亮度界面则进入亮度界面（记录时间）
        if (!s_brightnessMode) {
            s_brightnessMode = true;
            s_lastKey4Ms = millis();
            printf("APP_Clock: enter brightness UI\n");
            return;
        }

        // 在亮度界面下短按循环切换亮度档位并应用
        s_brightnessMode = true;
        s_lastKey4Ms = millis();
        s_brightnessIndex = (s_brightnessIndex + 1) % BRIGHTNESS_COUNT;
        uint8_t level = BRIGHTNESS_LEVELS[s_brightnessIndex];
        Preferences* prefs2 = BSP_Nvs::getPreferences();
        if (prefs2) prefs2->putUInt(NVS_KEY_BRIGHT, s_brightnessIndex);
        printf("APP_Clock: BT4 SHORT_PRESS -> brightness %u (idx=%u)\n", (unsigned)level, (unsigned)s_brightnessIndex);
        return;
    }

    // 如果在亮度调节界面，除 KEY1（长按开关）外忽略其它按键
    if (s_brightnessMode) {
        if (id != BSP_Button::BT1) return;
        if (ev != BSP_Button::EVENT_LONG_PRESS) return;
    } else {
        // 非亮度界面：仅处理 KEY1 的长按（3 秒）作为开/关切换
        if (id != BSP_Button::BT1) return;
        if (ev != BSP_Button::EVENT_LONG_PRESS) return;
    }

    if (s_state == State::OFF) {
        s_state = State::ON;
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

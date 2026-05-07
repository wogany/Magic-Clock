/**
 * @file APP_Clock.cpp
 * @brief APP 层时钟应用状态机
 *
 * 管理时钟的核心业务逻辑：开/关机、时间显示、按键响应、呼吸灯、亮度调节、配色切换、配网触发。
 * 依赖 BSP 层（Button/Wifi/Nvs/Ws2812b）提供底层驱动，APP_Display 负责实际像素渲染。
 */

#include "APP_Clock.h"
#include "APP_Display.h"
#include "APP_Provision.h"
#include "BSP_Ws2812b.h"
#include "BSP_Wifi.h"
#include "BSP_Nvs.h"
#include "config.h"
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// ── 静态成员初始化 ──
volatile APP_Clock::State APP_Clock::s_state = APP_Clock::State::OFF; ///< 时钟当前状态
volatile bool APP_Clock::s_24Hour = true;                              ///< 24 小时制标志（true=24h, false=12h）

// ── NVS 持久化键名 ──
static const char* NVS_KEY_24 = "use24h";           ///< 12/24 小时制存储键
static const char* NVS_KEY_PALETTE = "palette";     ///< 配色索引存储键
static const char* NVS_KEY_BRIGHT = "brightness_idx"; ///< 亮度档位索引存储键

// ── 亮度配置 ──
static const uint8_t BRIGHTNESS_LEVELS[] = DEFAULT_BRIGHTNESS_LEVELS; ///< 亮度档位表（5 档，值 30~150）
static volatile uint8_t s_brightnessIndex = 0;    ///< 当前亮度档位索引（0 ~ BRIGHTNESS_COUNT-1）
static volatile bool s_brightnessMode = false;    ///< 亮度调节界面激活标志（true=进入亮度调节）
static uint32_t s_lastKey4Ms = 0;                 ///< 上次 KEY4 短按时刻（ms）
static const uint32_t BRIGHTNESS_UI_TIMEOUT_MS = 3000; ///< 亮度调节界面无操作超时（ms）

// ── 亮度指示界面颜色 ──
static const uint8_t BRIGHT_UI_R = 0x3f;          ///< 亮度指示颜色 R 分量
static const uint8_t BRIGHT_UI_G = 0x72;          ///< 亮度指示颜色 G 分量
static const uint8_t BRIGHT_UI_B = 0xaf;          ///< 亮度指示颜色 B 分量

// ── 校准任务状态 ──
static volatile bool s_calibrating = false;        ///< 时间校准进行中标志

// ── 配网提示闪烁状态 ──
static volatile bool s_provisionBlinkActive = false;   ///< 配网闪烁激活标志
static volatile bool s_provisionBlinkVisible = true;   ///< 配网闪烁可见标志（交替翻转）
static uint32_t s_provisionBlinkStartMs = 0;           ///< 配网闪烁开始时刻（ms）
static uint32_t s_provisionBlinkLastToggleMs = 0;      ///< 配网闪烁上次翻转时刻（ms）
static const uint32_t PROVISION_BLINK_PERIOD_MS = 500; ///< 配网闪烁翻转周期（ms）
static const uint32_t PROVISION_BLINK_DURATION_MS = 1000; ///< 配网闪烁总持续时间（ms）

// ── 配色与呼吸灯 ──
static volatile uint8_t s_paletteIndex = 0;        ///< 当前配色方案索引（0 ~ PALETTE_COUNT-1）
static volatile bool s_breathingMode = false;      ///< 呼吸灯模式激活标志
static uint32_t s_breathStartMs = 0;               ///< 呼吸灯启动时刻（ms）
static uint32_t s_lastBreathUpdateMs = 0;          ///< 呼吸灯上次更新时刻（ms）

/**
 * @brief 计算呼吸灯三角波查找值（整数运算，避免浮点）
 * @param [in] step 当前步数（0 ~ BREATH_TOTAL_STEPS-1）
 * @return 亮度值（0 ~ 255）
 */
static inline uint8_t breathLutVal(uint16_t step) {
    step %= BREATH_TOTAL_STEPS;
    if (step < BREATH_TOTAL_STEPS / 2) {
        // 上升段：0..149 → 0..255
        return (uint8_t)(( (uint32_t)step * 255 + 74) / (BREATH_TOTAL_STEPS / 2 - 1));
    } else {
        // 下降段：150..299 → 255..0
        uint16_t s2 = BREATH_TOTAL_STEPS - 1 - step;
        return (uint8_t)(( (uint32_t)s2 * 255 + 74) / 149);
    }
}

/**
 * @brief 后台时间校准任务：启动 NTP 同步并等待结果
 * @param [in] pv 任务参数（未使用）
 * @note 超时 15 秒后自动退出并删除任务
 */
static void calibrateTimeTask(void* pv)
{
    s_calibrating = true;

    // 启动 NTP（东八区 UTC+8）
    BSP_Wifi::startNTP("pool.ntp.org", 8 * 3600, 0);

    // 轮询等待时间可用，超时 15s
    const int maxMs = 15000;
    int waited = 0;
    while (waited < maxMs)
    {
        time_t t = BSP_Wifi::getTime();
        if (t != 0)
        {
            // 成功获取时间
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

    // 超时未获取到时间
    printf("APP_Clock: time calibration timeout\n");
    s_calibrating = false;
    vTaskDelete(nullptr);
}

/**
 * @brief 初始化时钟应用：绑定按键回调、从 NVS 加载用户偏好
 */
void APP_Clock::begin() {
    // 绑定按键回调
    BSP_Button::attachCallback(onButton);

    // 从 NVS 读取用户偏好
    Preferences* prefs = BSP_Nvs::getPreferences();
    if (prefs) {
        s_24Hour = prefs->getBool(NVS_KEY_24, true);                         ///< 默认 24 小时制
        s_paletteIndex = static_cast<uint8_t>(prefs->getUInt(NVS_KEY_PALETTE, 0));
        s_brightnessIndex = static_cast<uint8_t>(prefs->getUInt(NVS_KEY_BRIGHT, 0) % BRIGHTNESS_COUNT);
        printf("APP_Clock: hour mode loaded: %s\n", s_24Hour ? "24h" : "12h");
    }
}

/**
 * @brief 时钟主循环：处理按键、配网、闪烁、亮度超时、呼吸灯计算、提交显示状态
 */
void APP_Clock::loop() {
    // 处理按键事件队列
    BSP_Button::processEvents();

    // 处理配网模式循环（DNS 与 HTTP 请求）
    APP_Provision::loop();

    // 配网提示闪烁：500ms 翻转一次，持续 1s
    if (s_provisionBlinkActive) {
        uint32_t nowMs = millis();
        if (nowMs - s_provisionBlinkStartMs >= PROVISION_BLINK_DURATION_MS) {
            // 闪烁结束
            s_provisionBlinkActive = false;
            s_provisionBlinkVisible = true;
        } else if (nowMs - s_provisionBlinkLastToggleMs >= PROVISION_BLINK_PERIOD_MS) {
            // 翻转可见性
            s_provisionBlinkVisible = !s_provisionBlinkVisible;
            s_provisionBlinkLastToggleMs = nowMs;
        }
    }

    // 亮度调节界面超时：3s 无 KEY4 操作则退出
    if (s_brightnessMode) {
        uint32_t nowMs = millis();
        if (nowMs - s_lastKey4Ms > BRIGHTNESS_UI_TIMEOUT_MS) {
            s_brightnessMode = false;
            printf("APP_Clock: exit brightness UI (timeout)\n");
        }
    }

    // 构建显示状态
    APP_Display::DisplayState ds{};
    ds.powerOn = (s_state == State::ON) && (!s_provisionBlinkActive || s_provisionBlinkVisible);
    ds.brightnessMode = s_brightnessMode;
    ds.brightnessIndex = s_brightnessIndex;
    ds.breathingMode = s_breathingMode;
    ds.paletteIndex = s_paletteIndex;
    ds.is24Hour = s_24Hour;

    // 填充当前时间
    if (BSP_Wifi::isConnected() && BSP_Wifi::getTime() != 0) {
        time_t now = BSP_Wifi::getTime();
        struct tm tmstruct;
        localtime_r(&now, &tmstruct);
        int hour = tmstruct.tm_hour;
        // 12 小时制转换
        if (!s_24Hour) { int h = hour % 12; if (h == 0) h = 12; hour = h; }
        ds.hour = (uint8_t)hour;
        ds.minute = (uint8_t)tmstruct.tm_min;
        ds.second = (uint8_t)tmstruct.tm_sec;
    } else {
        // 未连接或时间未同步时显示 00:00:00
        ds.hour = ds.minute = ds.second = 0;
    }

    // 计算目标亮度（呼吸灯模式下叠加三角波调制）
    uint8_t targetBrightness = BRIGHTNESS_LEVELS[s_brightnessIndex];
    if (s_breathingMode) {
        uint32_t nowMs = millis();
        if (s_breathStartMs == 0) s_breathStartMs = nowMs;
        uint32_t elapsed = nowMs - s_breathStartMs;
        uint32_t step = (elapsed / BREATH_STEP_MS) % BREATH_TOTAL_STEPS;
        uint8_t lutVal = breathLutVal(step);  // 三角波值 0..255
        uint8_t base = BRIGHTNESS_LEVELS[s_brightnessIndex];
        // 呼吸亮度 = 档位亮度 × 三角波比例
        uint8_t cur = (uint8_t)((base * (uint16_t)lutVal + 127) / 255);
        targetBrightness = cur;
    }
    ds.targetBrightness = targetBrightness;

    // 提交显示状态到渲染队列
    APP_Display::submitState(ds);
}

/**
 * @brief 按键事件回调（由 BSP_Button::processEvents() 触发）
 * @param [in] id 按键标识（BT1~BT4）
 * @param [in] ev 事件类型（短按/长按）
 *
 * 按键映射：
 * - KEY2 短按：切换 12/24 小时制
 * - KEY2 长按：手动校准网络时间
 * - KEY3 短按：循环切换配色方案
 * - KEY3 长按：进入/退出呼吸灯模式
 * - KEY4 短按：进入亮度调节 / 循环切换亮度档位
 * - KEY4 长按：启动配网模式
 * - KEY1 长按：开/关机
 */
void APP_Clock::onButton(uint8_t id, BSP_Button::Event ev) {
    // KEY2 短按：切换 12/24 小时制
    if (id == BSP_Button::BT2 && ev == BSP_Button::EVENT_SHORT_PRESS) {
        Preferences* prefs = BSP_Nvs::getPreferences();
        s_24Hour = !s_24Hour;
        if (prefs) prefs->putBool(NVS_KEY_24, s_24Hour);
        printf("APP_Clock: BT2 SHORT_PRESS -> toggle hour mode: %s\n", s_24Hour ? "24h" : "12h");
        return;
    }

    // KEY2 长按：非阻塞校准网络时间
    if (id == BSP_Button::BT2 && ev == BSP_Button::EVENT_LONG_PRESS) {
        if (!BSP_Wifi::isConnected()) {
            printf("APP_Clock: BT2 LONG_PRESS -> wifi not connected, cannot calibrate\n");
            return;
        }
        if (s_calibrating) {
            printf("APP_Clock: BT2 LONG_PRESS -> calibration already in progress\n");
            return;
        }
        // 创建后台校准任务
        BaseType_t res = xTaskCreate(calibrateTimeTask, "calibTime", 4096, nullptr, 2, nullptr);
        if (res != pdPASS) {
            printf("APP_Clock: BT2 LONG_PRESS -> failed to start calibration task\n");
        } else {
            printf("APP_Clock: BT2 LONG_PRESS -> calibration started\n");
        }
        return;
    }

    // KEY3 短按：循环切换配色方案
    if (id == BSP_Button::BT3 && ev == BSP_Button::EVENT_SHORT_PRESS) {
        Preferences* prefs = BSP_Nvs::getPreferences();
        s_paletteIndex = (s_paletteIndex + 1) % APP_Display::getPaletteCount();
        if (prefs) prefs->putUInt(NVS_KEY_PALETTE, s_paletteIndex);
        printf("APP_Clock: BT3 SHORT_PRESS -> palette %u\n", (unsigned)s_paletteIndex);
        return;
    }

    // KEY3 长按：进入/退出呼吸灯模式（仅开机状态下生效）
    if (id == BSP_Button::BT3 && ev == BSP_Button::EVENT_LONG_PRESS) {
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
            printf("APP_Clock: BT3 LONG_PRESS -> breathing OFF\n");
        }
        return;
    }

    // KEY4 短按：进入亮度调节界面 / 循环切换亮度档位
    if (id == BSP_Button::BT4 && ev == BSP_Button::EVENT_SHORT_PRESS) {
        if (!s_brightnessMode) {
            // 首次短按进入亮度调节界面
            s_brightnessMode = true;
            s_lastKey4Ms = millis();
            printf("APP_Clock: enter brightness UI\n");
            return;
        }
        // 亮度界面内短按：循环切换档位
        s_lastKey4Ms = millis();
        s_brightnessIndex = (s_brightnessIndex + 1) % BRIGHTNESS_COUNT;
        uint8_t level = BRIGHTNESS_LEVELS[s_brightnessIndex];
        Preferences* prefs2 = BSP_Nvs::getPreferences();
        if (prefs2) prefs2->putUInt(NVS_KEY_BRIGHT, s_brightnessIndex);
        printf("APP_Clock: BT4 SHORT_PRESS -> brightness %u (idx=%u)\n", (unsigned)level, (unsigned)s_brightnessIndex);
        return;
    }

    // KEY4 长按：启动配网模式（仅在亮度界面外处理）
    if (!s_brightnessMode && id == BSP_Button::BT4 && ev == BSP_Button::EVENT_LONG_PRESS) {
        printf("APP_Clock: BT4 LONG_PRESS -> starting provisioning mode\n");
        // 启动配网闪烁提示
        s_provisionBlinkActive = true;
        s_provisionBlinkVisible = true;
        s_provisionBlinkStartMs = millis();
        s_provisionBlinkLastToggleMs = s_provisionBlinkStartMs;
        APP_Provision::startProvisioning();
        return;
    }

    // 亮度调节界面内，仅允许 KEY1 长按（开关机）通过
    if (s_brightnessMode) {
        if (id != BSP_Button::BT1) return;
        if (ev != BSP_Button::EVENT_LONG_PRESS) return;
    } else {
        // 非亮度界面：仅处理 KEY1 长按作为开/关切换
        if (id != BSP_Button::BT1) return;
        if (ev != BSP_Button::EVENT_LONG_PRESS) return;
    }

    // KEY1 长按：开/关机切换
    if (s_state == State::OFF) {
        s_state = State::ON;
        // 开机时若 WiFi 已连接，启动 NTP 同步
        if (BSP_Wifi::isConnected()) {
            BSP_Wifi::startNTP("pool.ntp.org", 8 * 3600, 0);
        }
        {
            String ts = BSP_Wifi::getTimeString();
            const char* cts = ts.length() ? ts.c_str() : "N/A";
            printf("APP_Clock: KEY1 LONG_PRESS -> ON (time=%s)\n", cts);
        }
    } else {
        s_state = State::OFF;
        {
            String ts = BSP_Wifi::getTimeString();
            const char* cts = ts.length() ? ts.c_str() : "N/A";
            printf("APP_Clock: KEY1 LONG_PRESS -> OFF (time=%s)\n", cts);
        }
    }
}

/**
 * @brief 获取时钟当前状态
 * @return 当前 State 枚举值
 */
APP_Clock::State APP_Clock::getState() {
    return s_state;
}

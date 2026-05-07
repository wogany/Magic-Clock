/**
 * @file APP_Display.cpp
 * @brief APP 层数字显示渲染引擎
 *
 * 负责 0~9 数字字模映射、配色方案管理、差分刷新、独立显示任务。
 * 设计要点：
 * - 每个数字占 15 个灯珠，共 6 组（时/分/秒各 2 位）。
 * - 使用差分缓冲区，仅在像素变化时调用 show()，减少 SPI 通信开销。
 * - 颜色缓存（palette + 亮度指示色）一次性计算，避免每帧重复 gamma 校正。
 * - 显示任务以固定周期运行，通过 FreeRTOS 队列接收最新状态。
 */

#include "APP_Display.h"
#include "BSP_Ws2812b.h"
#include "config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

namespace {
    /// 数字字模表：DIGIT_MAP[digit][pixel]，1=点亮, 0=熄灭
    const uint8_t DIGIT_MAP[10][PIXELS_PER_DIGIT] = {
        {1,1,1, 1,0,1, 1,0,1, 1,0,1, 1,1,1},  ///< 0
        {1,1,1, 0,1,0, 0,1,0, 0,1,1, 0,1,0},  ///< 1
        {1,1,1, 0,0,1, 1,1,1, 1,0,0, 1,1,1},  ///< 2
        {1,1,1, 1,0,0, 1,1,1, 1,0,0, 1,1,1},  ///< 3
        {0,0,1, 1,0,0, 1,1,1, 1,0,1, 1,0,1},  ///< 4
        {1,1,1, 1,0,0, 1,1,1, 0,0,1, 1,1,1},  ///< 5
        {1,1,1, 1,0,1, 1,1,1, 0,0,1, 1,1,1},  ///< 6
        {0,0,1, 1,0,0, 0,0,1, 1,0,0, 1,1,1},  ///< 7
        {1,1,1, 1,0,1, 1,1,1, 1,0,1, 1,1,1},  ///< 8
        {1,1,1, 1,0,0, 1,1,1, 1,0,1, 1,1,1}   ///< 9
    };

    bool s_started = false;  ///< 模块启动标志
}

// ── 配色方案 ──

/**
 * @brief 配色方案结构体（时/分/秒三段各一种颜色）
 */
struct Palette {
    uint8_t hr, hg, hb;   ///< 时钟"时"段 RGB
    uint8_t mr, mg, mb;   ///< 时钟"分"段 RGB
    uint8_t sr, sg, sb;   ///< 时钟"秒"段 RGB
};

static const Palette PALETTES[] = {
    {45,108,223, 70,195,219, 243,241,105},  ///< 方案 0：蓝青黄
    {249,237,105, 240,138,93, 184,59,94},   ///< 方案 1：暖色
    {111,231,221, 52,144,222, 102,57,166}   ///< 方案 2：冷暖渐变
};
static const uint8_t PALETTE_COUNT = sizeof(PALETTES) / sizeof(PALETTES[0]); ///< 配色方案总数

// ── 亮度指示颜色（5 档对应 5 种颜色） ──
static const uint8_t BRIGHT_COLORS[][3] = {
    {0xE0, 0xF7, 0xFA},  ///< 档位 0
    {0x80, 0xDE, 0xEA},  ///< 档位 1
    {0x26, 0xC6, 0xDA},  ///< 档位 2
    {0x00, 0x97, 0xA7},  ///< 档位 3
    {0x00, 0x60, 0x64}   ///< 档位 4
};

// ── 颜色缓存 ──
static uint32_t s_cachedPalette[PALETTE_COUNT][3];  ///< gamma 校正后的 palette 颜色 [paletteIdx][段]
static uint32_t s_cachedBright[BRIGHTNESS_COUNT];    ///< gamma 校正后的亮度指示颜色
static bool s_cacheValid = false;                    ///< 缓存有效标志

/**
 * @brief 重建颜色缓存（对 palette 色和亮度指示色做一次性 gamma 校正）
 */
static void rebuildColorCache() {
    for (uint8_t p = 0; p < PALETTE_COUNT; ++p) {
        s_cachedPalette[p][0] = BSP_Ws2812b::colorCorrected(PALETTES[p].hr, PALETTES[p].hg, PALETTES[p].hb);
        s_cachedPalette[p][1] = BSP_Ws2812b::colorCorrected(PALETTES[p].mr, PALETTES[p].mg, PALETTES[p].mb);
        s_cachedPalette[p][2] = BSP_Ws2812b::colorCorrected(PALETTES[p].sr, PALETTES[p].sg, PALETTES[p].sb);
    }
    for (uint8_t b = 0; b < BRIGHTNESS_COUNT; ++b) {
        s_cachedBright[b] = BSP_Ws2812b::colorCorrected(BRIGHT_COLORS[b][0], BRIGHT_COLORS[b][1], BRIGHT_COLORS[b][2]);
    }
    s_cacheValid = true;
}

// ── 亮度指示界面的行索引映射 ──
static const uint8_t ROW_INDICES[BRIGHTNESS_COUNT][3] = {
    {0,1,2},    ///< 档位 0 对应的行
    {3,4,5},    ///< 档位 1 对应的行
    {6,7,8},    ///< 档位 2 对应的行
    {9,10,11},  ///< 档位 3 对应的行
    {12,13,14}  ///< 档位 4 对应的行
};

// ── 差分刷新缓冲区 ──
static uint32_t* s_prevPixels = nullptr;   ///< 上一帧像素颜色缓冲区
static uint16_t s_prevPixelCount = 0;      ///< 缓冲区容量（灯珠数）
static uint8_t s_prevBrightness = 0;       ///< 上一帧亮度值

// ── FreeRTOS 同步原语与任务 ──
static QueueHandle_t s_stateQueue = nullptr;        ///< 显示状态队列（容量 1，覆盖式）
static SemaphoreHandle_t s_displayMutex = nullptr;  ///< 显示渲染互斥锁
static TaskHandle_t s_displayTaskHandle = nullptr;  ///< 显示任务句柄
static APP_Display::DisplayState s_lastState;       ///< 上一次渲染的状态

/**
 * @brief 内部无锁写数字函数（假定已持有 mutex 或在单任务模式下调用）
 * @param [in] digit     数字 0~9
 * @param [in] baseIndex 灯带起始像素索引
 * @param [in] color     32-bit 颜色值
 */
static void displayDigitNoLock(uint8_t digit, uint16_t baseIndex, uint32_t color) {
    if (digit > 9) return;
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) return;
    for (uint16_t i = 0; i < PIXELS_PER_DIGIT; ++i) {
        uint16_t idx = baseIndex + i;
        if (DIGIT_MAP[digit][i]) strip->setPixelColor(idx, color);
        else strip->setPixelColor(idx, 0);
    }
}

/**
 * @brief 内部无锁清除一组数字区域
 * @param [in] baseIndex 起始像素索引
 */
static void clearNoLock(uint16_t baseIndex) {
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) return;
    for (uint16_t i = 0; i < PIXELS_PER_DIGIT; ++i) strip->setPixelColor(baseIndex + i, 0);
}

/**
 * @brief 确保差分缓冲区与当前灯带像素数一致（不一致时重新分配）
 * @param [in] strip 灯带指针
 */
static void ensurePrevBuffer(Adafruit_NeoPixel* strip) {
    if (!strip) return;
    uint16_t total = strip->numPixels();
    if (s_prevPixels == nullptr || s_prevPixelCount != total) {
        if (s_prevPixels) delete[] s_prevPixels;
        s_prevPixels = new uint32_t[total];
        s_prevPixelCount = total;
        // 用当前灯带状态初始化缓冲区
        for (uint16_t i = 0; i < total; ++i) s_prevPixels[i] = strip->getPixelColor(i);
    }
}

static const TickType_t DISPLAY_TASK_PERIOD_MS = 20; ///< 显示任务刷新周期（ms）

/**
 * @brief 内部渲染实现（无锁，由 render() 在持有 mutex 或降级模式下调用）
 * @param [in] state 显示状态
 * @param [in] strip 灯带指针
 *
 * 根据状态执行三种渲染模式：
 * 1. 关机 → 清除所有数字区域
 * 2. 亮度调节界面 → 仅在对应行点亮指示灯
 * 3. 正常时钟显示 → 按时/分/秒配色渲染 6 位数字
 * 最后进行差分比较，仅在有变化时调用 show()。
 */
static void renderInternal(const APP_Display::DisplayState& state, Adafruit_NeoPixel* strip) {
    ensurePrevBuffer(strip);
    uint16_t total = strip->numPixels();

    if (!state.powerOn) {
        // 关机模式：清除所有数字区域
        for (uint8_t g = 0; g < DISPLAY_GROUPS; ++g) clearNoLock(g * PIXELS_PER_DIGIT);
    } else if (state.brightnessMode) {
        // 亮度调节界面：仅在指定行点亮指示灯
        uint8_t bi = state.brightnessIndex % BRIGHTNESS_COUNT;
        uint32_t uiColor = s_cacheValid ? s_cachedBright[bi]
            : BSP_Ws2812b::colorCorrected(BRIGHT_COLORS[bi][0], BRIGHT_COLORS[bi][1], BRIGHT_COLORS[bi][2]);
        // 先清空全部像素
        for (uint16_t i = 0; i < total; ++i) strip->setPixelColor(i, 0);
        // 在每组中点亮对应行
        for (uint8_t grp = 0; grp < DISPLAY_GROUPS; ++grp) {
            uint16_t base = grp * PIXELS_PER_DIGIT;
            for (uint8_t c = 0; c < 3; ++c) {
                uint8_t idx = ROW_INDICES[bi][c];
                strip->setPixelColor(base + idx, uiColor);
            }
        }
    } else {
        // 正常时钟显示：时/分/秒各使用对应配色
        uint8_t pi = state.paletteIndex % PALETTE_COUNT;
        uint32_t colorHour = s_cacheValid ? s_cachedPalette[pi][0]
            : BSP_Ws2812b::colorCorrected(PALETTES[pi].hr, PALETTES[pi].hg, PALETTES[pi].hb);
        uint32_t colorMin  = s_cacheValid ? s_cachedPalette[pi][1]
            : BSP_Ws2812b::colorCorrected(PALETTES[pi].mr, PALETTES[pi].mg, PALETTES[pi].mb);
        uint32_t colorSec  = s_cacheValid ? s_cachedPalette[pi][2]
            : BSP_Ws2812b::colorCorrected(PALETTES[pi].sr, PALETTES[pi].sg, PALETTES[pi].sb);
        displayDigitNoLock((state.hour / 10) % 10,   0 * PIXELS_PER_DIGIT, colorHour);
        displayDigitNoLock(state.hour % 10,           1 * PIXELS_PER_DIGIT, colorHour);
        displayDigitNoLock((state.minute / 10) % 10,  2 * PIXELS_PER_DIGIT, colorMin);
        displayDigitNoLock(state.minute % 10,          3 * PIXELS_PER_DIGIT, colorMin);
        displayDigitNoLock((state.second / 10) % 10,  4 * PIXELS_PER_DIGIT, colorSec);
        displayDigitNoLock(state.second % 10,          5 * PIXELS_PER_DIGIT, colorSec);
    }

    // 差分比较：逐像素检测变化
    bool changed = false;
    for (uint16_t i = 0; i < total; ++i) {
        uint32_t cur = strip->getPixelColor(i);
        if (s_prevPixels == nullptr || cur != s_prevPixels[i]) {
            changed = true;
            if (s_prevPixels) s_prevPixels[i] = cur;
        }
    }
    // 亮度变化检测
    if (state.targetBrightness != s_prevBrightness) {
        strip->setBrightness(state.targetBrightness);
        s_prevBrightness = state.targetBrightness;
        changed = true;
    }
    // 仅在有变化时发送数据到灯带
    if (changed) strip->show();
}

/**
 * @brief 渲染整帧（获取 mutex 后调用 renderInternal）
 * @param [in] state 显示状态
 */
void APP_Display::render(const DisplayState& state) {
    if (!s_started) return;
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) return;

    // 获取 mutex（若存在），否则降级为无锁渲染
    bool locked = false;
    if (s_displayMutex) {
        if (xSemaphoreTake(s_displayMutex, pdMS_TO_TICKS(100)) != pdTRUE) return;
        locked = true;
    }

    renderInternal(state, strip);

    if (locked) xSemaphoreGive(s_displayMutex);
}

/**
 * @brief 将显示状态提交到队列（覆盖式），队列未就绪时降级为同步 render
 * @param [in] state 显示状态
 */
void APP_Display::submitState(const DisplayState& state) {
    if (!s_stateQueue) {
        APP_Display::render(state);
        return;
    }
    xQueueOverwrite(s_stateQueue, &state);
}

/**
 * @brief 显示任务主循环：以固定周期从队列读取最新状态并渲染
 * @param [in] pv 任务参数（未使用）
 */
static void displayTask(void* pv) {
    APP_Display::DisplayState localState = {};
    if (s_stateQueue) xQueuePeek(s_stateQueue, &localState, 0);
    s_lastState = localState;
    for (;;) {
        if (s_stateQueue && xQueueReceive(s_stateQueue, &localState, pdMS_TO_TICKS(DISPLAY_TASK_PERIOD_MS)) == pdTRUE) {
            // 成功读取新状态
        } else {
            // 超时，使用上次状态（保持刷新）
            localState = s_lastState;
        }
        APP_Display::render(localState);
        s_lastState = localState;
    }
}

/**
 * @brief 获取配色方案总数
 * @return 配色方案数量
 */
uint8_t APP_Display::getPaletteCount() {
    return PALETTE_COUNT;
}

/**
 * @brief 初始化显示模块：创建同步原语、启动显示任务、构建颜色缓存
 * @note 必须在 BSP_Ws2812b::begin() 之后调用
 */
void APP_Display::begin() {
    s_started = true;
    if (!s_displayMutex) s_displayMutex = xSemaphoreCreateMutex();
    if (!s_stateQueue) s_stateQueue = xQueueCreate(1, sizeof(DisplayState));
    // 启动显示任务（优先级 2，堆栈 4096 字节）
    xTaskCreate(displayTask, "displayTask", 4096, nullptr, 2, &s_displayTaskHandle);
    // 构建颜色缓存
    rebuildColorCache();
}

/**
 * @brief 释放显示模块资源：停止任务、释放缓冲区、删除同步原语
 */
void APP_Display::end() {
    // 停止显示任务
    if (s_displayTaskHandle) {
        vTaskDelete(s_displayTaskHandle);
        s_displayTaskHandle = nullptr;
    }
    // 释放差分缓冲区
    if (s_prevPixels) {
        delete[] s_prevPixels;
        s_prevPixels = nullptr;
        s_prevPixelCount = 0;
    }
    // 删除同步原语
    if (s_stateQueue) {
        vQueueDelete(s_stateQueue);
        s_stateQueue = nullptr;
    }
    if (s_displayMutex) {
        vSemaphoreDelete(s_displayMutex);
        s_displayMutex = nullptr;
    }
    s_cacheValid = false;
    s_prevBrightness = 0;
    s_started = false;
}

/**
 * @brief 在指定基点显示单个数字（线程安全，获取 mutex 后写入）
 * @param [in] digit     数字 0~9
 * @param [in] baseIndex 灯带起始像素索引
 * @param [in] color     32-bit 颜色值
 */
void APP_Display::displayDigit(uint8_t digit, uint16_t baseIndex, uint32_t color) {
    if (!s_started) return;
    if (digit > 9) return;
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) return;
    // 尝试获取 mutex 后写入
    if (s_displayMutex && xSemaphoreTake(s_displayMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        displayDigitNoLock(digit, baseIndex, color);
        xSemaphoreGive(s_displayMutex);
        return;
    }
    // mutex 获取失败或不存在，降级为无锁写入
    displayDigitNoLock(digit, baseIndex, color);
}

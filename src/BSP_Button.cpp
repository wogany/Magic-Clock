/**
 * @file BSP_Button.cpp
 * @brief BSP 层按键驱动（中断驱动 + 去抖 + 长短按 + 互锁）
 *
 * 设计要点：
 * - ISR 仅做最小工作（判断上/下沿、入队），主上下文通过 processEvents() 处理队列并调用回调。
 * - 长按判定采用双阶段策略：processEvents() 周期性检查是否达到长按阈值并立即产生事件；
 *   互锁（s_lockOwner）仅在按键松开时释放，避免竞争。
 * - 短按判定在松开时根据持续时长是否在 [shortMin, shortMax] 窗口内决定。
 */

#include "BSP_Button.h"
#include <esp_timer.h>

namespace
{
    const uint8_t DEFAULT_PINS[BSP_Button::BUTTON_COUNT] = {
        BSP_BUTTON_PIN_BT1,
        BSP_BUTTON_PIN_BT2,
        BSP_BUTTON_PIN_BT3,
        BSP_BUTTON_PIN_BT4};

    uint8_t s_pins[BSP_Button::BUTTON_COUNT];                    ///< 按键引脚配置
    volatile bool s_levelLow[BSP_Button::BUTTON_COUNT];          ///< 当前电平状态（true=低电平/按下）
    volatile uint64_t s_pressStartUs[BSP_Button::BUTTON_COUNT];  ///< 按下时刻（微秒），0 表示未按下

    // 长按阈值（微秒），BT1~BT3 为 3s，BT4 为 5s
    uint64_t s_longPressUs[BSP_Button::BUTTON_COUNT] = {
        3000ULL * 1000ULL, 3000ULL * 1000ULL, 3000ULL * 1000ULL, 5000ULL * 1000ULL};
    // 短按时间窗口（微秒），200ms ~ 500ms
    uint64_t s_shortMinUs[BSP_Button::BUTTON_COUNT] = {
        200ULL * 1000ULL, 200ULL * 1000ULL, 200ULL * 1000ULL, 200ULL * 1000ULL};
    uint64_t s_shortMaxUs[BSP_Button::BUTTON_COUNT] = {
        500ULL * 1000ULL, 500ULL * 1000ULL, 500ULL * 1000ULL, 500ULL * 1000ULL};
    // 按下期间是否已触发过长按事件（true=已触发，避免松开时重复触发）
    volatile bool s_longFired[BSP_Button::BUTTON_COUNT] = {false, false, false, false};

    /**
     * @brief 事件队列条目
     */
    struct EventItem
    {
        uint8_t id;       ///< 按键索引（0~BUTTON_COUNT-1）
        uint8_t ev;       ///< 事件类型（对应 BSP_Button::Event 枚举值）
        uint64_t tsUs;    ///< 事件时间戳（微秒）
    };

    constexpr int EVT_QUEUE_SIZE = 16;                  ///< 环形队列容量（2 的幂）
    volatile EventItem s_evtQueue[EVT_QUEUE_SIZE];      ///< 环形事件队列
    volatile uint8_t s_qHead = 0;                       ///< 队列头指针（写入位置）
    volatile uint8_t s_qTail = 0;                       ///< 队列尾指针（读取位置）

    BSP_Button::ButtonCallback s_callback = nullptr;   ///< 注册的事件回调函数
    volatile bool s_ready = false;                      ///< 模块初始化完成标志
    volatile bool s_active = false;                     ///< 中断已激活标志（true=正在响应按键）
    volatile bool s_interlockEnabled = true;            ///< 互锁功能启用标志（默认启用）
    volatile int8_t s_lockOwner = -1;                   ///< 互锁拥有者索引（-1=无拥有者）

    /**
     * @brief 从 ISR 向事件队列压入一个事件（队列满时丢弃最旧事件）
     * @param [in] id    按键索引
     * @param [in] ev    事件类型
     * @param [in] tsUs  时间戳（微秒）
     */
    inline void pushEventFromIsr(uint8_t id, uint8_t ev, uint64_t tsUs)
    {
        uint8_t next = (s_qHead + 1) & (EVT_QUEUE_SIZE - 1);
        if (next == s_qTail)
        {
            // 队列满，丢弃最旧事件（推进尾指针）
            s_qTail = (s_qTail + 1) & (EVT_QUEUE_SIZE - 1);
        }
        s_evtQueue[s_qHead].id = id;
        s_evtQueue[s_qHead].ev = ev;
        s_evtQueue[s_qHead].tsUs = tsUs;
        s_qHead = next;
    }

    /**
     * @brief 从主上下文向事件队列压入一个事件（关中断保证原子性）
     * @param [in] id    按键索引
     * @param [in] ev    事件类型
     * @param [in] tsUs  时间戳（微秒）
     */
    inline void pushEventMain(uint8_t id, uint8_t ev, uint64_t tsUs)
    {
        noInterrupts();
        uint8_t next = (s_qHead + 1) & (EVT_QUEUE_SIZE - 1);
        if (next == s_qTail)
        {
            s_qTail = (s_qTail + 1) & (EVT_QUEUE_SIZE - 1);
        }
        s_evtQueue[s_qHead].id = id;
        s_evtQueue[s_qHead].ev = ev;
        s_evtQueue[s_qHead].tsUs = tsUs;
        s_qHead = next;
        interrupts();
    }

    /**
     * @brief 从事件队列弹出一个事件（关中断保护临界区）
     * @param [out] outId   按键索引
     * @param [out] outEv   事件类型
     * @param [out] outTsUs 时间戳（微秒）
     * @return true 成功弹出一个事件，false 队列为空
     */
    bool popEventInternal(uint8_t &outId, uint8_t &outEv, uint64_t &outTsUs)
    {
        noInterrupts();
        if (s_qHead == s_qTail)
        {
            interrupts();
            return false;
        }
        // volatile 对象不可直接拷贝，逐字段读取到本地临时变量
        EventItem it;
        it.id = s_evtQueue[s_qTail].id;
        it.ev = s_evtQueue[s_qTail].ev;
        it.tsUs = s_evtQueue[s_qTail].tsUs;
        s_qTail = (s_qTail + 1) & (EVT_QUEUE_SIZE - 1);
        interrupts();
        outId = it.id;
        outEv = it.ev;
        outTsUs = it.tsUs;
        return true;
    }

    /**
     * @brief 通用中断处理函数，处理指定按键的上/下沿事件
     * @param [in] idx 按键索引
     * @note 下沿（按下）时获取互锁并记录时间戳；上沿（松开）时根据持续时长产生短按/长按事件并释放互锁
     */
    void IRAM_ATTR handleInterruptFor(uint8_t idx)
    {
        uint8_t pin = s_pins[idx];
        int level = digitalRead(pin);  // 0=低电平(按下), 1=高电平(释放)
        uint64_t ts = esp_timer_get_time();

        if (level == LOW)
        {
            s_levelLow[idx] = true;
            // 互锁未启用或无拥有者时，本按键成为互锁拥有者
            if (!s_interlockEnabled || s_lockOwner == -1)
            {
                s_lockOwner = idx;
                s_pressStartUs[idx] = ts;
                s_longFired[idx] = false;
            }
        }
        else
        {
            s_levelLow[idx] = false;
            // 仅互锁未启用或本按键为拥有者时处理释放
            if (!s_interlockEnabled || s_lockOwner == idx)
            {
                uint64_t start = s_pressStartUs[idx];
                uint64_t dur = (start == 0) ? 0 : (ts - start);

                // 若按下期间已触发长按，松开时不再产生事件
                if (!s_longFired[idx])
                {
                    if (dur >= s_longPressUs[idx])
                    {
                        pushEventFromIsr(idx, static_cast<uint8_t>(BSP_Button::EVENT_LONG_PRESS), ts);
                    }
                    else if (dur >= s_shortMinUs[idx] && dur <= s_shortMaxUs[idx])
                    {
                        pushEventFromIsr(idx, static_cast<uint8_t>(BSP_Button::EVENT_SHORT_PRESS), ts);
                    }
                }

                // 清除按下时间戳，松开时释放互锁
                s_pressStartUs[idx] = 0;
                if (s_interlockEnabled)
                {
                    s_lockOwner = -1;
                }
                s_longFired[idx] = false;
            }
        }
    }

    // 每个按键的专用 ISR 入口（避免 attachInterrupt 传参依赖平台扩展）
    void IRAM_ATTR isr0() { handleInterruptFor(0); }
    void IRAM_ATTR isr1() { handleInterruptFor(1); }
    void IRAM_ATTR isr2() { handleInterruptFor(2); }
    void IRAM_ATTR isr3() { handleInterruptFor(3); }
}

/**
 * @brief 使用默认引脚初始化按键模块
 */
void BSP_Button::begin()
{
    begin(nullptr);
}

/**
 * @brief 使用指定引脚数组初始化按键模块
 * @param [in] pins 长度为 BUTTON_COUNT 的引脚数组，nullptr 时使用默认引脚
 */
void BSP_Button::begin(const uint8_t pins[BSP_Button::BUTTON_COUNT])
{
    for (uint8_t i = 0; i < BUTTON_COUNT; ++i)
    {
        s_pins[i] = (pins ? pins[i] : DEFAULT_PINS[i]);
        pinMode(s_pins[i], INPUT_PULLUP);
        s_levelLow[i] = (digitalRead(s_pins[i]) == LOW);
        s_pressStartUs[i] = 0;
    }
    s_ready = true;
}

/**
 * @brief 激活或停用按键中断响应
 * @param [in] active true=绑定中断、开始响应，false=解绑中断、停止响应
 * @note 需先调用 begin() 完成初始化
 */
void BSP_Button::setActive(bool active)
{
    if (!s_ready) return;
    if (active && !s_active)
    {
        // 绑定中断处理函数
        attachInterrupt(digitalPinToInterrupt(s_pins[0]), isr0, CHANGE);
        attachInterrupt(digitalPinToInterrupt(s_pins[1]), isr1, CHANGE);
        attachInterrupt(digitalPinToInterrupt(s_pins[2]), isr2, CHANGE);
        attachInterrupt(digitalPinToInterrupt(s_pins[3]), isr3, CHANGE);
        s_active = true;
        printf("BSP_Button: activated, input now available\n");
    }
    else if (!active && s_active)
    {
        // 解绑中断
        detachInterrupt(digitalPinToInterrupt(s_pins[0]));
        detachInterrupt(digitalPinToInterrupt(s_pins[1]));
        detachInterrupt(digitalPinToInterrupt(s_pins[2]));
        detachInterrupt(digitalPinToInterrupt(s_pins[3]));
        s_active = false;
        printf("BSP_Button: deactivated, input disabled\n");
    }
}

/**
 * @brief 查询按键中断是否已激活
 * @return true 表示已激活
 */
bool BSP_Button::isActive()
{
    return s_active;
}

/**
 * @brief 处理按键事件队列：检查长按阈值并消费事件调用回调
 * @note 应在主循环中周期性调用。长按在按下期间达到阈值时立即产生事件。
 */
void BSP_Button::processEvents()
{
    if (!s_ready)
        return;

    // 检查按下期间是否已达到长按阈值（在主上下文执行，避免 ISR 内耗时计算）
    uint64_t nowUs = esp_timer_get_time();
    for (uint8_t i = 0; i < BSP_Button::BUTTON_COUNT; ++i)
    {
        // 仅处理仍处于按下、未触发过长按、且互锁允许的按键
        if (s_levelLow[i] && s_pressStartUs[i] != 0 && !s_longFired[i])
        {
            if (!s_interlockEnabled || s_lockOwner == i)
            {
                uint64_t dur = nowUs - s_pressStartUs[i];
                if (dur >= s_longPressUs[i])
                {
                    // 通过主上下文安全入队产生长按事件
                    pushEventMain(i, static_cast<uint8_t>(BSP_Button::EVENT_LONG_PRESS), nowUs);
                    s_longFired[i] = true;
                }
            }
        }
    }

    // 消费事件队列，调用回调
    uint8_t id, ev;
    uint64_t ts;
    while (popEventInternal(id, ev, ts))
    {
        if (s_callback)
        {
            s_callback(id, static_cast<BSP_Button::Event>(ev));
        }
    }
}

/**
 * @brief 注册按键事件回调
 * @param [in] cb 回调函数指针，nullptr 取消注册
 */
void BSP_Button::attachCallback(ButtonCallback cb)
{
    s_callback = cb;
}

/**
 * @brief 取消回调注册
 */
void BSP_Button::detachCallback()
{
    s_callback = nullptr;
}

/**
 * @brief 查询指定按键当前是否处于按下状态
 * @param [in] id 按键标识
 * @return true 表示按下（低电平有效）
 */
bool BSP_Button::isPressed(ButtonId id)
{
    if (!s_ready)
        return false;
    uint8_t idx = static_cast<uint8_t>(id);
    if (idx >= BUTTON_COUNT)
        return false;
    return s_levelLow[idx];
}

/**
 * @brief 从事件队列中取出一个事件
 * @param [out] outId   按键标识
 * @param [out] outEv   事件类型
 * @param [out] outTsUs 时间戳（微秒）
 * @return true 成功取出，false 队列为空
 */
bool BSP_Button::popEvent(ButtonId &outId, Event &outEv, uint64_t &outTsUs)
{
    uint8_t id, ev;
    uint64_t ts;
    bool ok = popEventInternal(id, ev, ts);
    if (!ok)
        return false;
    outId = static_cast<ButtonId>(id);
    outEv = static_cast<Event>(ev);
    outTsUs = ts;
    return true;
}

/**
 * @brief 设置指定按键的长按阈值
 * @param [in] id 按键标识
 * @param [in] ms 长按阈值（毫秒）
 */
void BSP_Button::setLongPressMs(ButtonId id, uint32_t ms)
{
    uint8_t idx = static_cast<uint8_t>(id);
    if (idx >= BUTTON_COUNT)
        return;
    s_longPressUs[idx] = static_cast<uint64_t>(ms) * 1000ULL;
}

/**
 * @brief 设置指定按键的短按时间窗口
 * @param [in] id    按键标识
 * @param [in] minMs 短按最小持续时间（毫秒）
 * @param [in] maxMs 短按最大持续时间（毫秒）
 */
void BSP_Button::setShortPressWindowMs(ButtonId id, uint32_t minMs, uint32_t maxMs)
{
    uint8_t idx = static_cast<uint8_t>(id);
    if (idx >= BUTTON_COUNT)
        return;
    if (minMs > maxMs)  // 参数合法性校验
        return;
    s_shortMinUs[idx] = static_cast<uint64_t>(minMs) * 1000ULL;
    s_shortMaxUs[idx] = static_cast<uint64_t>(maxMs) * 1000ULL;
}

void BSP_Button::enableInterlock(bool enable)
{
    noInterrupts();
    s_interlockEnabled = enable;
    if (!enable)
    {
        // 取消互锁时清除拥有者
        s_lockOwner = -1;
    }
    interrupts();
}

bool BSP_Button::isInterlockEnabled()
{
    return s_interlockEnabled;
}

bool BSP_Button::isReady()
{
    return s_ready;
}

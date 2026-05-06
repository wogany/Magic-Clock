#include "BSP_Button.h"
#include <esp_timer.h>

// 中断驱动实现：ISR 仅做最小工作（判断上/下并入队），主循环通过 processEvents() 处理队列并调用回调
//
// 设计/注释要点：
// - ISR 中尽量只做最低限度的状态记录与入队，避免阻塞或调用复杂函数。
// - 长按判定采用双阶段策略：在主上下文的 `processEvents()` 中周期性检查是否达到长按阈值，
//   一旦达到则立即产生长按事件（便于业务在按住期间响应）。互锁（s_lockOwner）不会在触发时释放，
//   只有在按键真正松开时释放互锁（避免竞争）。
namespace
{
    const uint8_t DEFAULT_PINS[BSP_Button::BUTTON_COUNT] = {
        BSP_BUTTON_PIN_BT1,
        BSP_BUTTON_PIN_BT2,
        BSP_BUTTON_PIN_BT3,
        BSP_BUTTON_PIN_BT4};

    // 引脚配置
    uint8_t s_pins[BSP_Button::BUTTON_COUNT];

    // 当前电平（低电平表示按下）
    volatile bool s_levelLow[BSP_Button::BUTTON_COUNT];

    // 记录按下时间（微秒）
    volatile uint64_t s_pressStartUs[BSP_Button::BUTTON_COUNT];

    // 长按阈值（微秒）
    uint64_t s_longPressUs[BSP_Button::BUTTON_COUNT] = {3000ULL * 1000ULL, 3000ULL * 1000ULL, 3000ULL * 1000ULL, 5000ULL * 1000ULL};
    // 短按时间窗口（微秒）：已更新为 200ms ~ 500ms（按键松开且持续时长在区间内视为短按）
    uint64_t s_shortMinUs[BSP_Button::BUTTON_COUNT] = {200ULL * 1000ULL, 200ULL * 1000ULL, 200ULL * 1000ULL, 200ULL * 1000ULL};
    uint64_t s_shortMaxUs[BSP_Button::BUTTON_COUNT] = {500ULL * 1000ULL, 500ULL * 1000ULL, 500ULL * 1000ULL, 500ULL * 1000ULL};
    // 标记是否已在按下期间触发过长按事件（用于避免释放时重复触发）
    volatile bool s_longFired[BSP_Button::BUTTON_COUNT] = {false, false, false, false};

    // 事件队列（环形缓冲）
    struct EventItem
    {
        uint8_t id;
        uint8_t ev;
        uint64_t tsUs;
    };
    constexpr int EVT_QUEUE_SIZE = 16;
    volatile EventItem s_evtQueue[EVT_QUEUE_SIZE];
    volatile uint8_t s_qHead = 0;
    volatile uint8_t s_qTail = 0;

    BSP_Button::ButtonCallback s_callback = nullptr;
    volatile bool s_ready = false;
    // 标记按键输入是否已被激活（只有激活后中断绑定并响应事件）
    volatile bool s_active = false;
    // 互锁状态与拥有者：默认为启用互锁，且无拥有者（-1）
    volatile bool s_interlockEnabled = true;
    volatile int8_t s_lockOwner = -1;

    // 将事件入队（在 ISR 中被调用）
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

    // 主上下文安全的入队函数（在非 ISR 中调用时使用）
    inline void pushEventMain(uint8_t id, uint8_t ev, uint64_t tsUs)
    {
        // 在主上下文调用时需要屏蔽中断以保证队列操作的原子性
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

    // 从队列弹出一个事件（主上下文调用，需保护临界区）
    bool popEventInternal(uint8_t &outId, uint8_t &outEv, uint64_t &outTsUs)
    {
        noInterrupts();
        if (s_qHead == s_qTail)
        {
            interrupts();
            return false;
        }
            // 由于 s_evtQueue 为 volatile，不可直接拷贝整个对象（会导致不可用的复制构造），
            // 因此逐字段读取到本地临时变量再推进队列指针。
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

    // 通用 ISR：传入被触发的引脚索引
    void IRAM_ATTR handleInterruptFor(uint8_t idx)
    {
        uint8_t pin = s_pins[idx];
        int level = digitalRead(pin); // 0: low(按下), 1: high(释放)
        uint64_t ts = esp_timer_get_time();
        if (level == LOW)
        {
            s_levelLow[idx] = true;
            // 如果互锁已启用且无拥有者，则成为拥有者并记录按下时间；
            // 否则若已有其他拥有者，则忽略该按键的按下时间记录（仍更新电平状态）
            if (!s_interlockEnabled || s_lockOwner == -1)
            {
                // 记录成为互锁拥有者并记录按下时间，长按触发标记重置
                s_lockOwner = idx;
                s_pressStartUs[idx] = ts;
                s_longFired[idx] = false; // 按下周期内尚未触发长按
            }
        }
        else
        {
            s_levelLow[idx] = false;
            // 仅当互锁未启用或本按键为当前互锁拥有者时，处理释放事件
            if (!s_interlockEnabled || s_lockOwner == idx)
            {
                uint64_t start = s_pressStartUs[idx];
                uint64_t dur = (start == 0) ? 0 : (ts - start);
                // 释放时产生事件：
                // - 若长按已在按下期间触发（s_longFired==true），则不重复触发任何事件。
                // - 否则，根据时长判断：>= long -> 长按；在短按窗口内 -> 短按；其他时长不触发事件。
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
                    else
                    {
                        // 时长不满足短按或长按条件：不产生事件
                    }
                }
                // 清除按下时间并在松开时释放互锁
                s_pressStartUs[idx] = 0;
                if (s_interlockEnabled)
                {
                    s_lockOwner = -1; // 互锁在松开时释放
                }
                // 重置长按触发标记，为下一次按下周期做准备
                s_longFired[idx] = false;
            }
        }
    }

    // 为每个按键提供专用 ISR（避免在 attachInterrupt 中传参数依赖平台扩展）
    void IRAM_ATTR isr0() { handleInterruptFor(0); }
    void IRAM_ATTR isr1() { handleInterruptFor(1); }
    void IRAM_ATTR isr2() { handleInterruptFor(2); }
    void IRAM_ATTR isr3() { handleInterruptFor(3); }
}

void BSP_Button::begin()
{
    begin(nullptr);
}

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

void BSP_Button::setActive(bool active)
{
    if (!s_ready) return; // 未初始化前不可激活
    if (active && !s_active)
    {
        // 绑定中断处理函数，开始响应按键
        attachInterrupt(digitalPinToInterrupt(s_pins[0]), isr0, CHANGE);
        attachInterrupt(digitalPinToInterrupt(s_pins[1]), isr1, CHANGE);
        attachInterrupt(digitalPinToInterrupt(s_pins[2]), isr2, CHANGE);
        attachInterrupt(digitalPinToInterrupt(s_pins[3]), isr3, CHANGE);
        s_active = true;
        printf("BSP_Button: activated, input now available\n");
    }
    else if (!active && s_active)
    {
        // 解绑中断并停止响应
        detachInterrupt(digitalPinToInterrupt(s_pins[0]));
        detachInterrupt(digitalPinToInterrupt(s_pins[1]));
        detachInterrupt(digitalPinToInterrupt(s_pins[2]));
        detachInterrupt(digitalPinToInterrupt(s_pins[3]));
        s_active = false;
        printf("BSP_Button: deactivated, input disabled\n");
    }
}

bool BSP_Button::isActive()
{
    return s_active;
}

void BSP_Button::processEvents()
{
    if (!s_ready)
        return;
    // 检查按下期间是否已达到长按阈值：满足时立即触发长按事件，但不释放互锁（在松开时释放互锁）
    // 该检查在主上下文执行，避免在 ISR 内进行耗时计算
    uint64_t nowUs = esp_timer_get_time();
    for (uint8_t i = 0; i < BSP_Button::BUTTON_COUNT; ++i)
    {
        // 仅处理仍处于按下且未触发过长按的按键
        if (s_levelLow[i] && s_pressStartUs[i] != 0 && !s_longFired[i])
        {
            // 只有互锁允许或当前按键为拥有者时才可能触发
            if (!s_interlockEnabled || s_lockOwner == i)
            {
                uint64_t dur = nowUs - s_pressStartUs[i];
                if (dur >= s_longPressUs[i])
                {
                    // 通过主上下文安全入队产生长按事件，避免在此处直接调用回调
                    pushEventMain(i, static_cast<uint8_t>(BSP_Button::EVENT_LONG_PRESS), nowUs);
                    s_longFired[i] = true; // 标记已触发，避免释放时重复发
                }
            }
        }
    }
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

void BSP_Button::attachCallback(ButtonCallback cb)
{
    s_callback = cb;
}

void BSP_Button::detachCallback()
{
    s_callback = nullptr;
}

bool BSP_Button::isPressed(ButtonId id)
{
    if (!s_ready)
        return false;
    uint8_t idx = static_cast<uint8_t>(id);
    if (idx >= BUTTON_COUNT)
        return false;
    return s_levelLow[idx];
}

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

void BSP_Button::setLongPressMs(ButtonId id, uint32_t ms)
{
    uint8_t idx = static_cast<uint8_t>(id);
    if (idx >= BUTTON_COUNT)
        return;
    s_longPressUs[idx] = static_cast<uint64_t>(ms) * 1000ULL;
}

void BSP_Button::setShortPressWindowMs(ButtonId id, uint32_t minMs, uint32_t maxMs)
{
    uint8_t idx = static_cast<uint8_t>(id);
    if (idx >= BUTTON_COUNT)
        return;
    // 防止错误输入导致最小值大于最大值
    if (minMs > maxMs)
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

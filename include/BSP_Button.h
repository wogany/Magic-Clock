#ifndef BSP_BUTTON_H
#define BSP_BUTTON_H

#include <Arduino.h>
#include <stdint.h>

/**
 * @file BSP_Button.h
 * @brief BSP 层按键处理框架（BT1 ~ BT4）
 *
 * 该模块负责按键引脚初始化、去抖、长短按判定与事件产出（回调或事件读取）。
 * 设计原则：BSP 只负责硬件与事件产出，不包含具体业务逻辑。
 *
 * 行为说明要点：
 * - 按键由外部中断捕获，上/下沿在 ISR 层入队，主上下文通过 `processEvents()` 处理并调用回调。
 * - 长按事件在按下保持期间达到阈值后就会被触发（在 `processEvents()` 中检查并产生长按事件），
 *   但按键互锁（interlock）仅在按键松开时释放；这样保证长按在持按期间即可触发业务响应，
 *   且不会在松开时重复触发长按事件。
 * - 回调的触发在主上下文中发生，回调签名为 `void (*)(uint8_t id, Event ev)`。
 */

/* 默认引脚定义（与硬件文档一致） */
#define BSP_BUTTON_PIN_BT1 4
#define BSP_BUTTON_PIN_BT2 5
#define BSP_BUTTON_PIN_BT3 6
#define BSP_BUTTON_PIN_BT4 7

class BSP_Button
{
public:
    /**
     * @brief 按键标识
     */
    enum ButtonId : uint8_t
    {
        BT1 = 0,
        BT2 = 1,
        BT3 = 2,
        BT4 = 3,
        BUTTON_COUNT = 4
    };

    /**
     * @brief 按键事件类型
     */
    enum Event
    {
        EVENT_NONE = 0,
        EVENT_SHORT_PRESS,
        EVENT_LONG_PRESS
    };

    /**
     * @brief 按键事件回调签名
     * @param id [in] 按键 Id
     * @param ev [in] 事件类型
     */
    using ButtonCallback = void (*)(uint8_t id, Event ev);

    /**
     * @brief 使用默认引脚初始化按键模块
     */
    static void begin();

    /**
     * @brief 使用用户提供的引脚数组初始化按键模块
     * @param pins [in] 长度为 BUTTON_COUNT 的引脚数组
     */
    static void begin(const uint8_t pins[BUTTON_COUNT]);

    /**
     * @brief 处理并触发已产生的按键事件（调用回调或供外部轮询）
     *
     * 说明：模块采用中断驱动捕获按键上/下事件，ISR 中仅将事件入队。
     * 本函数负责从事件队列中取出事件并调用已注册的回调，或供上层轮询消费。
     * 建议在主循环或应用任务中定期调用。
     */
    static void processEvents();

    /**
     * @brief 注册按键事件回调（回调在 update() 内被触发）
     * @param cb [in] 回调函数指针，传入 nullptr 可取消
     */
    static void attachCallback(ButtonCallback cb);

    /**
     * @brief 取消回调注册
     */
    static void detachCallback();

    /**
     * @brief 查询按键是否处于按下（稳定）状态
     * @param id [in] 按键 Id
     * @return true 表示按下（低电平有效）
     */
    static bool isPressed(ButtonId id);

    /**
     * @brief 从事件队列中取出一个事件
     * @param outId [out] 按键 Id
     * @param outEv [out] 事件类型
     * @param outTsUs [out] 事件发生时间戳，单位微秒
     * @return 存在事件并已取出返回 true，否则返回 false
     */
    static bool popEvent(ButtonId &outId, Event &outEv, uint64_t &outTsUs);

    /**
     * @brief 设置指定按键的长按阈值（毫秒）
     * @param id [in] 按键 Id
     * @param ms [in] 长按阈值，单位 ms
     */
    static void setLongPressMs(ButtonId id, uint32_t ms);

    /**
     * @brief 设置短按有效时间窗口（毫秒）
     * @param id [in] 按键 Id
     * @param minMs [in] 短按最小时长（含），小于此值不视为短按
     * @param maxMs [in] 短按最大时长（含），大于此值不视为短按
     *
     * 说明：默认短按窗口为 500ms ~ 1000ms。该接口可用于调整不同比例的按键响应。
     */
    static void setShortPressWindowMs(ButtonId id, uint32_t minMs, uint32_t maxMs);

    /**
     * @brief 启用或禁用按键互锁（默认启用）
     * @param enable [in] true 启用互锁，false 禁用互锁
     *
     * 互锁行为：当一枚按键被认定为互锁所有者时（首次按下），其它按键的按下/释放事件将在 ISR 层被忽略，
     * 直到该按键释放并释放互锁。禁用互锁后，按键将独立响应。
        *
        * @note 长按策略：即使长按事件在按下期间已触发，互锁也会在按键松开时才解除；
        *       这保证了在一次按下周期内不会出现多个按键同时取得互锁的竞争情况。
     */
    static void enableInterlock(bool enable);

    /**
     * @brief 查询互锁是否启用
     */
    static bool isInterlockEnabled();

    /**
     * @brief 检查模块是否已初始化
     * @return true 已初始化
     */
    static bool isReady();

    /**
     * @brief 激活或停用按键输入（激活时绑定中断并开始响应）
     * @param active [in] true 激活，false 停用
     *
     * 说明：为保证按键功能仅在系统初始化完成后可用，按键中断的绑定
     * 与事件响应在调用 `setActive(true)` 后才会生效。调用 `setActive(false)`
     * 会解绑中断并停止响应。
     */
    static void setActive(bool active);

    /**
     * @brief 查询按键输入是否已被激活
     */
    static bool isActive();

private:
    BSP_Button() = delete;
};

#endif // BSP_BUTTON_H

/**
 * @file APP_Provision.h
 * @brief APP 层：WiFi 配网模式管理
 *
 * 职责：管理配网流程（启动 AP、DNS 劫持、异步 HTTP 服务）
 * 并负责 STA 连接验证与状态回调。
 */

#ifndef APP_PROVISION_H
#define APP_PROVISION_H

#include <Arduino.h>
#include <functional>

class APP_Provision {
public:
    /**
     * @brief 配网模式状态
     */
    enum class State {
        idle,       ///< 未启动或已退出
        ap_running, ///< AP 运行中，等待用户输入凭据
        connecting, ///< 正在连接 STA（验证中）
        success,    ///< 连接成功，将自动停止 AP
        failed      ///< 连接失败，保持 AP 运行允许重试
    };

    /**
     * @brief 初始化配网模块（在 setup 中调用，仅一次）
     */
    static void begin();

    /**
     * @brief 启动配网模式（进入 AP + Captive Portal + DNS 劫持）
     * @note 此函数非阻塞，返回后配网模式在后台运行
     */
    static void startProvisioning();

    /**
     * @brief 停止配网模式（关闭 AP 与 HTTP 服务）
     */
    static void stopProvisioning();

    /**
     * @brief 获取当前配网状态
     */
    static State getState();

    /**
     * @brief 获取最后一次错误码（用于调试）
     */
    static int32_t getLastError();

    /**
    * @brief 轮询函数，应在 main loop 或定期调用（仅处理 DNS 劫持等轻量逻辑）
     */
    static void loop();

private:
    APP_Provision() = delete;
};

#endif // APP_PROVISION_H

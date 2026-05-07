#ifndef BSP_WIFI_H
#define BSP_WIFI_H

#include <Arduino.h>
#include <WiFi.h>
#include <functional>
#include <time.h>

/**
 * @file BSP_Wifi.h
 * @brief BSP 层 WiFi 与 NTP 框架
 *
 * 该模块提供非阻塞的 WiFi 连接管理、NTP 时间同步接口和简单的异步 HTTP 服务器占位。
 * 设计原则：BSP 只提供硬件与网络基础能力，避免内嵌业务逻辑与完整的 HTTP 实现。
 */

class BSP_Wifi {
public:
    /**
     * @brief 初始化并开始连接 WiFi（非阻塞）
     * @param ssid [in] WiFi 名称
     * @param pass [in] WiFi 密码
     * @note 此函数会在后台创建任务尝试连接，返回后不保证已连接成功。
     */
    static void begin(const char* ssid, const char* pass);

    /**
     * @brief 停止 WiFi 连接并释放资源
     */
    static void end();

    /**
     * @brief 是否已经连接到 WiFi
     */
    static bool isConnected();

    /**
     * @brief 获取当前本地 IP 地址（字符串形式），未连接返回空字符串
     */
    static String getLocalIP();

    /**
     * @brief 配置并启动 NTP 同步
     * @param ntpServer [in] NTP 服务器地址，默认 pool.ntp.org
     * @param gmtOffsetSec [in] 时区偏移（秒）
     * @param daylightOffsetSec [in] 夏令时偏移（秒）
     */
    static void startNTP(const char* ntpServer = "pool.ntp.org", long gmtOffsetSec = 0, int daylightOffsetSec = 0);

    /**
     * @brief 获取当前时间戳（秒），若尚未同步返回 0
     */
    static time_t getTime();

    /**
     * @brief 获取格式化时间字符串（本地时区），未同步返回空字符串
     */
    static String getTimeString();

    /**
     * @brief 启动简单的异步 HTTP 服务器（框架占位，非完整实现）
     * @param port [in] 端口
     * @note 此接口仅提供启动/停止占位；若需要完整 HTTP 功能，请在 APP 层直接使用第三方库（例如 ESPAsyncWebServer）并通过 getLocalIP() 获取地址。
     */
    static bool startAsyncServer(uint16_t port = 80);

    /**
     * @brief 停止异步 HTTP 服务器
     */
    static void stopAsyncServer();

    /**
     * @brief 模块是否已初始化
     */
    static bool isReady();

    /**
     * @brief 检查连接尝试是否已失败（超时）
     * @return true 连接尝试已超时失败
     */
    static bool hasConnectionFailed();

private:
    BSP_Wifi() = delete;
};

#endif // BSP_WIFI_H

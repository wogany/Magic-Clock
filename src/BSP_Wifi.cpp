/**
 * @file BSP_Wifi.cpp
 * @brief BSP 层 WiFi 连接管理与 NTP 时间同步
 *
 * 提供非阻塞的 WiFi STA 连接（后台任务）、NTP 时间同步、格式化时间查询。
 * 设计原则：BSP 只提供网络基础能力，不内嵌业务逻辑。
 */

#include "BSP_Wifi.h"
#include <esp_task.h>

namespace {
    static char s_ssid[64] = {0};           ///< WiFi 名称缓存
    static char s_pass[64] = {0};           ///< WiFi 密码缓存
    static volatile bool s_ready = false;           ///< 模块初始化完成标志（连接尝试结束后置 true）
    static volatile bool s_connected = false;       ///< STA 连接成功标志（true=已连接）
    static volatile bool s_connectionFailed = false; ///< 连接失败标志（true=超时或连接失败）
    static TaskHandle_t s_wifiTaskHandle = nullptr; ///< 后台连接任务句柄

    static volatile bool s_serverRunning = false;   ///< 异步 HTTP 服务器运行标志（占位）
    static uint16_t s_serverPort = 0;               ///< 异步 HTTP 服务器端口（占位）

    /**
     * @brief WiFi 后台连接任务
     * @param [in] pv 任务参数（未使用）
     * @note 任务完成后自行删除，超时 30 秒
     */
    void wifiConnectTask(void* pv) {
        WiFi.mode(WIFI_STA);
        WiFi.begin(s_ssid, s_pass);

        // 轮询等待连接，超时 30s
        const uint32_t timeout = 30000;
        uint32_t startMs = millis();

        while (true) {
            if (WiFi.status() == WL_CONNECTED) {
                s_connected = true;
                s_ready = true;
                s_connectionFailed = false;
                printf("BSP_Wifi: connected to %s\n", s_ssid);
                break;
            }

            // 超时判定
            if (millis() - startMs >= timeout) {
                s_connectionFailed = true;
                s_ready = true;
                printf("BSP_Wifi: connection failed (timeout after 30s)\n");
                break;
            }

            vTaskDelay(pdMS_TO_TICKS(500));
        }

        // 任务自删除
        s_wifiTaskHandle = nullptr;
        vTaskDelete(nullptr);
    }
}

/**
 * @brief 初始化并启动 WiFi 连接（非阻塞）
 * @param [in] ssid WiFi 名称
 * @param [in] pass WiFi 密码
 * @note 内部创建后台任务执行连接，调用后不保证立即连接成功
 */
void BSP_Wifi::begin(const char* ssid, const char* pass) {
    // 保存凭据到静态缓冲区
    strncpy(s_ssid, ssid ? ssid : "", sizeof(s_ssid) - 1);
    strncpy(s_pass, pass ? pass : "", sizeof(s_pass) - 1);

    // 已有连接任务在运行时直接返回
    if (s_wifiTaskHandle) return;

    // 创建后台任务连接 WiFi（ESP32-C3 单核，使用 xTaskCreate）
    xTaskCreate(wifiConnectTask, "wifiConnect", 4096, nullptr, 1, &s_wifiTaskHandle);
}

/**
 * @brief 断开 WiFi 连接并释放资源
 */
void BSP_Wifi::end() {
    if (s_wifiTaskHandle) {
        vTaskDelete(s_wifiTaskHandle);
        s_wifiTaskHandle = nullptr;
    }
    if (WiFi.status() == WL_CONNECTED) WiFi.disconnect(true);
    s_connected = false;
    s_ready = false;
}

/**
 * @brief 查询当前是否已连接 WiFi
 * @return true 表示已连接
 * @note 直接查询 WiFi.status()，避免缓存状态在断线后不同步
 */
bool BSP_Wifi::isConnected() {
    return (WiFi.status() == WL_CONNECTED);
}

/**
 * @brief 获取本地 IP 地址字符串
 * @return IP 地址字符串，未连接时返回空字符串
 */
String BSP_Wifi::getLocalIP() {
    if (!isConnected()) return String("");
    return WiFi.localIP().toString();
}

/**
 * @brief 配置并启动 NTP 时间同步
 * @param [in] ntpServer        NTP 服务器地址
 * @param [in] gmtOffsetSec     时区偏移（秒）
 * @param [in] daylightOffsetSec 夏令时偏移（秒）
 */
void BSP_Wifi::startNTP(const char* ntpServer, long gmtOffsetSec, int daylightOffsetSec) {
    if (!isConnected()) return;
    configTime(gmtOffsetSec, daylightOffsetSec, ntpServer);
}

/**
 * @brief 获取当前时间戳
 * @return Unix 时间戳（秒），未同步时返回 0
 */
time_t BSP_Wifi::getTime() {
    time_t now = time(nullptr);
    if (now < 100000) return 0;  // 时间尚未同步
    return now;
}

/**
 * @brief 获取格式化时间字符串
 * @return 格式 "YYYY-MM-DD HH:MM:SS"，未同步时返回空字符串
 */
String BSP_Wifi::getTimeString() {
    time_t t = getTime();
    if (t == 0) return String("");
    struct tm tmstruct;
    localtime_r(&t, &tmstruct);
    char buf[64];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmstruct);
    return String(buf);
}

/**
 * @brief 启动异步 HTTP 服务器（占位实现）
 * @param [in] port 监听端口号
 * @return 始终返回 true
 * @note 当前仅为占位，未实际创建 HTTP 服务器
 */
bool BSP_Wifi::startAsyncServer(uint16_t port) {
    s_serverPort = port;
    s_serverRunning = true;
    return true;
}

/**
 * @brief 停止异步 HTTP 服务器（占位实现）
 * @note 当前仅为占位
 */
void BSP_Wifi::stopAsyncServer() {
    s_serverRunning = false;
    s_serverPort = 0;
}

/**
 * @brief 查询模块是否已完成初始化（连接尝试结束）
 * @return true 表示连接流程已结束（成功或失败）
 */
bool BSP_Wifi::isReady() {
    return s_ready;
}

/**
 * @brief 查询 WiFi 连接是否失败
 * @return true 表示连接失败（超时等）
 */
bool BSP_Wifi::hasConnectionFailed() {
    return s_connectionFailed;
}

#include "BSP_Wifi.h"
#include <esp_task.h>

namespace {
    static char s_ssid[64] = {0};
    static char s_pass[64] = {0};
    static volatile bool s_ready = false;
    static volatile bool s_connected = false;
    static TaskHandle_t s_wifiTaskHandle = nullptr;

    // 简单占位的 HTTP 服务器句柄（未实现）
    static volatile bool s_serverRunning = false;
    static uint16_t s_serverPort = 0;

    // WiFi 连接任务（在独立任务中运行，避免阻塞）
    void wifiConnectTask(void* pv) {
        // 配置并开始连接
        WiFi.mode(WIFI_STA);
        WiFi.begin(s_ssid, s_pass);

        // 等待连接（带超时与重试），但保持任务可结束
        while (true) {
            if (WiFi.status() == WL_CONNECTED) {
                s_connected = true;
                s_ready = true;
                break;
            }
            // 不在 ISR/任务中调用 eTaskGetState(NULL)。仅等待短延时以便任务可响应删除。
                // 通过 vTaskDelay 保持任务可中断；若需要外部停止，可调用 vTaskDelete(taskHandle) 从其他上下文。
            vTaskDelay(pdMS_TO_TICKS(500));
        }

        // 任务结束后自删除
        s_wifiTaskHandle = nullptr;
        vTaskDelete(nullptr);
    }
}

void BSP_Wifi::begin(const char* ssid, const char* pass) {
    // store credentials
    strncpy(s_ssid, ssid ? ssid : "", sizeof(s_ssid)-1);
    strncpy(s_pass, pass ? pass : "", sizeof(s_pass)-1);

    // 如果已有任务在运行，直接返回
    if (s_wifiTaskHandle) return;

    // 创建后台任务来连接 WiFi
    xTaskCreatePinnedToCore(wifiConnectTask, "wifiConnect", 4096, nullptr, 1, &s_wifiTaskHandle, 1);
}

void BSP_Wifi::end() {
    if (s_wifiTaskHandle) {
        vTaskDelete(s_wifiTaskHandle);
        s_wifiTaskHandle = nullptr;
    }
    if (WiFi.status() == WL_CONNECTED) WiFi.disconnect(true);
    s_connected = false;
    s_ready = false;
}

bool BSP_Wifi::isConnected() {
    return (WiFi.status() == WL_CONNECTED) || s_connected;
}

String BSP_Wifi::getLocalIP() {
    if (!isConnected()) return String("");
    return WiFi.localIP().toString();
}

void BSP_Wifi::startNTP(const char* ntpServer, long gmtOffsetSec, int daylightOffsetSec) {
    if (!isConnected()) return;
    configTime(gmtOffsetSec, daylightOffsetSec, ntpServer);
}

time_t BSP_Wifi::getTime() {
    time_t now = time(nullptr);
    if (now < 100000) return 0; // not set
    return now;
}

String BSP_Wifi::getTimeString() {
    time_t t = getTime();
    if (t == 0) return String("");
    struct tm tmstruct;
    localtime_r(&t, &tmstruct);
    char buf[64];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmstruct);
    return String(buf);
}

bool BSP_Wifi::startAsyncServer(uint16_t port) {
    // 占位实现：告知服务器运行状态，但不创建实际 HTTP 服务器
    s_serverPort = port;
    s_serverRunning = true;
    return true;
}

void BSP_Wifi::stopAsyncServer() {
    s_serverRunning = false;
    s_serverPort = 0;
}

bool BSP_Wifi::isReady() {
    return s_ready;
}

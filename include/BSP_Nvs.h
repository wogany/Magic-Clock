#ifndef BSP_NVS_H
#define BSP_NVS_H

#include <Arduino.h>

class Preferences;

/**
 * @file BSP_Nvs.h
 * @brief BSP 层 NVS（Preferences）轻量化封装
 *
 * 该模块负责初始化/释放 Preferences，并可返回内部 Preferences 指针供 APP 使用。
 * 设计原则：不重复包装 Preferences 的 API，避免维护成本。
 */
class BSP_Nvs {
public:
    /**
     * @brief 初始化 NVS（Preferences）
     * @param ns [in] 命名空间（namespace），默认 "magic_clock"
     */
    static void begin(const char* ns = "magic_clock");

    /**
     * @brief 结束并释放 NVS（Preferences）
     */
    static void end();

    /**
     * @brief 获取内部 Preferences 实例指针
     * @return 指向 Preferences 的指针；未初始化时返回 nullptr
     */
    static Preferences* getPreferences();

    /**
     * @brief 当前是否已初始化
     * @return true 已初始化
     */
    static bool isReady();

private:
    BSP_Nvs() = delete;
};

#endif // BSP_NVS_H

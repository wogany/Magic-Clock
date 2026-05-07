/**
 * @file BSP_Nvs.cpp
 * @brief BSP 层 NVS（Non-Volatile Storage）薄封装
 *
 * 管理 Preferences 实例的初始化与释放，向上层暴露原始 Preferences 指针。
 * 设计原则：不重复包装 Preferences API，避免维护成本。
 */

#include "BSP_Nvs.h"
#include <Preferences.h>

namespace {
    Preferences s_preferences;   ///< Preferences 实例
    bool s_ready = false;        ///< 模块初始化完成标志（true=已初始化）
    String s_namespace = "";     ///< 当前命名空间名称
}

/**
 * @brief 初始化 NVS（Preferences），以可写模式打开指定命名空间
 * @param [in] ns 命名空间名称，nullptr 时使用默认 "magic_clock"
 * @note 重复调用会先释放旧实例再重新初始化
 */
void BSP_Nvs::begin(const char* ns) {
    // 已初始化时先释放旧实例
    if (s_ready) {
        s_preferences.end();
        s_ready = false;
    }

    // 以可写模式打开命名空间
    s_preferences.begin(ns ? ns : "magic_clock", false);
    s_namespace = (ns ? String(ns) : String("magic_clock"));
    s_ready = true;
}

/**
 * @brief 释放 NVS（Preferences）资源
 */
void BSP_Nvs::end() {
    if (!s_ready) return;
    s_preferences.end();
    s_ready = false;
    s_namespace = "";
}

/**
 * @brief 获取内部 Preferences 实例指针
 * @return Preferences 指针，未初始化时返回 nullptr
 */
Preferences* BSP_Nvs::getPreferences() {
    return s_ready ? &s_preferences : nullptr;
}

/**
 * @brief 查询模块是否已初始化
 * @return true 表示已初始化
 */
bool BSP_Nvs::isReady() {
    return s_ready;
}


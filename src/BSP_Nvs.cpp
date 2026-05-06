#include "BSP_Nvs.h"
#include <Preferences.h>

// 匿名命名空间，保存模块内部状态
namespace {
    Preferences s_preferences;    // Preferences 实例
    bool s_ready = false;         // 是否已初始化
    String s_namespace = "";     // 当前命名空间（调试/日志用途）
}

void BSP_Nvs::begin(const char* ns) {
    // 如果已经初始化，先释放旧的实例
    if (s_ready) {
        s_preferences.end();
        s_ready = false;
    }

    // 使用可写模式打开命名空间
    s_preferences.begin(ns ? ns : "magic_clock", false);
    s_namespace = (ns ? String(ns) : String("magic_clock"));
    s_ready = true;
}

void BSP_Nvs::end() {
    if (!s_ready) {
        return;
    }
    s_preferences.end();
    s_ready = false;
    s_namespace = "";
}

Preferences* BSP_Nvs::getPreferences() {
    return s_ready ? &s_preferences : nullptr;
}

bool BSP_Nvs::isReady() {
    return s_ready;
}


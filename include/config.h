/**
 * @file config.h
 * @brief Magic-Clock 全局配置常量：显示像素、呼吸灯参数、亮度档位
 */
#ifndef MAGIC_CLOCK_CONFIG_H
#define MAGIC_CLOCK_CONFIG_H

// 显示配置
#define DISPLAY_GROUPS 6               ///< 数字分组数（6 组，即 时:分:秒 各两位）
#define PIXELS_PER_DIGIT 15            ///< 每位数字的像素数
#define DISPLAY_TOTAL_PIXELS (DISPLAY_GROUPS * PIXELS_PER_DIGIT) ///< 总像素数

// 呼吸灯参数
#define BREATH_STEP_MS      20    ///< 呼吸灯步进间隔（ms）
#define BREATH_TOTAL_STEPS  300   ///< 呼吸灯一个完整周期步数（上升 150 + 下降 150）
#define BREATH_PERIOD_MS    (BREATH_STEP_MS * BREATH_TOTAL_STEPS)  ///< 呼吸灯周期（ms）

// 亮度档位配置（5 档：50~250）
#define DEFAULT_BRIGHTNESS_LEVELS  {50, 100, 150, 200, 250} ///< 亮度档位数组
#define BRIGHTNESS_COUNT           5                      ///< 亮度档位数量

#endif // MAGIC_CLOCK_CONFIG_H

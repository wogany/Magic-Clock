#include "APP_Display.h"
#include "BSP_Ws2812b.h"

namespace {
    // 每个数字使用 15 个灯珠，按文档中的映射表定义 0-9 的字模（1=点亮, 0=熄灭）
    const uint8_t DIGIT_MAP[10][15] = {
        // 0
        {1,1,1,1,0,1,1,0,1,1,0,1,1,1,1},
        // 1
        {1,1,1,0,1,0,0,1,0,0,1,1,0,1,0},
        // 2
        {1,1,1,0,0,1,1,1,1,1,0,0,1,1,1},
        // 3
        {1,1,1,1,0,0,1,1,1,1,0,0,1,1,1},
        // 4
        {0,0,1,1,0,0,1,1,1,1,0,1,1,0,1},
        // 5
        {1,1,1,1,0,0,1,1,1,0,0,1,1,1,1},
        // 6
        {1,1,1,1,0,1,1,1,1,0,0,1,1,1,1},
        // 7
        {0,0,1,1,0,0,0,0,1,1,0,0,1,1,1},
        // 8
        {1,1,1,1,0,1,1,1,1,1,0,1,1,1,1},
        // 9
        {1,1,1,1,0,0,1,1,1,1,0,1,1,1,1}
    };

    bool s_started = false;
}

// 亮度指示的颜色与配色方案（显示业务）
struct Palette { uint8_t hr,hg,hb; uint8_t mr,mg,mb; uint8_t sr,sg,sb; };
static const Palette PALETTES[] = {
    {45,108,223, 70,195,219, 243,241,105},
    {249,237,105, 240,138,93, 184,59,94},
    {111,231,221, 52,144,222, 102,57,166}
};
static const uint8_t PALETTE_COUNT = sizeof(PALETTES)/sizeof(PALETTES[0]);

static const uint8_t BRIGHT_COLORS[][3] = {
    {0xE0, 0xF7, 0xFA},
    {0x80, 0xDE, 0xEA},
    {0x26, 0xC6, 0xDA},
    {0x00, 0x97, 0xA7},
    {0x00, 0x60, 0x64}
};
static const uint8_t BRIGHTNESS_COUNT = sizeof(BRIGHT_COLORS)/sizeof(BRIGHT_COLORS[0]);

// 每组行索引（用于亮度指示）
static const uint8_t ROW_INDICES[5][3] = {
    {0,1,2},
    {3,4,5},
    {6,7,8},
    {9,10,11},
    {12,13,14}
};

// 上一帧缓存（差分刷新）和亮度缓存
static uint32_t* s_prevPixels = nullptr;
static uint16_t s_prevPixelCount = 0;
static uint8_t s_prevBrightness = 0;

static void ensurePrevBuffer(Adafruit_NeoPixel* strip) {
    if (!strip) return;
    uint16_t total = strip->numPixels();
    if (s_prevPixels == nullptr || s_prevPixelCount != total) {
        if (s_prevPixels) delete[] s_prevPixels;
        s_prevPixels = new uint32_t[total];
        s_prevPixelCount = total;
        for (uint16_t i = 0; i < total; ++i) s_prevPixels[i] = strip->getPixelColor(i);
    }
}

// 渲染整帧实现：负责写像素、差分比较并在必要时调用一次 show()
void APP_Display::render(const DisplayState& state) {
    if (!s_started) return;
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) return;
    ensurePrevBuffer(strip);

    uint16_t total = strip->numPixels();

    // 填写像素缓冲
    if (!state.powerOn) {
        // 关机：清除全部 6 组
        for (uint8_t g = 0; g < 6; ++g) APP_Display::clear(g * 15);
    } else if (state.brightnessMode) {
        uint8_t bi = state.brightnessIndex % BRIGHTNESS_COUNT;
        uint32_t uiColor = BSP_Ws2812b::colorCorrected(BRIGHT_COLORS[bi][0], BRIGHT_COLORS[bi][1], BRIGHT_COLORS[bi][2]);
        // 先全清
        for (uint16_t i = 0; i < total; ++i) strip->setPixelColor(i, 0);
        // 每组点亮对应行的 3 个像素
        for (uint8_t grp = 0; grp < 6; ++grp) {
            uint16_t base = grp * 15;
            for (uint8_t c = 0; c < 3; ++c) {
                uint8_t idx = ROW_INDICES[bi][c];
                strip->setPixelColor(base + idx, uiColor);
            }
        }
    } else {
        // 显示时分秒
        Palette p = PALETTES[state.paletteIndex % PALETTE_COUNT];
        uint32_t colorHour = BSP_Ws2812b::colorCorrected(p.hr, p.hg, p.hb);
        uint32_t colorMin = BSP_Ws2812b::colorCorrected(p.mr, p.mg, p.mb);
        uint32_t colorSec = BSP_Ws2812b::colorCorrected(p.sr, p.sg, p.sb);

        APP_Display::displayDigit((state.hour / 10) % 10, 0 * 15, colorHour);
        APP_Display::displayDigit(state.hour % 10, 1 * 15, colorHour);
        APP_Display::displayDigit((state.minute / 10) % 10, 2 * 15, colorMin);
        APP_Display::displayDigit(state.minute % 10, 3 * 15, colorMin);
        APP_Display::displayDigit((state.second / 10) % 10, 4 * 15, colorSec);
        APP_Display::displayDigit(state.second % 10, 5 * 15, colorSec);
    }

    // 差分比较并决定是否刷新
    bool changed = false;
    for (uint16_t i = 0; i < total; ++i) {
        uint32_t cur = strip->getPixelColor(i);
        if (s_prevPixels == nullptr || cur != s_prevPixels[i]) {
            changed = true;
            if (s_prevPixels) s_prevPixels[i] = cur;
        }
    }
    if (state.targetBrightness != s_prevBrightness) {
        strip->setBrightness(state.targetBrightness);
        s_prevBrightness = state.targetBrightness;
        changed = true;
    }
    if (changed) strip->show();
}

uint8_t APP_Display::getPaletteCount() {
    return PALETTE_COUNT;
}

void APP_Display::begin() {
    // APP 层仅做初始化标记；实际像素由 BSP_Ws2812b 管理。
    s_started = true;
}

void APP_Display::displayDigit(uint8_t digit, uint16_t baseIndex, uint32_t color) {
    if (!s_started) return;
    if (digit > 9) return;
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) return;

    // 对 15 个像素进行设置
    for (uint16_t i = 0; i < 15; ++i) {
        uint16_t idx = baseIndex + i;
        if (DIGIT_MAP[digit][i]) {
            strip->setPixelColor(idx, color);
        } else {
            strip->setPixelColor(idx, 0);
        }
    }
}

void APP_Display::clear(uint16_t baseIndex) {
    Adafruit_NeoPixel* strip = BSP_Ws2812b::getStrip();
    if (!strip) return;
    for (uint16_t i = 0; i < 15; ++i) strip->setPixelColor(baseIndex + i, 0);
}

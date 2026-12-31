#include <string.h>
#include "oled.h"
#include "bsp_i2c.h"

#define OLED_WIDTH      128u
#define OLED_PAGE_COUNT 8u
#define OLED_PAGE_BYTES (OLED_WIDTH + 1u)
#define STATUS_PAGES    5u  /* 第 0~39 行含分隔线，成绩从第 40 行所在页开始 */

typedef enum
{
    SEND_INIT,
    SEND_PAGE_ADDRESS,
    SEND_PAGE_DATA,
    TURN_ON_DISPLAY,
    TURN_OFF_DISPLAY,
    DISPLAY_ASLEEP,
    FRAME_COMPLETE,
    RETRY
} DisplayPhase;

static DisplayPhase phase = RETRY;
static uint8_t address7 = 0x3C;
static uint8_t current_page;
static uint8_t pages_to_send;
static uint8_t first_frame;
static uint8_t page_address[4];

/* 每页的第一个字节是 I2C 控制字，后面 128 字节为像素数据。 */
static uint8_t frame[OLED_PAGE_COUNT][OLED_PAGE_BYTES];

/*
 * 只选用 SSD1306 和 SSD1315 的共同命令。第一帧写好后才打开显示，
 * 这样上电时不会短暂显示屏幕 RAM 中的旧像素。
 */
static const uint8_t init_commands[] = {
    0x00,             /* I2C 控制字，接下来是命令。 */
    0xAE,             /* 关闭显示。 */
    0xD5, 0x80,       /* 时钟分频与振荡频率。 */
    0xA8, 0x3F,       /* 64 行复用。 */
    0xD3, 0x00, 0x40, /* 零偏移，从第 0 行开始。 */
    0x8D, 0x14,       /* 启用两款芯片共用的内部电荷泵设置。 */
    0x20, 0x02,       /* 页寻址。 */
    0xA1, 0xC8,       /* 段映射和 COM 扫描方向，匹配常见模块朝向。 */
    0xDA, 0x12,       /* 128x64 面板的 COM 配置。 */
    0x81, 0x60,       /* 适中的对比度，便于目视验证。 */
    0xD9, 0xF1,       /* 内部电荷泵供电时的预充电周期。 */
    0xDB, 0x20,       /* VCOMH 电平。 */
    0xA4, 0xA6, 0x2E  /* 跟随 RAM 数据、正常显示、关闭滚动。 */
};
static const uint8_t display_on[] = {0x00, 0xAF};
/* 先熄屏，再关闭内部电荷泵。唤醒时用 init_commands 重新启用。 */
static const uint8_t display_off[] = {0x00, 0xAE, 0x8D, 0x10};

typedef struct
{
    char name;
    uint8_t columns[5];
} Glyph;

/* 5x7 字形，低位在上。 */
static const Glyph glyphs[] = {
    {'A', {0x7E,0x11,0x11,0x11,0x7E}},
    {'B', {0x7F,0x49,0x49,0x49,0x36}},
    {'C', {0x3E,0x41,0x41,0x41,0x22}},
    {'D', {0x7F,0x41,0x41,0x22,0x1C}},
    {'E', {0x7F,0x49,0x49,0x49,0x41}},
    {'G', {0x3E,0x41,0x49,0x49,0x7A}},
    {'H', {0x7F,0x08,0x08,0x08,0x7F}},
    {'I', {0x00,0x41,0x7F,0x41,0x00}},
    {'K', {0x7F,0x08,0x14,0x22,0x41}},
    {'L', {0x7F,0x40,0x40,0x40,0x40}},
    {'M', {0x7F,0x02,0x0C,0x02,0x7F}},
    {'N', {0x7F,0x04,0x08,0x10,0x7F}},
    {'O', {0x3E,0x41,0x41,0x41,0x3E}},
    {'P', {0x7F,0x09,0x09,0x09,0x06}},
    {'R', {0x7F,0x09,0x19,0x29,0x46}},
    {'S', {0x46,0x49,0x49,0x49,0x31}},
    {'T', {0x01,0x01,0x7F,0x01,0x01}},
    {'U', {0x3F,0x40,0x40,0x40,0x3F}},
    {'W', {0x7F,0x20,0x18,0x20,0x7F}},
    {'Y', {0x07,0x08,0x70,0x08,0x07}},
    {'0', {0x3E,0x51,0x49,0x45,0x3E}},
    {'1', {0x00,0x42,0x7F,0x40,0x00}},
    {'2', {0x42,0x61,0x51,0x49,0x46}},
    {'3', {0x21,0x41,0x45,0x4B,0x31}},
    {'4', {0x18,0x14,0x12,0x7F,0x10}},
    {'5', {0x27,0x45,0x45,0x45,0x39}},
    {'6', {0x3C,0x4A,0x49,0x49,0x30}},
    {'7', {0x01,0x71,0x09,0x05,0x03}},
    {'8', {0x36,0x49,0x49,0x49,0x36}},
    {'9', {0x06,0x49,0x49,0x29,0x1E}},
    {'F', {0x7F,0x09,0x09,0x09,0x01}},
    {'-', {0x08,0x08,0x08,0x08,0x08}}
};

static void FillRect(unsigned x, unsigned y, unsigned w, unsigned h)
{
    for (unsigned row = y; row < y + h; ++row)
    {
        uint8_t mask = (uint8_t)(1u << (row % 8u));

        for (unsigned col = x; col < x + w; ++col)
        {
            frame[row / 8u][col + 1u] |= mask;
        }
    }
}

static void DrawText(unsigned x, unsigned y, const char *text, unsigned scale)
{
    for (; *text && x + 5u * scale <= OLED_WIDTH; ++text, x += 6u * scale)
    {
        for (unsigned i = 0; i < sizeof(glyphs) / sizeof(glyphs[0]); ++i)
        {
            if (glyphs[i].name != *text)
            {
                continue;
            }
            for (unsigned col = 0; col < 5u; ++col)
            {
                for (unsigned row = 0; row < 7u; ++row)
                {
                    if ((glyphs[i].columns[col] & (1u << row)) != 0u)
                    {
                        FillRect(x + col * scale, y + row * scale, scale, scale);
                    }
                }
            }
            break;
        }
    }
}


static void Center(unsigned y, const char *text, unsigned scale)
{
    unsigned width = (6u * strlen(text) - 1u) * scale;
    DrawText((OLED_WIDTH - width) / 2u, y, text, scale);
}

/* 最多 10 位数字加 " MS" 和结尾的零。 */
static const char *TimeText(char buf[14], uint32_t ms)
{
    if (ms == NO_SCORE) return "--- MS";
    char *p = buf + 10;
    strcpy(p, " MS");
    do {
        *--p = (char)('0' + ms % 10u);
        ms /= 10u;
    } while (ms);
    return p;
}

static void DrawFrame(const GameView *view)
{
    char buf[14];
    memset(frame, 0, pages_to_send * sizeof(frame[0]));
    for (unsigned page = 0; page < pages_to_send; ++page)
        frame[page][0] = 0x40;

    switch (view->phase) {
    case GAME_SLEEP:
        return;
    case IDLE:
        Center(3, "REACTION", 2);
        Center(25, "PC0 TO START", 1);
        break;
    case COUNT_3:
    case COUNT_2:
    case COUNT_1: {
        char digit[] = "3";
        digit[0] -= view->phase - COUNT_3;
        Center(1, digit, 5);
        break;
    }
    case WAIT_LIGHT:
        Center(3, "WAIT", 2);
        Center(25, "WATCH THE LEDS", 1);
        break;
    case GO:
        Center(1, "GO", 5);
        break;
    case WIN: {
        const char *time = TimeText(buf, view->reaction_ms);
        Center(1, view->player == 0 ? "P1 WINS" : "P2 WINS", 2);
        Center(21, time, strlen(time) <= 10u ? 2 : 1);
        break;
    }
    case FALSE_START:
        Center(2, view->player == 0 ? "P1 EARLY" : "P2 EARLY", 2);
        Center(25, "FALSE START", 1);
        break;
    }

    FillRect(1, 39, 126, 1);
    if (pages_to_send == STATUS_PAGES) return;

    for (unsigned i = 0; i < 2; ++i) {
        unsigned y = 44u + i * 11u;
        const char *time = TimeText(buf, view->best_ms[i]);
        DrawText(1, y, i == 0 ? "P1 BEST" : "P2 BEST", 1);
        DrawText(127u - 6u * strlen(time), y, time, 1);
    }
}

static void StartPage(uint32_t now)
{
    page_address[0] = 0x00;
    page_address[1] = (uint8_t)(0xB0 | current_page);
    page_address[2] = 0x00;
    page_address[3] = 0x10;
    BSP_I2C2_StartWrite(address7, page_address, sizeof(page_address), now);
    phase = SEND_PAGE_ADDRESS;
}

bool OLED_Busy(void)
{
    return phase != FRAME_COMPLETE && phase != RETRY && phase != DISPLAY_ASLEEP;
}

bool OLED_SleepReady(void)
{
    return phase == DISPLAY_ASLEEP;
}

/* 发送期间不改帧缓冲。一次调用只推进一步，超时或无应答时换地址重试。 */
void OLED_Poll(const GameView *view, uint32_t now)
{
    static GameView drawn;
    static uint32_t retry_at = 100;
    static unsigned off_attempts;
    if (phase == DISPLAY_ASLEEP) {
        if (view->phase == GAME_SLEEP) return;
        /* 唤醒后完整刷新，再开屏，避免短暂出现休眠前的画面。 */
        retry_at = now;
        phase = RETRY;
    }
    if (phase == RETRY || phase == FRAME_COMPLETE) {
        if (view->phase == GAME_SLEEP) {
            off_attempts = 1;
            BSP_I2C2_StartWrite(address7, display_off, sizeof(display_off), now);
            phase = TURN_OFF_DISPLAY;
            return;
        }
        if (phase == RETRY && (int32_t)(now - retry_at) < 0) return;
        /* 初始化、唤醒、断线重连或纪录变化时，完整刷新 8 页。 */
        bool scores_changed = drawn.best_ms[0] != view->best_ms[0] ||
                              drawn.best_ms[1] != view->best_ms[1];
        bool full_frame = phase == RETRY || scores_changed;
        if (!full_frame && drawn.phase == view->phase &&
            drawn.player == view->player && drawn.reaction_ms == view->reaction_ms)
            return;

        pages_to_send = full_frame ? OLED_PAGE_COUNT : STATUS_PAGES;
        DrawFrame(view);
        drawn = *view;
        current_page = 0;
        if (phase == RETRY) {
            first_frame = 1;
            BSP_I2C2_StartWrite(address7, init_commands, sizeof(init_commands), now);
            phase = SEND_INIT;
        } else {
            StartPage(now);
        }
        return;
    }

    BSP_I2C_Result result = BSP_I2C2_Poll(now);
    if (result == BSP_I2C_PENDING) return;
    if (phase == TURN_OFF_DISPLAY) {
        /* 总线故障时也能休眠，两个常用地址各尝试一次。 */
        if (result != BSP_I2C_OK && off_attempts < 2u) {
            ++off_attempts;
            address7 = address7 == 0x3C ? 0x3D : 0x3C;
            BSP_I2C2_StartWrite(address7, display_off, sizeof(display_off), now);
        } else {
            phase = DISPLAY_ASLEEP;
        }
        return;
    }
    if (result != BSP_I2C_OK) {
        address7 = address7 == 0x3C ? 0x3D : 0x3C;
        retry_at = now + (address7 == 0x3D ? 10u : 500u);
        phase = RETRY;
        return;
    }

    switch (phase) {
    case SEND_INIT:
        StartPage(now);
        break;
    case SEND_PAGE_ADDRESS:
        BSP_I2C2_StartWrite(address7, frame[current_page], OLED_PAGE_BYTES, now);
        phase = SEND_PAGE_DATA;
        break;
    case SEND_PAGE_DATA:
        if (++current_page < pages_to_send) {
            StartPage(now);
        } else if (first_frame) {
            first_frame = 0;
            BSP_I2C2_StartWrite(address7, display_on, sizeof(display_on), now);
            phase = TURN_ON_DISPLAY;
        } else {
            phase = FRAME_COMPLETE;
        }
        break;
    case TURN_ON_DISPLAY:
        phase = FRAME_COMPLETE;
        break;
    default:
        break;
    }
}

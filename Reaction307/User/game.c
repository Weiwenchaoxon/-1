#include "game.h"
#include <stdbool.h>

#define START_STABLE_MS  15u
#define PRESS_STABLE_MS  12u
#define RELEASE_MS        5u
#define MAX_BOUNCE_MS    40u
#define WAIT_MIN_MS    1000u
#define WAIT_MAX_MS    4000u
#define SLEEP_AFTER_MS (5u * 60u * 1000u)  /* 三键全部松开后开始计时 */

/* 按键外部中断与 TIM6 同抢占优先级，以下状态由它们串行更新。 */
typedef struct {
    bool pending;
    uint8_t low, high;
    uint32_t edge_ms;
} Press;

static GameView game = { IDLE, 0, 0, { NO_SCORE, NO_SCORE } };
static Press press[2];
static unsigned first;
static uint32_t round_ms, go_ms, wait_ms;

static bool StartPressed(bool down)
{
    static bool stable;
    static unsigned count;
    if (down == stable) {
        count = 0;
    } else if (++count >= START_STABLE_MS) {
        stable = down;
        count = 0;
        return down;   /* 松开也要消抖，长按只开一局 */
    }
    return false;
}

static uint32_t RandomWait(uint32_t now)
{
    /* 混入每次按开始键的时刻，避免每次复位都按同一序列出题。 */
    static uint32_t seed = 0x30713579u;
    seed ^= now;
    seed = seed * 1664525u + 1013904223u;
    return WAIT_MIN_MS + seed % (WAIT_MAX_MS - WAIT_MIN_MS + 1u);
}

static bool Playing(void)
{
    return game.phase >= COUNT_3 && game.phase <= GO;
}

/* 每次调用对应一个 TIM6 节拍。返回 true 表示这一拍不处理比赛按键。 */
static bool SleepTick(uint8_t keys)
{
    static uint32_t idle_ms;
    static uint8_t wake_ms[3];
    static bool wait_release;

    if (game.phase == GAME_SLEEP) {
        /* 各键单独消抖，其他键的跳变不影响已按住的键。 */
        for (unsigned i = 0; i < 3; ++i) {
            if (!(keys & (1u << i))) {
                wake_ms[i] = 0;
            } else if (++wake_ms[i] >= PRESS_STABLE_MS) {
                game.phase = IDLE;
                idle_ms = 0;
                wait_release = true;
                break;
            }
        }
        return true;
    }

    idle_ms = keys ? 0 : idle_ms + 1u;
    if (wait_release) {
        /* 唤醒键只用来唤醒。全部松开并消抖后才允许新一局。 */
        if (idle_ms >= START_STABLE_MS) wait_release = false;
        return true;
    }
    if (idle_ms < SLEEP_AFTER_MS) return false;

    /* 即使一直无人抢答也会休眠。取消本局，保留双方的最佳成绩。 */
    game.phase = GAME_SLEEP;
    game.reaction_ms = 0;
    for (unsigned i = 0; i < 3; ++i) wake_ms[i] = 0;
    return true;
}

void Game_Edge(unsigned player, uint32_t now)
{
    if (!Playing() || press[player].pending) return;
    if (!press[1u - player].pending) first = player;
    press[player] = (Press){ true, 0, 0, now };
}

/* 每路独立确认。短暂弹起不改初始时间，稳定松开就丢弃毛刺。 */
static void Debounce(unsigned i, bool down, uint32_t now)
{
    Press *p = &press[i];
    if (!p->pending || p->low == PRESS_STABLE_MS) return;
    if (down) {
        p->high = 0;
        ++p->low;
    } else {
        p->low = 0;
        ++p->high;
    }
    /* 超时也只在松开时放弃。若此刻已按稳，丢弃后将等不到新下降沿。 */
    if (!down && (p->high >= RELEASE_MS || now - p->edge_ms >= MAX_BOUNCE_MS)) {
        p->pending = false;
        if (first == i) first = 1u - i;
    }
}

static void Finish(unsigned i)
{
    game.player = (uint8_t)i;
    if (game.phase != GO) {
        game.phase = FALSE_START;
        return;
    }
    game.phase = WIN;
    game.reaction_ms = press[i].edge_ms - go_ms;
    if (game.reaction_ms < game.best_ms[i]) game.best_ms[i] = game.reaction_ms;
}

const GameView *Game_Tick(uint32_t now, uint8_t keys)
{
    if (SleepTick(keys)) return &game;
    bool start = StartPressed((keys & 1u) != 0);
    if (!Playing()) {
        if (!start) return &game;
        game.phase = COUNT_3;
        game.reaction_ms = 0;
        round_ms = now;
        wait_ms = RandomWait(now);
        press[0] = press[1] = (Press){0};
    }

    uint32_t elapsed = now - round_ms;
    for (unsigned i = 0; i < 2; ++i) {
        bool down = (keys & (2u << i)) != 0;
        /* 开局已按住、或发令边界仍按住时，不能漏掉抢跑。 */
        if (down && (elapsed == 0 ||
                     (game.phase == WAIT_LIGHT && elapsed >= 3000u + wait_ms)))
            Game_Edge(i, now);
        Debounce(i, down, now);
    }

    /* 先按的人可能弹跳更久，不能让后来者凭更早完成消抖获胜。 */
    if (press[first].pending && press[first].low == PRESS_STABLE_MS) {
        Finish(first);
    } else if (game.phase != GO) {
        if (elapsed < 1000u)      game.phase = COUNT_3;
        else if (elapsed < 2000u) game.phase = COUNT_2;
        else if (elapsed < 3000u) game.phase = COUNT_1;
        else                      game.phase = WAIT_LIGHT;

        /* 亮灯前的可疑按键须先确认或排除，防止跨界抢跑算成胜利。 */
        if (elapsed >= 3000u + wait_ms && !press[0].pending && !press[1].pending) {
            go_ms = now;
            game.phase = GO;
        }
    }
    return &game;
}

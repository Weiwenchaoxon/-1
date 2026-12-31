#ifndef REACTION_GAME_H
#define REACTION_GAME_H

#include <stdint.h>

#define NO_SCORE UINT32_MAX

typedef enum {
    IDLE, COUNT_3, COUNT_2, COUNT_1, WAIT_LIGHT, GO, WIN, FALSE_START, GAME_SLEEP
} Phase;

typedef struct {
    Phase phase;
    uint8_t player;         /* 0 代表 P1，1 代表 P2 */
    uint32_t reaction_ms;
    uint32_t best_ms[2];
} GameView;

/* EXTI 送入下降沿，TIM6 每毫秒送一次按下为 1 的 PC0~2 位图。 */
void Game_Edge(unsigned player, uint32_t now);
const GameView *Game_Tick(uint32_t now, uint8_t keys);

#endif

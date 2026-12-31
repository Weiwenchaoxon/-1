#ifndef REACTION_OLED_H
#define REACTION_OLED_H

#include "game.h"
#include <stdbool.h>

void OLED_Poll(const GameView *view, uint32_t now);
bool OLED_Busy(void);        /* I²C 事务尚未结束，需要继续轮询 */
bool OLED_SleepReady(void);

#endif

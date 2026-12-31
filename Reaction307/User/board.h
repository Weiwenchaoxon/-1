#ifndef REACTION_BOARD_H
#define REACTION_BOARD_H

#include "game.h"

void Board_Init(void);
void Board_Tick(void);
void Board_KeyEdge(unsigned key);
void Board_WaitForKey(void);
uint32_t Board_Millis(void);
GameView Board_Snapshot(void);

#endif

#include "ch32v30x.h"
#include "board.h"
#include "oled.h"

int main(void)
{
    SystemCoreClockUpdate();
    Board_Init();

    GameView view = Board_Snapshot();
    for (;;) {
        OLED_Poll(&view, Board_Millis());
        /* 一帧传完之前沿用同一份快照，及时给 I²C 发送下一个字节。 */
        if (OLED_Busy()) continue;

        if (view.phase == GAME_SLEEP && OLED_SleepReady()) {
            Board_WaitForKey();  /* 五分钟休眠，允许 TIM6 停表。 */
        } else {
            __WFI();             /* 平时只等下一次中断，TIM6 继续计时。 */
        }
        view = Board_Snapshot();
    }
}

#include "ch32v30x.h"
#include "board.h"
#include "bsp_i2c.h"
#include <stdbool.h>

#define LEDS (GPIO_Pin_0 | GPIO_Pin_1)
#define KEYS (GPIO_Pin_0 | GPIO_Pin_1 | GPIO_Pin_2)
#define PWM_PERIOD 500u  /* 1 MHz / 500 = 2 kHz */

static volatile uint32_t millis;
static volatile GameView screen = { IDLE, 0, 0, { NO_SCORE, NO_SCORE } };
static unsigned beep_left;
static volatile bool sleep_ready;

static void InitPins(void)
{
    GPIO_InitTypeDef pin = {0};
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO | RCC_APB2Periph_GPIOA |
                           RCC_APB2Periph_GPIOB | RCC_APB2Periph_GPIOC, ENABLE);

    pin.GPIO_Pin = KEYS;
    pin.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(GPIOC, &pin);

    GPIO_ResetBits(GPIOA, LEDS);
    pin.GPIO_Pin = LEDS;
    pin.GPIO_Mode = GPIO_Mode_Out_PP;
    pin.GPIO_Speed = GPIO_Speed_2MHz;
    GPIO_Init(GPIOA, &pin);
}

static void EnableIRQ(uint8_t channel, uint8_t sub)
{
    NVIC_InitTypeDef irq = {0};
    irq.NVIC_IRQChannel = channel;
    irq.NVIC_IRQChannelPreemptionPriority = 1;
    irq.NVIC_IRQChannelSubPriority = sub;
    irq.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&irq);
}

static void InitKeyInterrupts(void)
{
    EXTI_InitTypeDef exti = {0};
    GPIO_EXTILineConfig(GPIO_PortSourceGPIOC, GPIO_PinSource0);
    GPIO_EXTILineConfig(GPIO_PortSourceGPIOC, GPIO_PinSource1);
    GPIO_EXTILineConfig(GPIO_PortSourceGPIOC, GPIO_PinSource2);
    exti.EXTI_Line = EXTI_Line0 | EXTI_Line1 | EXTI_Line2;
    exti.EXTI_Mode = EXTI_Mode_Interrupt;
    exti.EXTI_Trigger = EXTI_Trigger_Falling;
    exti.EXTI_LineCmd = ENABLE;
    EXTI_ClearITPendingBit(exti.EXTI_Line);
    EXTI_Init(&exti);
    EnableIRQ(EXTI0_IRQn, 0);
    EnableIRQ(EXTI1_IRQn, 0);
    EnableIRQ(EXTI2_IRQn, 0);
}

static void InitTimers(void)
{
    RCC_ClocksTypeDef clock;
    TIM_TimeBaseInitTypeDef base;
    TIM_OCInitTypeDef pwm;
    GPIO_InitTypeDef pin = {0};
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM3 | RCC_APB1Periph_TIM6, ENABLE);
    RCC_GetClocksFreq(&clock);
    uint32_t timer_hz = clock.PCLK1_Frequency;
    if (timer_hz != clock.HCLK_Frequency) timer_hz *= 2u;

    /* 两个定时器均分频到 1 MHz。TIM3_CH3 默认映射到 PB0。 */
    TIM_TimeBaseStructInit(&base);
    base.TIM_Prescaler = timer_hz / 1000000u - 1u;
    base.TIM_Period = PWM_PERIOD - 1u;
    TIM_TimeBaseInit(TIM3, &base);
    TIM_OCStructInit(&pwm);
    pwm.TIM_OCMode = TIM_OCMode_PWM1;
    pwm.TIM_OutputState = TIM_OutputState_Enable;
    pwm.TIM_OCPolarity = TIM_OCPolarity_High;
    pwm.TIM_Pulse = 0;
    TIM_OC3Init(TIM3, &pwm);
    TIM_Cmd(TIM3, ENABLE);
    pin.GPIO_Pin = GPIO_Pin_0;
    pin.GPIO_Mode = GPIO_Mode_AF_PP;
    pin.GPIO_Speed = GPIO_Speed_2MHz;
    GPIO_Init(GPIOB, &pin);

    base.TIM_Period = 1000u - 1u;
    TIM_TimeBaseInit(TIM6, &base);
    TIM_ClearITPendingBit(TIM6, TIM_IT_Update);
    TIM_ITConfig(TIM6, TIM_IT_Update, ENABLE);
    EnableIRQ(TIM6_IRQn, 1);
    TIM_Cmd(TIM6, ENABLE);
}

void Board_Init(void)
{
    NVIC_PriorityGroupConfig(NVIC_PriorityGroup_2);
    InitPins();
    BSP_I2C2_Init();
    InitKeyInterrupts();
    InitTimers();
}

static void UpdateOutputs(const GameView *view)
{
    unsigned leds = 0;
    switch (view->phase) {
    case COUNT_3:
    case COUNT_2:
    case COUNT_1:     beep_left = 60; break;
    case GO:          leds = LEDS; beep_left = 100; break;
    case WIN:         leds = 1u << view->player; beep_left = 180; break;
    case FALSE_START: beep_left = 500; break;
    default:          beep_left = 0; break;
    }
    /* BSHR 低 16 位置位，高 16 位复位，一次写入同步控制 PA0 和 PA1。 */
    GPIOA->BSHR = leds | ((LEDS & ~leds) << 16);
    TIM_SetCompare3(TIM3, beep_left ? PWM_PERIOD / 2u : 0);
    if (view->phase == GAME_SLEEP) TIM_Cmd(TIM3, DISABLE);
    if (view->phase == IDLE) TIM_Cmd(TIM3, ENABLE);
}

void Board_KeyEdge(unsigned key)
{
    if (screen.phase == GAME_SLEEP) {
        /* 即使下降沿恰好在 WFI 前到达，下一次节拍也会唤醒 CPU。 */
        TIM_Cmd(TIM6, ENABLE);
    } else if (key != 0) {
        Game_Edge(key - 1u, millis);
    }
}

void Board_WaitForKey(void)
{
    /* OLED 关屏传输期间，TIM6 可能已确认唤醒，主循环仍拿着旧快照。 */
    if (screen.phase != GAME_SLEEP) return;

    /* OLED 已完成关屏传输。由 TIM6 在下一拍检查按键再停表。 */
    sleep_ready = true;
    __WFI();
    sleep_ready = false;
}

void Board_Tick(void)
{
    ++millis;
    uint8_t keys = (uint8_t)(~GPIOC->INDR & KEYS);
    const GameView *view = Game_Tick(millis, keys);
    if (view->phase != screen.phase) {
        UpdateOutputs(view);
        screen = *view;
    } else if (beep_left && --beep_left == 0) {
        TIM_SetCompare3(TIM3, 0);
    }
    if (sleep_ready && view->phase == GAME_SLEEP && !keys) {
        TIM_Cmd(TIM6, DISABLE);
    }
}

uint32_t Board_Millis(void)
{
    return millis;
}

/* 屏幕只由 TIM6 更新。跨越节拍就重读，无需关闭任何中断。 */
GameView Board_Snapshot(void)
{
    uint32_t before;
    GameView copy;
    do {
        before = millis;
        copy = screen;
    } while (before != millis);
    return copy;
}

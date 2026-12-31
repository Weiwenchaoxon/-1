#ifndef BSP_I2C_H
#define BSP_I2C_H

#include <stdint.h>

typedef enum
{
    BSP_I2C_PENDING,
    BSP_I2C_OK,
    BSP_I2C_NACK,
    BSP_I2C_TIMEOUT,
    BSP_I2C_FAULT
} BSP_I2C_Result;

/* PB10 为 SCL，PB11 为 SDA，复用开漏，标准模式 100 kHz。 */
void BSP_I2C2_Init(void);

/* addr7 传 7 位地址。size 为 0 时仅探测地址应答。发送缓冲区须保持有效。 */
void BSP_I2C2_StartWrite(uint8_t addr7, const uint8_t *data, uint16_t size,
                         uint32_t now_ms);

/* 每次主循环调用一次。收到最终结果后才可开始下一笔事务。 */
BSP_I2C_Result BSP_I2C2_Poll(uint32_t now_ms);

#endif


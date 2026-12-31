#include "ch32v30x.h"
#include "bsp_i2c.h"

#define I2C_BUS_HZ       100000u
#define I2C_TIMEOUT_MS   30u

typedef enum
{
    WAIT_BUS_FREE,
    WAIT_START,
    WAIT_ADDRESS,
    SEND_BYTES,
    WAIT_STOP
} TransferPhase;

static struct
{
    TransferPhase phase;
    BSP_I2C_Result result;
    uint32_t started_ms;
    uint8_t addr7;
    const uint8_t *next;
    uint16_t remaining;
} transfer;

/* 复位 I2C2 外设和配置时钟。总线故障后允许下一笔事务重新尝试。 */
static void ConfigurePeripheral(void)
{
    I2C_InitTypeDef init = {0};

    I2C_DeInit(I2C2);
    init.I2C_ClockSpeed = I2C_BUS_HZ;
    init.I2C_Mode = I2C_Mode_I2C;
    init.I2C_DutyCycle = I2C_DutyCycle_2;
    init.I2C_Ack = I2C_Ack_Disable;
    init.I2C_AcknowledgedAddress = I2C_AcknowledgedAddress_7bit;
    I2C_Init(I2C2, &init);
    I2C_Cmd(I2C2, ENABLE);
}

void BSP_I2C2_Init(void)
{
    GPIO_InitTypeDef init = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOB, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_I2C2, ENABLE);

    /* 开漏输出只负责拉低总线。空闲高电平由模块或外部上拉产生。 */
    init.GPIO_Pin = GPIO_Pin_10 | GPIO_Pin_11;
    init.GPIO_Speed = GPIO_Speed_50MHz;
    init.GPIO_Mode = GPIO_Mode_AF_OD;
    GPIO_Init(GPIOB, &init);
    ConfigurePeripheral();
}

void BSP_I2C2_StartWrite(uint8_t addr7, const uint8_t *data, uint16_t size,
                         uint32_t now_ms)
{
    transfer.phase = WAIT_BUS_FREE;
    transfer.result = BSP_I2C_OK;
    transfer.started_ms = now_ms;
    transfer.addr7 = addr7;
    transfer.next = data;
    transfer.remaining = size;
}

static void RequestStop(BSP_I2C_Result result)
{
    I2C_GenerateSTOP(I2C2, ENABLE);
    transfer.phase = WAIT_STOP;
    transfer.result = result;
}

BSP_I2C_Result BSP_I2C2_Poll(uint32_t now_ms)
{
    uint16_t status;

    /* 总线短接、没有上拉或从机锁住 SCL 时，也应有确定的返回路径。 */
    if (now_ms - transfer.started_ms >= I2C_TIMEOUT_MS)
    {
        ConfigurePeripheral();
        return BSP_I2C_TIMEOUT;
    }

    /* 等 BUSY 清除时只读 STAR2，避免提前执行清除 ADDR 的读序列。 */
    if (transfer.phase == WAIT_BUS_FREE || transfer.phase == WAIT_STOP)
    {
        if ((I2C2->STAR2 & I2C_STAR2_BUSY) != 0u)
        {
            return BSP_I2C_PENDING;
        }

        if (transfer.phase == WAIT_STOP)
        {
            return transfer.result;
        }

        I2C_GenerateSTART(I2C2, ENABLE);
        transfer.phase = WAIT_START;
        return BSP_I2C_PENDING;
    }

    status = I2C2->STAR1;
    if ((status & (I2C_STAR1_BERR | I2C_STAR1_ARLO | I2C_STAR1_OVR)) != 0u)
    {
        ConfigurePeripheral();
        return BSP_I2C_FAULT;
    }
    if ((status & I2C_STAR1_AF) != 0u)
    {
        RequestStop(BSP_I2C_NACK);
        I2C_ClearFlag(I2C2, I2C_FLAG_AF);
        return BSP_I2C_PENDING;
    }

    switch (transfer.phase)
    {
    case WAIT_START:
        if ((status & I2C_STAR1_SB) != 0u)
        {
            /* WCH 此接口直接写 DATAR，因此先将 7 位地址左移一位。 */
            I2C_Send7bitAddress(I2C2, (uint8_t)(transfer.addr7 << 1),
                                I2C_Direction_Transmitter);
            transfer.phase = WAIT_ADDRESS;
        }
        break;

    case WAIT_ADDRESS:
        if ((status & I2C_STAR1_ADDR) != 0u)
        {
            /* 前面已读 STAR1，再读 STAR2 清除 ADDR，释放地址阶段。 */
            (void)I2C2->STAR2;
            if (transfer.remaining == 0u)
            {
                RequestStop(BSP_I2C_OK);
            }
            else
            {
                transfer.phase = SEND_BYTES;
            }
        }
        break;

    case SEND_BYTES:
        if (transfer.remaining == 0u)
        {
            /* TXE 只说明数据寄存器空，BTF 才表示最后一字节传完。 */
            if ((status & I2C_STAR1_BTF) != 0u)
            {
                RequestStop(BSP_I2C_OK);
            }
        }
        else if ((status & I2C_STAR1_TXE) != 0u)
        {
            I2C_SendData(I2C2, *transfer.next);
            ++transfer.next;
            --transfer.remaining;
        }
        break;

    default:
        break;
    }

    return BSP_I2C_PENDING;
}


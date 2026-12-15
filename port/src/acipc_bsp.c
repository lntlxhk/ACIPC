/*
 * BSP 适配：统一实现 ACIPC 的平台依赖。
 * 所有 acipc_bsp_xxx 只在本文件定义，acipc_test.c 不再重复定义。
 *
 * 基址与 LocalCore 已在 acipc_port.h 中定义，也可用 -D 覆盖：
 *   ACIPC_HW_BASE_A7 = 0xD401D000 / ACIPC_HW_BASE_R5 = 0xD401D800
 *   ACIPC_HW_BASE    按 ACIPC_LOCAL_CORE 自动选择，也可直接 -D 指定
 *   ACIPC_SHM_BASE   = 0x07E08000
 *   ACIPC_LOCAL_CORE = 0 (A7) / 1 (R5)
 */
#include "osa.h"
#include "acipc_port.h"

#ifndef ACIPC_BSP_INT_DISABLE
#define ACIPC_BSP_INT_DISABLE()      (0u)
#endif
#ifndef ACIPC_BSP_INT_RESTORE
#define ACIPC_BSP_INT_RESTORE(c)     ((void)(c))
#endif

/* IPC IRQ mask/enable：满速接收时由 ISR/RX task 成对调用。
 * 默认空实现；平台必须替换为实际 IPC IRQ disable/enable，否则仍可能出现 ISR 风暴。 */
#ifndef ACIPC_BSP_IRQ_DISABLE
#define ACIPC_BSP_IRQ_DISABLE()      ((void)0)
#endif
#ifndef ACIPC_BSP_IRQ_ENABLE
#define ACIPC_BSP_IRQ_ENABLE()       ((void)0)
#endif

static OSASemaRef g_acipc_rx_sema;

static void acipc_bsp_clk_delay(void)
{
    volatile uint32_t i;

    for (i = 0u; i < 2000u; i++) {
        /* wait for clock/reset propagation */
    }
}

void acipc_bsp_init(void)
{
    OSA_STATUS st;

    st = OSASemaphoreCreate(&g_acipc_rx_sema, 0u, OSA_FIFO);
    ACIPC_LOG("BSP INIT sema create st=%d", (int)st);
}

/* IPC clock/reset：AP=APBC_IPC_CLK_RST，CP=AICER；先开时钟保持复位，再释放复位 */
void acipc_bsp_ipc_clk_enable(void)
{
    uint32_t addr;

    if (ACIPC_LOCAL_CORE == 0) {
        addr = ACIPC_APBC_BASE + 0x24u;

        ACIPC_REG32(addr) = ACIPC_IPC_CLK_RST |
                             ACIPC_IPC_CLK_FNCLK |
                             ACIPC_IPC_CLK_APBCLK;
        acipc_bsp_clk_delay();
        ACIPC_REG32(addr) = ACIPC_IPC_CLK_FNCLK | ACIPC_IPC_CLK_APBCLK;
    } else {
        addr = ACIPC_CP_APBCTRL_BASE + ACIPC_CP_IPC_CLK_OFFSET;

        ACIPC_REG32(addr) = ACIPC_CP_IPC_CLK_SW_RESET |
                             ACIPC_CP_IPC_CLK_ENABLE;
        acipc_bsp_clk_delay();
        ACIPC_REG32(addr) = ACIPC_CP_IPC_CLK_ENABLE;
    }
    acipc_bsp_clk_delay();

    ACIPC_LOG("IPC CLK/RST ready core=%d: [0x%08x]=0x%08x",
              ACIPC_LOCAL_CORE, addr, (uint32_t)ACIPC_REG32(addr));
}

uint32_t acipc_bsp_crit_enter(void)
{
    return ACIPC_BSP_INT_DISABLE();
}

void acipc_bsp_crit_exit(uint32_t cookie)
{
    ACIPC_BSP_INT_RESTORE(cookie);
}

void acipc_bsp_sem_give(void)
{
    OSASemaphoreRelease(g_acipc_rx_sema);
}

void acipc_bsp_sem_take(void)
{
    OSASemaphoreAcquire(g_acipc_rx_sema, OSA_SUSPEND);
}

void acipc_bsp_irq_disable(void)
{
    /* TODO: 按平台实现，只 mask 本核 IPC IRQ，例如：
     *   INTCDisable(IPC_IRQ_NUM);
     */
    ACIPC_BSP_IRQ_DISABLE();
}

void acipc_bsp_irq_enable(void)
{
    /* TODO: 按平台实现，例如：
     *   INTCBind(IPC_IRQ_NUM, acipc_isr);
     *   INTCConfig(IPC_IRQ_NUM, ...);
     *   INTCEnable(IPC_IRQ_NUM);
     * 其中 IPC_IRQ_NUM 为本核 IPC 中断号。
     */
    ACIPC_BSP_IRQ_ENABLE();
}

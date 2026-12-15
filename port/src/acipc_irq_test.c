/*
 * 中断（doorbell）独立验证：只测 ISRW / IIR / ICR 三个寄存器，不碰 ring/payload/handler。
 *
 * 本测试不访问共享内存，因此不依赖 480KB 布局；但与 acipc_test / acipc.c
 * 使用同一组 IPC 中断寄存器，不能同时运行，也不要同时把同一个 IRQ 绑到两套 ISR。
 *
 * 原理：每端每 2 秒写一次 ISRW 敲对端，RD/ACK bit 交替发送；
 *       对端 ISR 读到 IIR 后按 bit 清 ICR 并激活对应 HISR，HISR 里计数并打印。
 *       A7 用 0xD401D000 窗口，R5/RT 用 0xD401D800 窗口，由 acipc_port.h 按 core 自动选择。
 *       两端 RX 计数都持续增长、且日志出现 status=0x0100/0x0200，说明中断链路正常。
 *       按 Falcon_Registers 说明：IIR 读前必须 dummy write 锁存；ISRW 写 1 后硬件自动清；
 *       ICR 写 1 清本端收到的中断，不需要写 0。
 *
 * 寄存器宏带 IRQTEST_ 前缀，避免与 acipc.c 的同名宏冲突。
 * 默认 ACIPC_IRQ_TEST_POLL=0：真实硬件中断，平台把 IPC IRQ 绑到 acipc_irq_test_isr。
 *   ISR 原型：void acipc_irq_test_isr(uint32_t InterruptInfo)
 *   入口打印 InterruptInfo，便于 debug 阶段确认是否真正进入中断。
 * 设 1：轮询模式（仅用于对比调试）。
 *
 * A7: -DACIPC_LOCAL_CORE=0   R5: -DACIPC_LOCAL_CORE=1
 * 日志统一走 ACIPC_LOG（定义在 acipc_port.h）。
 */
#include <stdio.h>
#include <stdint.h>
#include "osa.h"
#include "acipc_port.h"

#ifndef ACIPC_IRQ_TEST_POLL
#define ACIPC_IRQ_TEST_POLL  0
#endif
#define IRQTEST_POLL_LOG_CNT 1000u               /* 轮询心跳：每 1000 次打一次 */

static uint32_t g_tx_count;
static uint32_t g_rx_count;
static OS_HISR g_irqtest_rd_hisr;
static OS_HISR g_irqtest_ack_hisr;
static OSATaskRef g_tx_task;
static uint8_t    g_tx_stack[2048];
#if ACIPC_IRQ_TEST_POLL
static OSATaskRef g_poll_task;
static uint8_t    g_poll_stack[2048];
static uint32_t   g_poll_count;
#endif

static void irqtest_rd_hisr(void)
{
    g_rx_count++;
    ACIPC_LOG("******RD_HISR enter, RX count=%u", g_rx_count);
    ACIPC_LOG("******RD_HISR stop, RX count=%u\r\n", g_rx_count);
}

static void irqtest_ack_hisr(void)
{
    g_rx_count++;
    ACIPC_LOG("******ACK_HISR entered, RX count=%u", g_rx_count);
    ACIPC_LOG("******ACK_HISR stop\r\n");
}

void acipc_irq_test_isr(uint32_t InterruptInfo)
{
    uint32_t status;

    ACIPC_LOG("------irq test start------%u", InterruptInfo);

    IRQTEST_REG_W(IRQTEST_IIR, 0u);  /* datasheet: dummy write latches IIR */
    status = IRQTEST_IIR;
    ACIPC_LOG("REG R [0x%08x]: 0x%08x", IRQTEST_REG_ADDR(IRQTEST_IIR), status);
    if (status == 0u) {
        ACIPC_LOG("------irq test stop------ no source\r\n");
        return;
    }

    ACIPC_LOG("IRQ status=0x%02x RD=%d ACK=%d", status,
              (status & ACIPC_BIT_RD) ? 1 : 0,
              (status & ACIPC_BIT_ACK) ? 1 : 0);

    if (status & ACIPC_BIT_RD) {
        IRQTEST_REG_W(IRQTEST_ICR, ACIPC_BIT_RD);
        ACIPC_LOG("ISR RD: ICR cleared, activate HISR");
        (void)OS_Activate_HISR(&g_irqtest_rd_hisr);
    }
    if (status & ACIPC_BIT_ACK) {
        IRQTEST_REG_W(IRQTEST_ICR, ACIPC_BIT_ACK);
        ACIPC_LOG("ISR ACK: ICR cleared, activate HISR");
        (void)OS_Activate_HISR(&g_irqtest_ack_hisr);
    }

    ACIPC_LOG("------irq test stop------\r\n");
}

#if ACIPC_IRQ_TEST_POLL
static void poll_task(void *arg)
{
    (void)arg;
    for (;;) {
        acipc_irq_test_isr(0u);   /* 轮询模式没有平台中断号，固定传 0 */
        g_poll_count++;
        if ((g_poll_count % IRQTEST_POLL_LOG_CNT) == 0u) {
            ACIPC_LOG("IRQ POLL alive, count=%u", g_poll_count);
        }
        OSATaskSleep(2u);
    }
}
#endif

static void tx_task(void *arg)
{
    uint32_t bit;

    (void)arg;
    for (;;) {
        g_tx_count++;
        bit = ((g_tx_count & 1u) != 0u) ? ACIPC_BIT_ACK : ACIPC_BIT_RD;
        IRQTEST_REG_W(IRQTEST_ISRW, bit);
        ACIPC_LOG("IRQ TX doorbell bit=0x%02x, count=%u", bit, g_tx_count);
        OSATaskSleep(400u);            /* 2 秒，降低两端同时敲门的冲突概率 */
    }
}

void acipc_irq_test_init(void)
{
    g_tx_count = 0u;
    g_rx_count = 0u;

    acipc_bsp_ipc_clk_enable();

    IRQTEST_REG_W(IRQTEST_ICR, IRQTEST_BIT_MASK);
    ACIPC_LOG("IRQ INIT base=0x%08x bit_mask=0x%02x poll=%d",
              (uint32_t)ACIPC_HW_BASE, IRQTEST_BIT_MASK, ACIPC_IRQ_TEST_POLL);

    if (g_irqtest_rd_hisr == NULL) {
        OS_Create_HISR(&g_irqtest_rd_hisr, "IRQTEST_RD_HISR",
                       irqtest_rd_hisr, 2u);
    }
    if (g_irqtest_ack_hisr == NULL) {
        OS_Create_HISR(&g_irqtest_ack_hisr, "IRQTEST_ACK_HISR",
                       irqtest_ack_hisr, 2u);
    }

#if !ACIPC_IRQ_TEST_POLL
    /* 真实中断：平台把 IPC IRQ 绑到 acipc_irq_test_isr 并使能，
     * ISR 原型为 void acipc_irq_test_isr(uint32_t InterruptInfo)。 */
#endif

#if ACIPC_IRQ_TEST_POLL
    OSATaskCreate(&g_poll_task, g_poll_stack, sizeof(g_poll_stack), 22u,
                  "IRQ_POLL", poll_task, NULL);
#endif
    OSATaskCreate(&g_tx_task, g_tx_stack, sizeof(g_tx_stack), 22u,
                  "IRQ_TX", tx_task, NULL);
}

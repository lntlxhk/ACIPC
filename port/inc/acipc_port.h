#ifndef ACIPC_PORT_H
#define ACIPC_PORT_H

#include <stdint.h>
#include "acipc_build_config.h"

/*
 * 最小版 IPC 驱动头文件（A7 / R5 各编译一份，代码完全相同）。
 *
 * 注意：本文件名为 acipc_port.h，刻意区别于老平台的 inc/acipc.h，
 *       避免工程 include path 中两个同名 acipc.h 造成找错头/编译冲突。
 *
 * 只依赖两个硬件基础：
 *   1) 一块共享内存（ring + 16B 索引头）
 *   2) 一个可由软件触发的硬件中断，只用其中 2 个 bit：RD / ACK
 * 目标：把双向传输通道打通。
 */
#ifndef ACIPC_LOCAL_CORE
#define ACIPC_LOCAL_CORE 0             /* 0 = A7，1 = R5 */
#endif

/* IPC 寄存器组基址按核区分：A7 与 R5/RT 使用不同的寄存器窗口 */
#ifndef ACIPC_HW_BASE_A7
#define ACIPC_HW_BASE_A7  0xD401D000u  /* ISRW=0xD401D008 ICR=0xD401D00C IIR=0xD401D010 */
#endif
#ifndef ACIPC_HW_BASE_R5
#define ACIPC_HW_BASE_R5  0xD401D800u  /* ISRW=0xD401D808 ICR=0xD401D80C IIR=0xD401D810 */
#endif
#ifndef ACIPC_HW_BASE
#if (ACIPC_LOCAL_CORE == 0)
#define ACIPC_HW_BASE     ACIPC_HW_BASE_A7
#else
#define ACIPC_HW_BASE     ACIPC_HW_BASE_R5
#endif
#endif

#ifndef ACIPC_SHM_BASE
// #define ACIPC_SHM_BASE   0xD1005000u   /* 之前 SQU 地址，便于后面对比验证 */
#define ACIPC_SHM_BASE   0x07E08000u   /* 共享内存起始地址（DDR Non-cacheable），总尺寸 480KB
                                        * ACIPC 使用前 96KB：
                                        * A->B ring : 0x07E08000 ~ 0x07E0BFFF (16KB)
                                        * B->A ring : 0x07E0C000 ~ 0x07E1FFEF (80K-16)
                                        * 索引头    : 0x07E1FFF0 ~ 0x07E1FFFF (16B)
                                        * 后续区域由 acipc_shm_layout.h 划分给 LWIP / LOG */
#endif

/* 软件沿用的两个 doorbell 别名；Falcon 寄存器文档：bit8=SET_CMD_INT，
 * bit9=SET_MSG_INT，bit[7:0]=DATA_ACK */
#define ACIPC_BIT_RD      (1u << 8)    /* 软件名：我写了新数据，请读 */
#define ACIPC_BIT_ACK     (1u << 9)    /* 软件名：我已消费 */

/* IPC clock/reset：
 * AP : APBC_IPC_CLK_RST @ APBC_BASE+0x24      (0xD4015024)
 * CP : AICER           @ APBcontrol_BASE+0x38 (0xD403B038)
 * 若 CP 平台实际偏移不是 0x38，可用 -DACIPC_CP_IPC_CLK_OFFSET=... 覆盖。
 */
#ifndef ACIPC_APBC_BASE
#define ACIPC_APBC_BASE              0xD4015000u
#endif
#ifndef ACIPC_CP_APBCTRL_BASE
#define ACIPC_CP_APBCTRL_BASE        0xD403B000u
#endif
#ifndef ACIPC_CP_IPC_CLK_OFFSET
#define ACIPC_CP_IPC_CLK_OFFSET      0x38u
#endif
/* 把一个地址当 32-bit 硬件寄存器读写 */
#define ACIPC_REG32(addr)            (*(volatile uint32_t *)(addr))

#define ACIPC_APBC_IPC_CLK_RST       ACIPC_REG32(ACIPC_APBC_BASE + 0x24u)
#define ACIPC_IPC_CLK_RST            (1u << 2)   /* 1=reset, 0=no reset */
#define ACIPC_IPC_CLK_FNCLK          (1u << 1)   /* 1=functional clock on */
#define ACIPC_IPC_CLK_APBCLK         (1u << 0)   /* 1=APB bus clock on */

#define ACIPC_CP_IPC_CLK_CTRL        ACIPC_REG32(ACIPC_CP_APBCTRL_BASE + ACIPC_CP_IPC_CLK_OFFSET)
#define ACIPC_CP_IPC_CLK_SW_RESET    (1u << 2)   /* 1=reset, 0=normal */
#define ACIPC_CP_IPC_CLK_ENABLE      (1u << 1)   /* 1=clock on */

/* 共享内存前 96KB 归 ACIPC 核心：[A -> B ring][B -> A ring][16B 索引头]；
 * 480KB 总空间的剩余部分由业务模块在 acipc_shm_layout.h 中划分。
 * 两个尺寸两侧必须一致。 */
#define ACIPC_RING_A2B_SIZE   (16u * 1024u)
#define ACIPC_RING_B2A_SIZE   (80u * 1024u - 16u)
#define ACIPC_SHM_SIZE        (480u * 1024u)   /* 0x78000 */

#define ACIPC_HDR_SIZE        4u
#define ACIPC_MAX_PKG         (7u * 1024u)
#define ACIPC_LOCAL_BUF_WORDS ((ACIPC_MAX_PKG + 3u) >> 2)
#define ACIPC_NUM_SETID       6u

#define ACIPC_SET_LOG   0u
/* set_id 1u 由 acipc_lwip.h 定义；2u ~ 5u 预留给其他模块，
 * 核心头文件不再定义具体业务 set_id。 */

#define ACIPC_MAKE_OPCODE(set, sub)  (((uint16_t)(set) << 8) | ((uint16_t)(sub) & 0xFFu))
#define ACIPC_GET_SETID(op)          (((uint16_t)(op) >> 8) & 0xFFu)

#define ACIPC_OK             0
#define ACIPC_ERR_PARAM      1
#define ACIPC_ERR_TOO_LARGE  2
#define ACIPC_ERR_FULL       3

/* ---------- 日志 ----------
 * ACIPC_LOG       : 调试日志，ACIPC_DEBUG=1 开启，量产设 0 可全部编译掉。
 * ACIPC_LOG_STAT  : 统计/关键日志，不受 ACIPC_DEBUG 影响，适合满速测试速率输出。
 * ACIPC_LOG_PRINT : 统一打印后端，可改为 mcu_uart_printf 等平台函数。
 * 若平台没有 stdio.h，定义 ACIPC_LOG_NO_STDIO 并自行提供 ACIPC_LOG_PRINT。
 */
#ifndef ACIPC_DEBUG
#define ACIPC_DEBUG 1
#endif
#ifndef ACIPC_LOG_PRINT
#define ACIPC_LOG_PRINT printf
#endif

#ifndef ACIPC_LOG_NO_STDIO
#include <stdio.h>
#endif

#if ACIPC_DEBUG
#define ACIPC_LOG(fmt, ...)  ACIPC_LOG_PRINT("[ACIPC core%d][%d] " fmt "\r\n", \
                                              ACIPC_LOCAL_CORE, __LINE__, ##__VA_ARGS__)
#else
#define ACIPC_LOG(fmt, ...)  ((void)0)
#endif

#ifndef ACIPC_LOG_STAT
#define ACIPC_LOG_STAT(fmt, ...) ACIPC_LOG_PRINT("[ACIPC core%d][STAT] " fmt "\r\n", \
                                                  ACIPC_LOCAL_CORE, ##__VA_ARGS__)
#endif

/* ---------- IPC 寄存器访问（测试代码共用）----------
 * IRQTEST_REG32 / IIR / ICR / ISRW 与 IRQTEST_REG_W 统一放这里，
 * 避免各测试文件重复定义。
 */
#define IRQTEST_REG32(addr)  (*(volatile uint32_t *)(addr))
#define IRQTEST_IIR          IRQTEST_REG32(ACIPC_HW_BASE + 0x10u)
#define IRQTEST_ICR          IRQTEST_REG32(ACIPC_HW_BASE + 0x0Cu)
#define IRQTEST_ISRW         IRQTEST_REG32(ACIPC_HW_BASE + 0x08u)

/* 每次寄存器赋值都打印 [address]: value；如需关闭：-DIRQTEST_REG_TRACE=0 */
#ifndef IRQTEST_REG_TRACE
#define IRQTEST_REG_TRACE   1
#endif
#define IRQTEST_REG_ADDR(reg) ((uint32_t)&(reg))

#if IRQTEST_REG_TRACE
#define IRQTEST_REG_W(reg, val) do {                                        \
    (reg) = (uint32_t)(val);                                                \
    ACIPC_LOG("REG W [0x%08x]: 0x%08x", IRQTEST_REG_ADDR(reg), (uint32_t)(val)); \
} while (0)
#else
#define IRQTEST_REG_W(reg, val) ((reg) = (uint32_t)(val))
#endif

/* 中断测试同时覆盖 RD / ACK 两个 bit */
#ifndef IRQTEST_BIT_MASK
#define IRQTEST_BIT_MASK  (ACIPC_BIT_RD | ACIPC_BIT_ACK)
#endif

/* 两个扁平结构体，字段全是基本类型，无嵌套 */
typedef struct {
    uint16_t opcode;    /* 高 8 位 SetID，低 8 位 SubSet */
    uint16_t length;    /* payload 字节数 */
} acipc_header_t;

/* 位于共享内存末尾 16B；每侧只写自己那两个字段，无需锁 */
typedef struct {
    volatile uint32_t b2a_read;    /* A 写，B 读 */
    volatile uint32_t b2a_write;   /* B 写，A 读 */
    volatile uint32_t a2b_read;    /* B 写，A 读 */
    volatile uint32_t a2b_write;   /* A 写，B 读 */
} acipc_shared_t;

typedef void (*acipc_handler_t)(uint8_t set_id, uint16_t opcode,
                                uint32_t *data, uint16_t len);

/* ---------- API ---------- */
void acipc_init(void);
void acipc_set_ready(void); /* 由 IPC 独立初始化模块在 RX task 等准备完成后调用 */
int  acipc_is_ready(void);  /* 返回 1：ACIPC 驱动已完成初始化，可被上层使用 */

/* 通用 set_id handler 注册：任何业务模块都通过此接口接入，核心层不感知业务类型 */
void acipc_register_handler(uint8_t set_id, acipc_handler_t h);

/* 发送前查询：返回 1 表示当前 ring 空间足够，可以调用 acipc_send()；
 * 返回 0 表示不要调用发送接口，避免无意义的 ERR_FULL。
 * 注意：该查询是瞬时的，真正发送时 acipc_send() 仍会再次检查。 */
int  acipc_can_send(uint16_t len);

/* data 必须是 4 字节对齐的 uint32_t 数组，len 是字节数 */
int  acipc_send(uint8_t set_id, uint16_t sub_op, uint32_t *data, uint16_t len);

/*
 * IPC IRQ handler，由平台中断向量直接调用。
 * InterruptInfo 是平台传入的中断号/中断状态；
 * debug 阶段在入口打印该值，用于确认中断是否真正进入。
 */
void acipc_isr(uint32_t InterruptInfo);
void acipc_rx_task(void);    /* 接收任务，永不返回 */

/* ---------- BSP：init/clock/临界区/信号量/IPC IRQ mask+enable ---------- */
extern void     acipc_bsp_init(void);
extern void     acipc_bsp_ipc_clk_enable(void);
extern uint32_t acipc_bsp_crit_enter(void);
extern void     acipc_bsp_crit_exit(uint32_t cookie);
extern void     acipc_bsp_sem_give(void);    /* HISR 中调用 */
extern void     acipc_bsp_sem_take(void);    /* 任务中阻塞 */
extern void     acipc_bsp_irq_disable(void); /* 只 mask 本核 IPC IRQ，满速时避免 ISR 风暴 */
extern void     acipc_bsp_irq_enable(void);  /* 配好 IPC IRQ 并使能 */

#endif /* ACIPC_PORT_H */

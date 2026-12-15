#ifndef ACIPC_SHM_LAYOUT_H
#define ACIPC_SHM_LAYOUT_H

#include "acipc_port.h"

/*
 * 480KB 共享内存布局（0x78000）
 *
 * 注意：ACIPC 核心只使用前 96KB：
 *   [A2B control ring][B2A control ring][16B ACIPC index header]
 *
 * 后面的 384KB 由业务模块自己管理，ACIPC 不感知：
 *   [LWIP A2C ctrl][LWIP A2C pool 100KB]
 *   [LWIP C2A ctrl][LWIP C2A pool 100KB]
 *   [LOG  A2C ctrl][LOG  A2C ring  128KB]
 *   [reserve]
 *
 * 方向说明：
 *   A2C = AP(core0) -> CP(core1)
 *   C2A = CP(core1) -> AP(core0)
 */

#ifndef ACIPC_SHM_TOTAL_SIZE
#define ACIPC_SHM_TOTAL_SIZE         (480u * 1024u)   /* 0x78000 */
#endif

#define ACIPC_MODULE_AREA_OFFSET     (ACIPC_RING_A2B_SIZE + ACIPC_RING_B2A_SIZE + 16u)
#define ACIPC_MODULE_AREA_SIZE       (ACIPC_SHM_TOTAL_SIZE - ACIPC_MODULE_AREA_OFFSET)

/* LWIP 数据池：AP->CP 100KB，CP->AP 100KB，总计 200KB */
#define ACIPC_LWIP_A2C_CTRL_OFFSET   ACIPC_MODULE_AREA_OFFSET
#define ACIPC_LWIP_A2C_POOL_OFFSET   (ACIPC_LWIP_A2C_CTRL_OFFSET + 16u)
#define ACIPC_LWIP_A2C_POOL_SIZE     (100u * 1024u)

#define ACIPC_LWIP_C2A_CTRL_OFFSET   (ACIPC_LWIP_A2C_POOL_OFFSET + ACIPC_LWIP_A2C_POOL_SIZE)
#define ACIPC_LWIP_C2A_POOL_OFFSET   (ACIPC_LWIP_C2A_CTRL_OFFSET + 16u)
#define ACIPC_LWIP_C2A_POOL_SIZE     (100u * 1024u)

#define ACIPC_LWIP_REGION_END        (ACIPC_LWIP_C2A_POOL_OFFSET + ACIPC_LWIP_C2A_POOL_SIZE)

/* LOG 数据环：AP->CP 128KB，CP USB 消费 */
#define ACIPC_LOG_CTRL_OFFSET        ACIPC_LWIP_REGION_END
#define ACIPC_LOG_DATA_OFFSET        (ACIPC_LOG_CTRL_OFFSET + 16u)
#define ACIPC_LOG_RING_SIZE          (128u * 1024u)
#define ACIPC_LOG_REGION_END         (ACIPC_LOG_DATA_OFFSET + ACIPC_LOG_RING_SIZE)

typedef struct {
    volatile uint32_t write;   /* 生产者写，字节单调计数，取模得到物理偏移 */
    volatile uint32_t read;    /* 消费者写，字节单调计数 */
    uint32_t size;             /* 数据区大小，固定值 */
    uint32_t reserved;
} acipc_byte_ring_ctrl_t;

typedef struct {
    volatile uint32_t write;   /* AP 写，字节单调计数 */
    volatile uint32_t read;    /* CP 写，字节单调计数 */
    volatile uint32_t drop;    /* AP 写，ring 满时丢弃计数 */
    uint32_t size;             /* LOG ring 大小，固定值 */
} acipc_log_ring_ctrl_t;

/* 通过 ACIPC 控制 ring 传输的 buffer 描述符，16 字节、天然 4 字节对齐 */
typedef struct {
    uint32_t magic;
    uint32_t seq;
    uint16_t len;
    uint16_t flags;
    uint32_t offset;       /* LWIP/LOG: 绝对写位置 */
    uint32_t reserved;
} acipc_buf_desc_t;

#define ACIPC_BUF_DESC_MAGIC         0xAC1CD350u

#ifndef ACIPC_MEM_BARRIER
#define ACIPC_MEM_BARRIER()          __sync_synchronize()
#endif

#define ACIPC_SHM_PTR(type, offset)  ((volatile type *)(ACIPC_SHM_BASE + (uint32_t)(offset)))

/* 编译期检查：LWIP + LOG 区域不能超过 480KB */
typedef char acipc_shm_layout_size_check[
    (ACIPC_LOG_REGION_END <= ACIPC_SHM_TOTAL_SIZE) ? 1 : -1
];

#endif /* ACIPC_SHM_LAYOUT_H */

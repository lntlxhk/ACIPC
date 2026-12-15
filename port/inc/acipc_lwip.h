#ifndef ACIPC_LWIP_H
#define ACIPC_LWIP_H

#include <stdint.h>
#include "acipc_port.h"
#include "acipc_shm_layout.h"

/*
 * ACIPC <-> LWIP adapter
 *
 * 本层使用“共享 buffer + IPC 描述符”方式：
 *   1. 业务数据写入 LWIP 自己的共享 pool（AP->CP 100KB，CP->AP 100KB）
 *   2. ACIPC 只传 16 字节 buffer descriptor
 *   3. 接收端收到 descriptor 后直接从共享 pool 取数据
 *
 * ACIPC 核心不感知 LWIP buffer，只提供通用控制 ring 和 handler 注册。
 */

#ifndef ACIPC_LWIP_SET_ID
#define ACIPC_LWIP_SET_ID   1u
#endif
#ifndef ACIPC_SET_LWIP
#define ACIPC_SET_LWIP      ACIPC_LWIP_SET_ID
#endif

#define ACIPC_LWIP_SUB_ETH   0u   /* 兼容旧路径：payload 直接放在 IPC 包里 */
#define ACIPC_LWIP_SUB_BUF   1u   /* 新路径：payload 在共享 LWIP pool，IPC 只传 descriptor */

#define ACIPC_LWIP_OK            0
#define ACIPC_LWIP_ERR_PARAM     (-1)
#define ACIPC_LWIP_ERR_NOT_READY (-2)
#define ACIPC_LWIP_ERR_TOO_LARGE (-3)
#define ACIPC_LWIP_ERR_FULL      (-4)
#define ACIPC_LWIP_ERR_SEND      (-5)
#define ACIPC_LWIP_ERR_DROP      (-6)

/* 当前使用 CMake/GCC 编译，weak 只保留简单定义，不做多编译器分支。 */
#ifndef ACIPC_WEAK
#define ACIPC_WEAK __attribute__((weak))
#endif

#ifndef ACIPC_LWIP_SEND_LOCK
#define ACIPC_LWIP_SEND_LOCK()   ((void)0)
#endif
#ifndef ACIPC_LWIP_SEND_UNLOCK
#define ACIPC_LWIP_SEND_UNLOCK() ((void)0)
#endif

typedef int (*acipc_lwip_input_cb_t)(uint8_t *data, uint16_t len);

/* 平台/IPC 初始化模块在 acipc_init() 之后调用；初始化 pool 索引并注册 handler。 */
void acipc_lwip_init(void);

/* 设置 LWIP 收包 callback；未设置时使用弱函数 acipc_lwip_input_indication()。 */
void acipc_lwip_set_input_cb(acipc_lwip_input_cb_t cb);

/* 发送前查询：同时检查共享 pool 空间和 IPC descriptor ring 空间。 */
int  acipc_lwip_can_send(uint16_t len);

/* pool 满时阻塞等待 RX 侧通知空间可能已释放；返回 ACIPC_LWIP_OK 表示等到通知。 */
int  acipc_lwip_wait_tx_space(uint32_t timeout_ticks);

/* 由 RX 侧在排空数据后调用，唤醒等待中的发送端。 */
void acipc_lwip_tx_space_give(void);

/* 发送入口：先写入 LWIP 共享 pool，再发送 descriptor。 */
int  acipc_lwip_send(const uint8_t *buf, uint16_t len);

/* 测试专用：只发送 descriptor，不拷贝 payload。 */
int  acipc_lwip_send_no_copy(uint16_t len);

/* 收包入口；LWIP 适配层可定义同名强函数覆盖该弱实现。 */
ACIPC_WEAK int acipc_lwip_input_indication(uint8_t *data, uint16_t len);

#endif /* ACIPC_LWIP_H */

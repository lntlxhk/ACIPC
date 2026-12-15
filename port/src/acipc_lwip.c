/*
 * ACIPC <-> LWIP adapter
 *
 * 数据路径：
 *   TX: LWIP buffer -> LWIP 共享 pool -> ACIPC descriptor -> 对端
 *   RX: ACIPC descriptor -> LWIP 共享 pool -> callback / input_indication
 *
 * 本文件不包含 LWIP 协议栈业务，不依赖 lwip/pbuf.h 或 lwip/netif.h。
 * ACIPC 核心 acipc.c 不包含任何 LWIP 业务代码。
 */

#include <string.h>
#include "osa.h"
#include "acipc_lwip.h"
#include "acipc_shm_layout.h"

#if (ACIPC_LOCAL_CORE == 0)
#define LWIP_TX_POOL_SIZE   ACIPC_LWIP_A2C_POOL_SIZE
#define LWIP_RX_POOL_SIZE   ACIPC_LWIP_C2A_POOL_SIZE
#else
#define LWIP_TX_POOL_SIZE   ACIPC_LWIP_C2A_POOL_SIZE
#define LWIP_RX_POOL_SIZE   ACIPC_LWIP_A2C_POOL_SIZE
#endif

static acipc_lwip_input_cb_t g_lwip_input_cb;
/* 用 uint32_t 数组保证回调拿到的 payload 一定是 4 字节对齐。 */
static uint32_t g_lwip_rx_linear32[(ACIPC_MAX_PKG + 3u) >> 2];
static uint32_t g_lwip_desc_seq;

/* 二值信号量：RX 侧有进展时唤醒 TX 重试发送，避免 TX 忙等占 CPU */
static OSASemaRef g_lwip_tx_sema;
static uint8_t g_lwip_tx_sema_ok;

static void acipc_lwip_rx_handler_forward(uint8_t set_id,
                                          uint16_t opcode,
                                          uint32_t *data,
                                          uint16_t len);

ACIPC_WEAK int acipc_lwip_input_indication(uint8_t *data, uint16_t len)
{
    (void)data;
    (void)len;
    return ACIPC_LWIP_ERR_DROP;
}

static int acipc_lwip_map_send_ret(int ret)
{
    if (ret == ACIPC_OK) {
        return ACIPC_LWIP_OK;
    }
    if (ret == ACIPC_ERR_PARAM) {
        return ACIPC_LWIP_ERR_PARAM;
    }
    if (ret == ACIPC_ERR_TOO_LARGE) {
        return ACIPC_LWIP_ERR_TOO_LARGE;
    }
    if (ret == ACIPC_ERR_FULL) {
        return ACIPC_LWIP_ERR_FULL;
    }
    return ACIPC_LWIP_ERR_SEND;
}

static acipc_byte_ring_ctrl_t *lwip_tx_ctrl(void)
{
#if (ACIPC_LOCAL_CORE == 0)
    return (acipc_byte_ring_ctrl_t *)ACIPC_SHM_PTR(acipc_byte_ring_ctrl_t,
                                                   ACIPC_LWIP_A2C_CTRL_OFFSET);
#else
    return (acipc_byte_ring_ctrl_t *)ACIPC_SHM_PTR(acipc_byte_ring_ctrl_t,
                                                   ACIPC_LWIP_C2A_CTRL_OFFSET);
#endif
}

static uint8_t *lwip_tx_data(void)
{
#if (ACIPC_LOCAL_CORE == 0)
    return (uint8_t *)ACIPC_SHM_PTR(uint8_t, ACIPC_LWIP_A2C_POOL_OFFSET);
#else
    return (uint8_t *)ACIPC_SHM_PTR(uint8_t, ACIPC_LWIP_C2A_POOL_OFFSET);
#endif
}

static acipc_byte_ring_ctrl_t *lwip_rx_ctrl(void)
{
#if (ACIPC_LOCAL_CORE == 0)
    return (acipc_byte_ring_ctrl_t *)ACIPC_SHM_PTR(acipc_byte_ring_ctrl_t,
                                                   ACIPC_LWIP_C2A_CTRL_OFFSET);
#else
    return (acipc_byte_ring_ctrl_t *)ACIPC_SHM_PTR(acipc_byte_ring_ctrl_t,
                                                   ACIPC_LWIP_A2C_CTRL_OFFSET);
#endif
}

static uint8_t *lwip_rx_data(void)
{
#if (ACIPC_LOCAL_CORE == 0)
    return (uint8_t *)ACIPC_SHM_PTR(uint8_t, ACIPC_LWIP_C2A_POOL_OFFSET);
#else
    return (uint8_t *)ACIPC_SHM_PTR(uint8_t, ACIPC_LWIP_A2C_POOL_OFFSET);
#endif
}

static int lwip_ring_used(acipc_byte_ring_ctrl_t *ctrl, uint32_t size,
                          uint32_t *used)
{
    *used = ctrl->write - ctrl->read;
    return ((ctrl->size == size) && (*used <= size)) ? 1 : 0;
}

void acipc_lwip_init(void)
{
    acipc_byte_ring_ctrl_t *a2c = (acipc_byte_ring_ctrl_t *)
        ACIPC_SHM_PTR(acipc_byte_ring_ctrl_t, ACIPC_LWIP_A2C_CTRL_OFFSET);
    acipc_byte_ring_ctrl_t *c2a = (acipc_byte_ring_ctrl_t *)
        ACIPC_SHM_PTR(acipc_byte_ring_ctrl_t, ACIPC_LWIP_C2A_CTRL_OFFSET);

    a2c->size = ACIPC_LWIP_A2C_POOL_SIZE;
    c2a->size = ACIPC_LWIP_C2A_POOL_SIZE;

#if (ACIPC_LOCAL_CORE == 0)
    /* AP 是 A2C 生产者、C2A 消费者，只重置自己独占的索引 */
    a2c->write = 0u;
    c2a->read  = 0u;
#else
    /* CP 是 A2C 消费者、C2A 生产者 */
    a2c->read  = 0u;
    c2a->write = 0u;
#endif

    ACIPC_MEM_BARRIER();

    if (OSASemaphoreCreate(&g_lwip_tx_sema, 0u, OSA_FIFO) == OS_SUCCESS) {
        g_lwip_tx_sema_ok = 1u;
    } else {
        g_lwip_tx_sema_ok = 0u;
    }

    acipc_register_handler((uint8_t)ACIPC_LWIP_SET_ID,
                           acipc_lwip_rx_handler_forward);
    ACIPC_LOG("LWIP INIT set=%u pool a2c=%u c2a=%u",
              (uint32_t)ACIPC_LWIP_SET_ID,
              ACIPC_LWIP_A2C_POOL_SIZE,
              ACIPC_LWIP_C2A_POOL_SIZE);
}

void acipc_lwip_set_input_cb(acipc_lwip_input_cb_t cb)
{
    g_lwip_input_cb = cb;
}

int acipc_lwip_can_send(uint16_t len)
{
    acipc_byte_ring_ctrl_t *ctrl;
    uint32_t used;
    uint32_t free_bytes;

    if (acipc_is_ready() == 0) {
        return 0;
    }

    if ((len == 0u) || (len > ACIPC_MAX_PKG)) {
        return 0;
    }

    ctrl = lwip_tx_ctrl();
    if (lwip_ring_used(ctrl, LWIP_TX_POOL_SIZE, &used) == 0) {
        return 0;
    }
    free_bytes = ctrl->size - used;

    if ((uint32_t)len > free_bytes) {
        return 0;
    }

    /* descriptor 本身也要能放进 ACIPC 控制 ring */
    if (acipc_can_send((uint16_t)sizeof(acipc_buf_desc_t)) == 0) {
        return 0;
    }

    return 1;
}

void acipc_lwip_tx_space_give(void)
{
    if (g_lwip_tx_sema_ok != 0u) {
        (void)OSASemaphoreRelease(g_lwip_tx_sema);
    }
}

int acipc_lwip_wait_tx_space(uint32_t timeout_ticks)
{
    if (g_lwip_tx_sema_ok == 0u) {
        return ACIPC_LWIP_ERR_PARAM;
    }

    return (OSASemaphoreAcquire(g_lwip_tx_sema, timeout_ticks) == OS_SUCCESS)
           ? ACIPC_LWIP_OK : ACIPC_LWIP_ERR_FULL;
}

static int acipc_lwip_send_internal(const uint8_t *buf, uint16_t len,
                                    uint8_t do_copy)
{
    acipc_byte_ring_ctrl_t *ctrl;
    uint8_t *pool;
    acipc_buf_desc_t desc;
    uint32_t old_write;
    uint32_t offset;
    uint32_t tail;
    uint32_t used;
    uint32_t free_bytes;
    int ret;

    if (acipc_is_ready() == 0) {
        return ACIPC_LWIP_ERR_NOT_READY;
    }

    if ((len == 0u) || ((do_copy != 0u) && (buf == NULL))) {
        return ACIPC_LWIP_ERR_PARAM;
    }

    if (len > ACIPC_MAX_PKG) {
        return ACIPC_LWIP_ERR_TOO_LARGE;
    }

    ctrl = lwip_tx_ctrl();
    pool = lwip_tx_data();

    ACIPC_LWIP_SEND_LOCK();

    if (lwip_ring_used(ctrl, LWIP_TX_POOL_SIZE, &used) == 0) {
        ACIPC_LWIP_SEND_UNLOCK();
        return ACIPC_LWIP_ERR_FULL;
    }

    free_bytes = ctrl->size - used;
    if ((uint32_t)len > free_bytes) {
        ACIPC_LWIP_SEND_UNLOCK();
        return ACIPC_LWIP_ERR_FULL;
    }

    if (acipc_can_send((uint16_t)sizeof(desc)) == 0) {
        ACIPC_LWIP_SEND_UNLOCK();
        return ACIPC_LWIP_ERR_FULL;
    }

    old_write = ctrl->write;
    offset = old_write % ctrl->size;
    tail = ctrl->size - offset;

    if (do_copy != 0u) {
        if ((uint32_t)len <= tail) {
            memcpy(pool + offset, buf, len);
        } else {
            memcpy(pool + offset, buf, tail);
            memcpy(pool, buf + tail, (uint32_t)len - tail);
        }
    }

    ACIPC_MEM_BARRIER();
    ctrl->write = old_write + len;
    ACIPC_MEM_BARRIER();

    desc.magic = ACIPC_BUF_DESC_MAGIC;
    desc.seq = g_lwip_desc_seq++;
    desc.len = len;
    desc.flags = (uint16_t)((len > tail) ? 1u : 0u);
    desc.offset = old_write;   /* 绝对写位置，接收端可据此跳过启动前的旧数据 */
    desc.reserved = 0u;

    ret = acipc_send((uint8_t)ACIPC_LWIP_SET_ID,
                     ACIPC_LWIP_SUB_BUF,
                     (uint32_t *)&desc,
                     (uint16_t)sizeof(desc));

    if (ret != ACIPC_OK) {
        /* descriptor 没发出去，回滚 write，避免对端永远看不到这包 */
        ctrl->write = old_write;
        ACIPC_MEM_BARRIER();
    }

    ACIPC_LWIP_SEND_UNLOCK();

    return acipc_lwip_map_send_ret(ret);
}

int acipc_lwip_send(const uint8_t *buf, uint16_t len)
{
    return acipc_lwip_send_internal(buf, len, 1u);
}

int acipc_lwip_send_no_copy(uint16_t len)
{
    return acipc_lwip_send_internal(NULL, len, 0u);
}

void acipc_lwip_rx_handler_forward(uint8_t set_id,
                                   uint16_t opcode,
                                   uint32_t *data,
                                   uint16_t len)
{
    acipc_buf_desc_t desc;
    acipc_byte_ring_ctrl_t *ctrl;
    uint8_t *pool;
    uint8_t *ptr;
    uint32_t used;
    uint32_t pending;
    uint32_t gap;
    uint32_t offset;
    uint32_t tail;
    int ret;

    if (set_id != (uint8_t)ACIPC_LWIP_SET_ID) {
        return;
    }

    if ((uint8_t)(opcode & 0xFFu) != ACIPC_LWIP_SUB_BUF) {
        return;
    }

    if ((data == NULL) || (len != (uint16_t)sizeof(desc))) {
        return;
    }

    memcpy(&desc, data, sizeof(desc));
    if ((desc.magic != ACIPC_BUF_DESC_MAGIC) ||
        (desc.len == 0u) || (desc.len > ACIPC_MAX_PKG)) {
        ACIPC_LOG("LWIP RX bad desc magic=0x%08x len=%u", desc.magic, desc.len);
        return;
    }

    ctrl = lwip_rx_ctrl();
    pool = lwip_rx_data();

    if (lwip_ring_used(ctrl, LWIP_RX_POOL_SIZE, &used) == 0) {
        ACIPC_LOG("LWIP RX bad ring state size=%u", ctrl->size);
        return;
    }

    if ((uint32_t)desc.len > used) {
        ACIPC_LOG("LWIP RX desc len=%u but used=%u", desc.len, used);
        return;
    }

    pending = ctrl->write - desc.offset;
    if ((pending > ctrl->size) || ((uint32_t)desc.len > pending)) {
        ACIPC_LOG("LWIP RX desc offset=%u len=%u write=%u",
                  desc.offset, desc.len, ctrl->write);
        return;
    }

    gap = desc.offset - ctrl->read;
    if (gap >= ctrl->size) {
        ACIPC_LOG("LWIP RX desc gap=%u read=%u offset=%u",
                  gap, ctrl->read, desc.offset);
        return;
    }

    offset = desc.offset % ctrl->size;
    tail = ctrl->size - offset;

    ACIPC_MEM_BARRIER();

    if ((uint32_t)desc.len <= tail) {
        ptr = pool + offset;
    } else {
        memcpy(g_lwip_rx_linear32, pool + offset, tail);
        memcpy((uint8_t *)g_lwip_rx_linear32 + tail, pool,
               (uint32_t)desc.len - tail);
        ptr = (uint8_t *)g_lwip_rx_linear32;
    }

    if (g_lwip_input_cb != NULL) {
        ret = g_lwip_input_cb(ptr, desc.len);
    } else {
        ret = acipc_lwip_input_indication(ptr, desc.len);
    }

    ctrl->read = desc.offset + desc.len;
    ACIPC_MEM_BARRIER();

    /* 本端 RX 有进展说明对端在运行，唤醒本端 TX 重试发送 */
    acipc_lwip_tx_space_give();

    if (ret != 0) {
        ACIPC_LOG("LWIP RX input fail ret=%d len=%u", ret, desc.len);
    }
}

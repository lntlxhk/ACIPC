/*
 * AP -> CP LOG over ACIPC
 *
 * 数据路径：
 *   AP: acipc_log_write() -> LOG 共享 ring -> ACIPC descriptor
 *   CP: ACIPC descriptor -> LOG 共享 ring -> ACIPC_LOG_USB_PRINT()
 *
 * 日志正文不进入 ACIPC 控制 ring；ACIPC 只传 16 字节 descriptor。
 */

#include <stdarg.h>
#include <string.h>
#include "acipc_log.h"
#include "acipc_shm_layout.h"

typedef struct {
    uint16_t len;
    uint16_t seq;
    uint32_t tick;
} acipc_log_record_hdr_t;

static uint32_t g_log_notified_write;
static uint32_t g_log_desc_seq;
static uint32_t g_log_record_seq;

static acipc_log_ring_ctrl_t *log_ctrl(void)
{
    return (acipc_log_ring_ctrl_t *)ACIPC_SHM_PTR(acipc_log_ring_ctrl_t,
                                                  ACIPC_LOG_CTRL_OFFSET);
}

static uint8_t *log_data(void)
{
    return (uint8_t *)ACIPC_SHM_PTR(uint8_t, ACIPC_LOG_DATA_OFFSET);
}

static int log_ring_used(acipc_log_ring_ctrl_t *ctrl, uint32_t *used)
{
    *used = ctrl->write - ctrl->read;
    return ((ctrl->size == ACIPC_LOG_RING_SIZE) && (*used <= ctrl->size)) ? 1 : 0;
}

static void log_ring_write(uint8_t *dst, uint32_t size, uint32_t offset,
                           const uint8_t *src, uint32_t len)
{
    uint32_t tail;

    if ((size == 0u) || (offset >= size) || (len == 0u) || (len > size)) {
        return;
    }

    tail = size - offset;
    if (len <= tail) {
        memcpy(dst + offset, src, len);
    } else {
        memcpy(dst + offset, src, tail);
        memcpy(dst, src + tail, len - tail);
    }
}

static void log_ring_read(uint8_t *dst, const uint8_t *src, uint32_t size,
                          uint32_t offset, uint32_t len)
{
    uint32_t tail;

    if ((size == 0u) || (offset >= size) || (len == 0u) || (len > size)) {
        return;
    }

    tail = size - offset;
    if (len <= tail) {
        memcpy(dst, src + offset, len);
    } else {
        memcpy(dst, src + offset, tail);
        memcpy(dst + tail, src, len - tail);
    }
}

static int acipc_log_map_send_ret(int ret)
{
    if (ret == ACIPC_OK) {
        return ACIPC_LOG_OK;
    }
    if (ret == ACIPC_ERR_FULL) {
        return ACIPC_LOG_ERR_FULL;
    }
    return ACIPC_LOG_ERR_SEND;
}

static int acipc_log_flush_pending(void)
{
#if (ACIPC_LOCAL_CORE != 0)
    return ACIPC_LOG_ERR_NOT_AP;
#else
    acipc_log_ring_ctrl_t *ctrl;
    acipc_buf_desc_t desc;
    uint32_t pending;
    uint32_t flush_bytes;
    int ret;

    ctrl = log_ctrl();
    if (ctrl->size != ACIPC_LOG_RING_SIZE) {
        return ACIPC_LOG_ERR_PARAM;
    }

    pending = ctrl->write - g_log_notified_write;
    if (pending > ctrl->size) {
        /* notified 指针落后超过整环，认为索引已失配；重新同步，不通知旧数据。 */
        g_log_notified_write = ctrl->write;
        return ACIPC_LOG_OK;
    }
    if (pending == 0u) {
        return ACIPC_LOG_OK;
    }

    /* descriptor.len 是 uint16_t，单次最多通知 0xFF00 字节 */
    flush_bytes = (pending > 0xFF00u) ? 0xFF00u : pending;

    if (acipc_can_send((uint16_t)sizeof(desc)) == 0) {
        return ACIPC_LOG_ERR_FULL;
    }

    desc.magic = ACIPC_BUF_DESC_MAGIC;
    desc.seq = g_log_desc_seq++;
    desc.len = (uint16_t)flush_bytes;
    desc.flags = 0u;
    desc.offset = g_log_notified_write;   /* 绝对写位置，接收端可跳过启动前的旧日志 */
    desc.reserved = 0u;

    ret = acipc_send((uint8_t)ACIPC_SET_LOG,
                     ACIPC_LOG_SUB_DESC,
                     (uint32_t *)&desc,
                     (uint16_t)sizeof(desc));

    if (ret == ACIPC_OK) {
        g_log_notified_write += flush_bytes;
    }

    return acipc_log_map_send_ret(ret);
#endif
}

static void acipc_log_rx_handler(uint8_t set_id,
                                 uint16_t opcode,
                                 uint32_t *data,
                                 uint16_t len)
{
    acipc_buf_desc_t desc;
    acipc_log_ring_ctrl_t *ctrl;
    uint8_t *ring;
    char line[ACIPC_LOG_RECORD_MAX + 1u];
    acipc_log_record_hdr_t hdr;
    uint32_t used;
    uint32_t pending;
    uint32_t gap;
    uint32_t record_total;

    if (set_id != (uint8_t)ACIPC_SET_LOG) {
        return;
    }

    if ((uint8_t)(opcode & 0xFFu) != ACIPC_LOG_SUB_DESC) {
        return;
    }

    if ((data == NULL) || (len != (uint16_t)sizeof(desc))) {
        return;
    }

    memcpy(&desc, data, sizeof(desc));
    if (desc.magic != ACIPC_BUF_DESC_MAGIC) {
        return;
    }

    ctrl = log_ctrl();
    ring = log_data();

    if ((ctrl->size != ACIPC_LOG_RING_SIZE) ||
        (desc.len == 0u) || ((uint32_t)desc.len > ctrl->size)) {
        return;
    }

    pending = ctrl->write - desc.offset;
    if ((pending > ctrl->size) || ((uint32_t)desc.len > pending)) {
        return;
    }

    gap = desc.offset - ctrl->read;
    if (gap >= ctrl->size) {
        return;
    }
    if (gap > 0u) {
        /* CP 后启动：跳过 AP 启动前已经写入、但 CP 没机会接收的旧日志。 */
        ctrl->read = desc.offset;
    }

    ACIPC_MEM_BARRIER();

    for (;;) {
        if (log_ring_used(ctrl, &used) == 0) {
            return;
        }
        if (used < (uint32_t)sizeof(hdr)) {
            break;
        }

        log_ring_read((uint8_t *)&hdr, ring, ctrl->size,
                      ctrl->read % ctrl->size, (uint32_t)sizeof(hdr));

        if ((hdr.len == 0u) || (hdr.len > ACIPC_LOG_RECORD_MAX)) {
            ctrl->read = ctrl->read + sizeof(hdr);
            ACIPC_MEM_BARRIER();
            continue;
        }

        record_total = (uint32_t)sizeof(hdr) + hdr.len;
        if (used < record_total) {
            break;
        }

        log_ring_read((uint8_t *)line, ring, ctrl->size,
                      (ctrl->read + sizeof(hdr)) % ctrl->size, hdr.len);
        line[hdr.len] = '\0';

        ACIPC_LOG_USB_PRINT("%s\r\n", line);

        ctrl->read = ctrl->read + record_total;
        ACIPC_MEM_BARRIER();
    }
}

void acipc_log_init(void)
{
    acipc_log_ring_ctrl_t *ctrl = log_ctrl();

    ctrl->size = ACIPC_LOG_RING_SIZE;

#if (ACIPC_LOCAL_CORE == 0)
    ctrl->write = 0u;
    ctrl->drop = 0u;
    g_log_notified_write = 0u;
    g_log_desc_seq = 0u;
    g_log_record_seq = 0u;
#else
    ctrl->read = 0u;
#endif

    ACIPC_MEM_BARRIER();

    acipc_register_handler((uint8_t)ACIPC_SET_LOG, acipc_log_rx_handler);
}

int acipc_log_write(const char *fmt, ...)
{
#if (ACIPC_LOCAL_CORE != 0)
    (void)fmt;
    return ACIPC_LOG_ERR_NOT_AP;
#else
    acipc_log_ring_ctrl_t *ctrl;
    acipc_log_record_hdr_t hdr;
    char line[ACIPC_LOG_RECORD_MAX + 1u];
    va_list ap;
    uint32_t payload_len;
    uint32_t record_total;
    uint32_t write;
    uint32_t offset;
    uint32_t used;
    int n;

    if (fmt == NULL) {
        return ACIPC_LOG_ERR_PARAM;
    }

    va_start(ap, fmt);
    n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    if (n < 0) {
        return ACIPC_LOG_ERR_PARAM;
    }

    payload_len = (uint32_t)n;
    if (payload_len > ACIPC_LOG_RECORD_MAX) {
        payload_len = ACIPC_LOG_RECORD_MAX;
    }

    record_total = (uint32_t)sizeof(hdr) + payload_len;
    ctrl = log_ctrl();

    if (log_ring_used(ctrl, &used) == 0) {
        ctrl->drop++;
        return ACIPC_LOG_ERR_FULL;
    }

    if (record_total > (ctrl->size - used)) {
        ctrl->drop++;
        return ACIPC_LOG_ERR_FULL;
    }

    write = ctrl->write;
    offset = write % ctrl->size;

    hdr.len = (uint16_t)payload_len;
    hdr.seq = (uint16_t)g_log_record_seq++;
    hdr.tick = 0u;

    log_ring_write(log_data(), ctrl->size, offset,
                   (const uint8_t *)&hdr, (uint32_t)sizeof(hdr));
    log_ring_write(log_data(), ctrl->size,
                   (offset + sizeof(hdr)) % ctrl->size,
                   (const uint8_t *)line, payload_len);

    ACIPC_MEM_BARRIER();
    ctrl->write = write + record_total;
    ACIPC_MEM_BARRIER();

    if ((ctrl->write - g_log_notified_write) >= ACIPC_LOG_FLUSH_BYTES) {
        return acipc_log_flush_pending();
    }

    return ACIPC_LOG_OK;
#endif
}

int acipc_log_flush(void)
{
    return acipc_log_flush_pending();
}

uint32_t acipc_log_get_drop(void)
{
    return log_ctrl()->drop;
}

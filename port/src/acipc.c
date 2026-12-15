#include <string.h>
#include "osa.h"
#include "acipc_port.h"

/* ---------- 硬件寄存器 ----------
 * ISRW : 写 1 通知对端（写后硬件自动清零，不用软件管）
 * ICR  : 写 1 清本端收到的中断（写后硬件自动清零）
 * IIR  : 读本端收到了哪些位；读之前必须先 dummy 写一次锁存
 */
#define REG32(addr)   (*(volatile uint32_t *)(addr))
#define IPC_IIR       REG32(ACIPC_HW_BASE + 0x10u)
#define IPC_ICR       REG32(ACIPC_HW_BASE + 0x0Cu)
#define IPC_ISRW      REG32(ACIPC_HW_BASE + 0x08u)

#define ACIPC_HISR_PRIORITY_RD    2u
#define ACIPC_HISR_PRIORITY_ACK   2u

/* 索引按 word 计数，自然回绕一次 */
#define UPDATE_INDEX(i, words)  (((uint32_t)(i) < (uint32_t)(words)) ? \
                                 (uint32_t)(i) : ((uint32_t)(i) - (uint32_t)(words)))

/* 共享内存可能是上一次启动的残留值，必须归一化到当前 ring 范围 */
static uint16_t acipc_normalize_index(uint32_t index, uint32_t words)
{
    if (words == 0u) {
        return 0u;
    }
    return (uint16_t)(index % words);
}

/* ---------- 状态：全是独立全局变量 ---------- */
static acipc_shared_t    *g_sh;
static volatile uint32_t *g_tx_ring;
static volatile uint32_t *g_rx_ring;
static uint32_t           g_tx_words;
static uint32_t           g_rx_words;

static uint16_t g_tx_write;       /* 我写 tx ring 的位置 */
static uint16_t g_rx_read;        /* 我读 rx ring 的位置 */
static uint16_t g_rx_write;       /* 缓存的 peer_write，仅供日志/坏包恢复 */
static uint16_t g_rx_pending;     /* 有多少条还没解析 */

static uint32_t         g_local_buf[ACIPC_LOCAL_BUF_WORDS];
static acipc_handler_t  g_handlers[ACIPC_NUM_SETID];
static volatile uint8_t g_acipc_ready;
static volatile uint8_t g_ipc_irq_masked;   /* RD ISR 中 mask，RX task 排空后恢复 */

static OS_HISR g_rd_hisr;
static OS_HISR g_ack_hisr;
static void acipc_rd_hisr(void);
static void acipc_ack_hisr(void);

/* ---------- 4 个索引字段取址 ---------- */
static volatile uint32_t *my_write(void)
{
    return (ACIPC_LOCAL_CORE == 0) ? &g_sh->a2b_write : &g_sh->b2a_write;
}
static volatile uint32_t *my_read(void)
{
    return (ACIPC_LOCAL_CORE == 0) ? &g_sh->b2a_read : &g_sh->a2b_read;
}
static volatile uint32_t *peer_write(void)
{
    return (ACIPC_LOCAL_CORE == 0) ? &g_sh->b2a_write : &g_sh->a2b_write;
}
static volatile uint32_t *peer_read(void)
{
    return (ACIPC_LOCAL_CORE == 0) ? &g_sh->a2b_read : &g_sh->b2a_read;
}

/* ---------- 初始化 ---------- */
void acipc_init(void)
{
    uint32_t base = ACIPC_SHM_BASE;

    g_acipc_ready = 0u;
    g_ipc_irq_masked = 0u;

    acipc_bsp_init();
    acipc_bsp_ipc_clk_enable();

    if (ACIPC_LOCAL_CORE == 0) {
        g_tx_ring  = (volatile uint32_t *)base;
        g_rx_ring  = (volatile uint32_t *)(base + ACIPC_RING_A2B_SIZE);
        g_tx_words = ACIPC_RING_A2B_SIZE >> 2;
        g_rx_words = ACIPC_RING_B2A_SIZE >> 2;
    } else {
        g_tx_ring  = (volatile uint32_t *)(base + ACIPC_RING_A2B_SIZE);
        g_rx_ring  = (volatile uint32_t *)base;
        g_tx_words = ACIPC_RING_B2A_SIZE >> 2;
        g_rx_words = ACIPC_RING_A2B_SIZE >> 2;
    }
    g_sh = (acipc_shared_t *)(base + ACIPC_RING_A2B_SIZE + ACIPC_RING_B2A_SIZE);

    memset(g_handlers, 0, sizeof(g_handlers));

    ACIPC_LOG("INIT base=0x%08x tx=0x%08x rx=0x%08x sh=0x%08x tx_words=%u rx_words=%u",
               base, (uint32_t)g_tx_ring, (uint32_t)g_rx_ring,
               (uint32_t)g_sh, g_tx_words, g_rx_words);

    /* 只写自己独占的两个索引；从对端当前位置开始，丢弃启动前残留。
     * 共享内存可能是上一次启动的残留值，必须先归一化到 ring 范围。 */
    {
        uint32_t peer_r_raw = *peer_read();
        uint32_t peer_w_raw = *peer_write();

        g_tx_write = acipc_normalize_index(peer_r_raw, g_tx_words);
        g_rx_write = acipc_normalize_index(peer_w_raw, g_rx_words);
        g_rx_read  = g_rx_write;
        g_rx_pending = 0;
        *my_write() = g_tx_write;
        *my_read()  = g_rx_read;

        ACIPC_LOG("INIT peer_read=%u peer_write=%u -> tx_write=%u rx_write=%u rx_read=%u (normalized)",
                   peer_r_raw, peer_w_raw,
                   g_tx_write, g_rx_write, g_rx_read);
    }

    /* 清掉启动前可能残留的 RD/ACK，避免一上来就进 ISR */
    IPC_ICR = ACIPC_BIT_RD | ACIPC_BIT_ACK;
    ACIPC_LOG("INIT clear ICR, raw IIR=0x%02x", (uint32_t)IPC_IIR);

    if (g_rd_hisr == NULL) {
        OS_Create_HISR(&g_rd_hisr, "ACIPC_RD_HISR",
                       acipc_rd_hisr, ACIPC_HISR_PRIORITY_RD);
    }
    if (g_ack_hisr == NULL) {
        OS_Create_HISR(&g_ack_hisr, "ACIPC_ACK_HISR",
                       acipc_ack_hisr, ACIPC_HISR_PRIORITY_ACK);
    }

    acipc_bsp_irq_enable();
    ACIPC_LOG("INIT done, irq enabled");
}

void acipc_set_ready(void)
{
    g_acipc_ready = 1u;
}

int acipc_is_ready(void)
{
    return (g_acipc_ready != 0u) ? 1 : 0;
}

void acipc_register_handler(uint8_t set_id, acipc_handler_t h)
{
    if (set_id >= ACIPC_NUM_SETID) {
        ACIPC_LOG("REGISTER ERR_PARAM set=%u", set_id);
        return;
    }

    g_handlers[set_id] = h;   /* h 为 NULL 时取消注册 */
}

/* ---------- 发送 ----------
 * 1) 看对端 read 索引，空间够就写
 * 2) 写完数据 -> 更新 write 索引 -> 写 ISRW 发 RD
 * 注意：当前实现假设每个方向只有一个发送任务；多任务并发发送需外部互斥。
 */
int acipc_can_send(uint16_t len)
{
    uint32_t cookie;
    uint32_t total_words;
    uint32_t used;
    uint32_t free_words;
    uint16_t peer_r;

    if (len > ACIPC_MAX_PKG) {
        return 0;
    }

    total_words = (ACIPC_HDR_SIZE + len + 3u) >> 2;
    if ((total_words > ACIPC_LOCAL_BUF_WORDS) ||
        (g_tx_words == 0u) ||
        (total_words >= g_tx_words) ||
        (g_tx_write >= g_tx_words)) {
        return 0;
    }

    cookie = acipc_bsp_crit_enter();

    peer_r = acipc_normalize_index(*peer_read(), g_tx_words);
    if (g_tx_write >= peer_r) {
        used = (uint32_t)(g_tx_write - peer_r);
    } else {
        used = (uint32_t)(g_tx_words - peer_r + g_tx_write);
    }

    if (used > g_tx_words) {
        free_words = 0u;
    } else {
        free_words = g_tx_words - used;
    }

    acipc_bsp_crit_exit(cookie);

    /* 与 acipc_send() 保持同一判据：必须留出至少一个 word 的空隙 */
    return (total_words < free_words) ? 1 : 0;
}

int acipc_send(uint8_t set_id, uint16_t sub_op, uint32_t *data, uint16_t len)
{
    uint32_t cookie;
    uint32_t total_words;
    uint32_t data_words;
    uint32_t used;
    uint32_t start;
    uint32_t pos;
    uint32_t i;
    uint32_t src_i;
    acipc_header_t hdr;
    uint32_t word;
    uint16_t peer_r;

    if (set_id >= ACIPC_NUM_SETID || (len != 0 && data == NULL)) {
        ACIPC_LOG("SEND ERR_PARAM set=%u len=%u data=0x%08x", set_id, len, (uint32_t)data);
        return ACIPC_ERR_PARAM;
    }
    total_words = (ACIPC_HDR_SIZE + len + 3u) >> 2;
    if (total_words > ACIPC_LOCAL_BUF_WORDS || total_words >= g_tx_words) {
        ACIPC_LOG("SEND ERR_TOO_LARGE len=%u words=%u", len, total_words);
        return ACIPC_ERR_TOO_LARGE;
    }

    if (g_tx_write >= g_tx_words) {
        ACIPC_LOG("SEND ERR_PARAM tx_write=%u ring_words=%u", g_tx_write, g_tx_words);
        return ACIPC_ERR_PARAM;
    }

    cookie = acipc_bsp_crit_enter();

    /* 索引按 ring_words 回绕，不能直接做 16-bit/32-bit 混合减法 */
    peer_r = acipc_normalize_index(*peer_read(), g_tx_words);
    if (g_tx_write >= peer_r) {
        used = (uint32_t)(g_tx_write - peer_r);
    } else {
        used = (uint32_t)(g_tx_words - peer_r + g_tx_write);
    }
    if (used + total_words >= g_tx_words) {
        acipc_bsp_crit_exit(cookie);
        ACIPC_LOG("SEND ERR_FULL words=%u used=%u peer_read=%u tx_write=%u ring_words=%u",
                   total_words, used, peer_r, g_tx_write, g_tx_words);
        return ACIPC_ERR_FULL;
    }

    start = g_tx_write;
    acipc_bsp_crit_exit(cookie);
    ACIPC_LOG("SEND set=%u sub=%u len=%u words=%u start=%u used=%u peer_read=%u",
               set_id, sub_op, len, total_words, start, used, peer_r);

    /* 写头 + 数据，跨 ring 尾部拆两段 */
    hdr.opcode = ACIPC_MAKE_OPCODE(set_id, sub_op);
    hdr.length = len;
    memcpy(&word, &hdr, 4);
    pos = start;
    g_tx_ring[pos] = word;
    pos = UPDATE_INDEX(pos + 1u, g_tx_words);

    src_i = 0;
    data_words = total_words - 1u;
    if (data_words > (g_tx_words - pos)) {
        uint32_t first = g_tx_words - pos;
        ACIPC_LOG("SEND wrap pos=%u first=%u words=%u", pos, first, total_words);
        for (i = 0; i < first; i++) {
            g_tx_ring[pos + i] = data[i];
        }
        pos = 0;
        src_i = first;
    }
    for (i = src_i; i < data_words; i++) {
        g_tx_ring[pos + i - src_i] = data[i];
    }

    cookie = acipc_bsp_crit_enter();
    {
        uint16_t old = g_tx_write;
        g_tx_write = (uint16_t)UPDATE_INDEX(g_tx_write + total_words, g_tx_words);
        *my_write() = g_tx_write;      /* 发布索引 */
        ACIPC_LOG("SEND publish tx_write %u -> %u (my_write=0x%08x)",
                   old, g_tx_write, (uint32_t)my_write());
    }
    acipc_bsp_crit_exit(cookie);

    IPC_ISRW = ACIPC_BIT_RD;           /* 敲对端的门 */
    ACIPC_LOG("SEND doorbell RD sent, ISRW=0x%02x", (uint32_t)IPC_ISRW);
    return ACIPC_OK;
}

/* ---------- HISR：RD，只唤醒任务，按共享 peer_write 排空 ---------- */
static void acipc_rd_hisr(void)
{
    uint16_t peer_w = acipc_normalize_index(*peer_write(), g_rx_words);

    ACIPC_LOG("******RD_HISR enter, peer_write=%u rx_read=%u", peer_w, g_rx_read);

    g_rx_write = peer_w;
    g_rx_pending = (g_rx_read != peer_w) ? 1u : 0u;

    /* 即使本轮快照没有数据，也必须让 RX task 跑一次：
     * RD ISR 已 mask IPC IRQ，需要由 RX task 统一恢复。 */
    acipc_bsp_sem_give();
    ACIPC_LOG("******RD_HISR stop, sem give, peer_write=%u rx_read=%u pending=%u mask=%u\r\n",
              peer_w, g_rx_read, g_rx_pending, g_ipc_irq_masked);
}

/* ---------- HISR：ACK，对端收到了我发的数据 ---------- */
static void acipc_ack_hisr(void)
{
    ACIPC_LOG("******ACK_HISR entered");
    /* 极简版不需要在这里推进窗口；ACK 的作用就是让对端知道数据已被取走。
       若以后要"等 ACK 才能发下一条"，在这里置一个标志即可。 */
    ACIPC_LOG("******ACK_HISR stop\r\n");
}

/* ---------- LISR：只清对应 bit 并激活 HISR ---------- */
void acipc_isr(uint32_t InterruptInfo)
{
    uint32_t status;

    ACIPC_LOG("------rx start------%u", InterruptInfo);

    IPC_IIR = 0;                       /* dummy 写：锁存当前中断源 */
    status = IPC_IIR;                  /* 再读才是正确的位 */

    /* 无中断时不打印后续流程，但仍保留外层入口日志，便于确认是否进入 ISR */
    if (status == 0u) {
        ACIPC_LOG("------rx stop------ no source\r\n");
        return;
    }

    ACIPC_LOG("ISR status=0x%02x RD=%d ACK=%d", status,
               (status & ACIPC_BIT_RD) ? 1 : 0,
               (status & ACIPC_BIT_ACK) ? 1 : 0);

    if (status & ACIPC_BIT_RD) {
        /* 满速发送时，若每次 RD 都直接开中断返回，会对端持续敲 RD 造成
         * ISR 风暴，HISR/RX task 得不到运行。这里先 mask IPC IRQ，
         * 由 RX task 排空后统一清 sticky 并恢复。 */
        if (g_ipc_irq_masked == 0u) {
            acipc_bsp_irq_disable();
            g_ipc_irq_masked = 1u;
        }
        IPC_ICR = ACIPC_BIT_RD;        /* 清当前 sticky，避免退出 ISR 后立即重入 */
        ACIPC_LOG("ISR RD: IPC IRQ masked, ICR cleared, activate HISR");
        (void)OS_Activate_HISR(&g_rd_hisr);
    }
    if (status & ACIPC_BIT_ACK) {
        IPC_ICR = ACIPC_BIT_ACK;       /* ACK 不参与流控，仍可在 ISR 中清 */
        ACIPC_LOG("ISR ACK: ICR cleared, activate HISR");
        (void)OS_Activate_HISR(&g_ack_hisr);
    }

    ACIPC_LOG("------rx stop------\r\n");
}

/* ---------- 接收：解析一包 ---------- */
static uint16_t process_one(uint16_t read_index)
{
    uint32_t word;
    uint32_t copy_words;
    uint32_t i;
    uint32_t index1;
    uint32_t index2;
    uint16_t hdr_index = read_index;
    uint8_t  set_id;
    acipc_header_t hdr;

    word = g_rx_ring[read_index];
    memcpy(&hdr, &word, 4);
    read_index = (uint16_t)UPDATE_INDEX(read_index + 1u, g_rx_words);
    ACIPC_LOG("PARSE hdr@%u opcode=0x%04x len=%u -> data@%u",
               hdr_index, hdr.opcode, hdr.length, read_index);

    if (hdr.length > ACIPC_MAX_PKG) {
        ACIPC_LOG("PARSE BAD len=%u, skip to rx_write=%u", hdr.length, g_rx_write);
        return g_rx_write;             /* 坏包：跳到写指针，丢弃积压 */
    }

    copy_words = (hdr.length + 3u) >> 2;
    if (copy_words > (g_rx_words - read_index)) {
        ACIPC_LOG("PARSE wrap data copy_words=%u read_index=%u", copy_words, read_index);
        index1 = g_rx_words - read_index;
        index2 = copy_words - index1;
        for (i = 0; i < index1; i++) {
            g_local_buf[i] = g_rx_ring[read_index + i];
        }
        for (i = 0; i < index2; i++) {
            g_local_buf[index1 + i] = g_rx_ring[i];
        }
        read_index = (uint16_t)index2;
    } else {
        for (i = 0; i < copy_words; i++) {
            g_local_buf[i] = g_rx_ring[read_index + i];
        }
        read_index = (uint16_t)UPDATE_INDEX(read_index + copy_words, g_rx_words);
    }

    set_id = (uint8_t)ACIPC_GET_SETID(hdr.opcode);
    if (set_id < ACIPC_NUM_SETID && g_handlers[set_id] != NULL) {
        ACIPC_LOG("PARSE dispatch set=%u len=%u -> handler", set_id, hdr.length);
        g_handlers[set_id](set_id, hdr.opcode, g_local_buf, hdr.length);
    } else {
        ACIPC_LOG("PARSE no handler for set=%u (num=%u), drop",
                   set_id, ACIPC_NUM_SETID);
    }
    return read_index;
}

static void drain_rx(void)
{
    uint32_t guard = 0;
    uint16_t old_read = g_rx_read;
    uint16_t peer_w;

    peer_w = acipc_normalize_index(*peer_write(), g_rx_words);
    g_rx_write = peer_w;

    while (g_rx_read != peer_w && guard < 1024u) {
        g_rx_read = process_one(g_rx_read);
        guard++;
    }

    {
        uint32_t cookie = acipc_bsp_crit_enter();
        g_rx_pending = (g_rx_read != peer_w) ? 1u : 0u;
        acipc_bsp_crit_exit(cookie);
    }

    *my_read() = g_rx_read;            /* 回写读索引：给对端释放空间 */
    if (guard > 0u) {
        IPC_ISRW = ACIPC_BIT_ACK;      /* 本轮数据已取走，统一回 ACK */
        ACIPC_LOG("======DRAIN processed=%u read %u -> %u, peer_write=%u, ACK sent\r\n",
                   guard, old_read, g_rx_read, peer_w);
    }
}

void acipc_rx_task(void)
{
    ACIPC_LOG("RX_TASK started");
    for (;;) {
        acipc_bsp_sem_take();
        ACIPC_LOG("======RX_TASK wake: read=%u write=%u pending=%u",
                   g_rx_read, g_rx_write, g_rx_pending);

        do {
            drain_rx();                /* 排空后复查，防止 doorbell 合并丢唤醒 */
        } while (g_rx_read != acipc_normalize_index(*peer_write(), g_rx_words));

        if (g_ipc_irq_masked != 0u) {
            uint16_t peer_w_after = acipc_normalize_index(*peer_write(), g_rx_words);

            if (g_rx_read != peer_w_after) {
                /* 排空期间又来了新数据：不清 RD sticky，开中断后会再次进 ISR；
                 * 同时再给一次信号量，避免 doorbell 合并导致 RX task 不跑。 */
                acipc_bsp_sem_give();
            } else {
                /* 所有 doorbell 对应的数据都已取走，清掉 mask 期间累积的 sticky */
                IPC_ICR = ACIPC_BIT_RD;

                /* 清 ICR 后必须复查：对端可能刚好在我们清 ICR 前写完新数据并敲了 ISRW，
                 * 这次 doorbell 会被上面的 ICR 写操作一并清掉。若发现新数据，
                 * 必须再 sem_give，由 RX task 自己把这包取走。 */
                peer_w_after = acipc_normalize_index(*peer_write(), g_rx_words);
                if (g_rx_read != peer_w_after) {
                    acipc_bsp_sem_give();
                }
            }

            g_ipc_irq_masked = 0u;
            acipc_bsp_irq_enable();

            ACIPC_LOG("======RX_TASK IPC IRQ resumed, read=%u peer_write=%u\r\n",
                      g_rx_read, peer_w_after);
        }
    }
}

/*
 * ACIPC 自动化测试（A7 / R5 两端编译同一份文件）
 *
 * 编译：
 *   测试目标统一编译 acipc.c + acipc_bsp.c + acipc_lwip.c + acipc_log.c + acipc_test.c。
 *   BSP 相关实现全部在 acipc_bsp.c，本文件只做测试 task 和校验。
 *   A7: -DACIPC_LOCAL_CORE=0
 *   R5: -DACIPC_LOCAL_CORE=1
 *
 * 调用：
 *   平台初始化时调一次 acipc_test_init()，之后全自动，无需人工干预。
 *
 * 运行方式：
 *   普通模式两端周期发包，满速模式两端连续发包；
 *   handler 里校验对端发来的包；
 *   固定使用真实 IPC IRQ，需在 acipc_bsp.c 的 acipc_bsp_irq_enable() 里
 *   把 IPC IRQ 绑到 acipc_isr 并使能，并在 acipc_bsp_irq_disable() 里 mask 本核 IPC IRQ；
 *   ISR 原型为 void acipc_isr(uint32_t InterruptInfo)，入口会打印 InterruptInfo。
 *
 * 打印：与驱动共用 acipc_port.h 的日志宏，默认 printf；
 *       用 -DACIPC_LOG_PRINT=mcu_uart_printf 改打印函数，
 *       -DACIPC_DEBUG=0 关掉驱动/逐包日志，但 ACIPC_LOG_STAT 的速率统计仍会输出。
 */
#include "osa.h"
#include "acipc_test_config.h"
#include "acipc_port.h"
#include "acipc_lwip.h"
#include "acipc_log.h"

/* ---------- 可配置参数 ----------
 * 统一在 acipc_test_config.h 中配置，由 acipc_port.h 引入。
 */

#define ACIPC_TEST_PAYLOAD_BYTES     (ACIPC_TEST_PAYLOAD_WORDS << 2)

#define ACIPC_TEST_MAGIC             0xAC1C7000u
#define ACIPC_TEST_PATTERN_BASE      0xA5A50000u

/* ---------- 状态：全是独立变量 ---------- */
static OSATaskRef  g_test_rx_task;
static OSATaskRef  g_test_tx_task;

static uint8_t g_test_rx_stack[ACIPC_TEST_STACK_SIZE];
static uint8_t g_test_tx_stack[ACIPC_TEST_STACK_SIZE];

static volatile uint32_t g_tx_seq;             /* 本端发送序号 */
static volatile uint32_t g_tx_ok;              /* 发送成功包数 */
static volatile uint32_t g_tx_full;            /* ring 满次数 */
static volatile uint64_t g_tx_bytes;           /* 累计发送字节数（64 位，避免溢出） */
static uint32_t g_tx_yield_pkts;               /* 满速模式下 TX 连续发送计数 */

static volatile uint32_t g_recv_ok;            /* 校验通过包数 */
static volatile uint64_t g_recv_bytes;         /* 累计接收字节数（64 位，避免溢出） */
static volatile uint32_t g_recv_bad_len;       /* 长度错误 */
static volatile uint32_t g_recv_bad_magic;     /* 魔数错误 */
static volatile uint32_t g_recv_bad_sender;    /* 收到自己发的包 */
static volatile uint32_t g_recv_bad_data;      /* payload 图案错误 */
static volatile uint32_t g_send_fail;          /* 非 ring full 的发送失败 */

static uint32_t g_last_stat_tick;
static uint32_t g_last_tx_ok;
static uint32_t g_last_tx_full;
static uint64_t g_last_tx_bytes;
static uint32_t g_last_recv_ok;
static uint64_t g_last_recv_bytes;
static uint32_t g_last_send_fail;

/* =========================================================
 * 一、收包校验 handler（注册到 LWIP set）
 * ========================================================= */
static void acipc_test_handler(uint8_t set_id, uint16_t opcode,
                               uint32_t *data, uint16_t len)
{
    uint32_t words = (uint32_t)len >> 2;
#if ACIPC_TEST_CHECK_PATTERN && !ACIPC_LWIP_TEST_SKIP_COPY
    uint32_t i;
#endif

    (void)set_id;
    (void)opcode;

#if ACIPC_LWIP_TEST_SKIP_COPY
    /* 跳过 payload 拷贝时只看 descriptor，不读取 payload 内容。 */
    (void)data;
    (void)words;
    g_recv_ok++;
    g_recv_bytes += len;
#else
    /* payload 布局：
     * [0]=magic  [1]=序号  [2]=发送端 core  [3]=时间戳  [4..]=固定图案 */
    if (words < 5u) {
        g_recv_bad_len++;
        ACIPC_LOG("TEST RX BAD_LEN words=%u (expect>=5)", words);
        return;
    }
    if (data[0] != ACIPC_TEST_MAGIC) {
        g_recv_bad_magic++;
        ACIPC_LOG("TEST RX BAD_MAGIC got=0x%08x expect=0x%08x",
                         data[0], ACIPC_TEST_MAGIC);
        return;
    }
    if (data[2] == (uint32_t)ACIPC_LOCAL_CORE) {
        g_recv_bad_sender++;
        ACIPC_LOG("TEST RX BAD_SENDER got core=%u (self=%d)",
                         data[2], ACIPC_LOCAL_CORE);
        return;
    }
#if ACIPC_TEST_CHECK_PATTERN && !ACIPC_LWIP_TEST_SKIP_COPY
    for (i = 4u; i < words; i++) {
        if (data[i] != (ACIPC_TEST_PATTERN_BASE + i)) {
            g_recv_bad_data++;
            ACIPC_LOG("TEST RX BAD_DATA idx=%u got=0x%08x expect=0x%08x",
                             i, data[i], ACIPC_TEST_PATTERN_BASE + i);
            return;
        }
    }
#endif

    g_recv_ok++;
    g_recv_bytes += len;

#if ACIPC_TEST_VERBOSE
    ACIPC_LOG("TEST RX OK   from_core=%u seq=%u len=%u (ok=%u)",
                     data[2], data[1], len, g_recv_ok);
    if ((g_recv_ok % ACIPC_TEST_REPORT_PKTS) == 0u) {
        ACIPC_LOG("TEST STAT ok=%u bad(len=%u magic=%u self=%u data=%u) send_fail=%u",
                         g_recv_ok, g_recv_bad_len, g_recv_bad_magic,
                         g_recv_bad_sender, g_recv_bad_data, g_send_fail);
    }
#endif
#endif
}

static int acipc_test_lwip_input_cb(uint8_t *data, uint16_t len)
{
    acipc_test_handler(ACIPC_LWIP_SET_ID,
                       ACIPC_MAKE_OPCODE(ACIPC_LWIP_SET_ID, 0u),
                       (uint32_t *)data,
                       len);
    return 0;
}

static void acipc_test_reset_stat_baseline(uint32_t tick)
{
    g_last_stat_tick  = tick;
    g_last_tx_ok      = g_tx_ok;
    g_last_tx_full    = g_tx_full;
    g_last_tx_bytes   = g_tx_bytes;
    g_last_recv_ok    = g_recv_ok;
    g_last_recv_bytes = g_recv_bytes;
    g_last_send_fail  = g_send_fail;
}

static void acipc_test_report_rates(uint32_t now)
{
    uint32_t elapsed_ticks;
    uint32_t tx_pkts;
    uint32_t tx_full;
    uint32_t tx_fail;
    uint32_t rx_pkts;
    uint64_t tx_bytes64;
    uint64_t rx_bytes64;
    uint32_t tx_total_mb;
    uint32_t rx_total_mb;
    uint32_t tx_win_kb;
    uint32_t rx_win_kb;
    uint32_t tx_pps;
    uint32_t rx_pps;
    uint32_t tx_mb_s;
    uint32_t rx_mb_s;
    uint32_t tx_kbps;
    uint32_t rx_kbps;
    uint32_t bad_total;

    if ((g_last_stat_tick == 0u) || (now <= g_last_stat_tick)) {
        acipc_test_reset_stat_baseline(now);
        return;
    }

    elapsed_ticks = now - g_last_stat_tick;
    if (elapsed_ticks < ACIPC_TEST_REPORT_TICKS) {
        return;
    }

    tx_pkts    = g_tx_ok - g_last_tx_ok;
    tx_full    = g_tx_full - g_last_tx_full;
    tx_fail    = g_send_fail - g_last_send_fail;
    rx_pkts    = g_recv_ok - g_last_recv_ok;
    tx_bytes64 = g_tx_bytes - g_last_tx_bytes;
    rx_bytes64 = g_recv_bytes - g_last_recv_bytes;

    /* 累计量按 MB、窗口量按 KB 打印，避免 32 位字节数溢出后显示错误 */
    tx_total_mb = (uint32_t)(g_tx_bytes >> 20);
    rx_total_mb = (uint32_t)(g_recv_bytes >> 20);
    tx_win_kb   = (uint32_t)(tx_bytes64 >> 10);
    rx_win_kb   = (uint32_t)(rx_bytes64 >> 10);

    tx_pps = (uint32_t)(((uint64_t)tx_pkts * ACIPC_TEST_TICKS_PER_SEC) / elapsed_ticks);
    rx_pps = (uint32_t)(((uint64_t)rx_pkts * ACIPC_TEST_TICKS_PER_SEC) / elapsed_ticks);

    tx_mb_s = (uint32_t)((tx_bytes64 * ACIPC_TEST_TICKS_PER_SEC) /
                         elapsed_ticks / (1024u * 1024u));
    rx_mb_s = (uint32_t)((rx_bytes64 * ACIPC_TEST_TICKS_PER_SEC) /
                         elapsed_ticks / (1024u * 1024u));

    tx_kbps = (uint32_t)((tx_bytes64 * 8u * ACIPC_TEST_TICKS_PER_SEC) /
                         elapsed_ticks / 1000u);
    rx_kbps = (uint32_t)((rx_bytes64 * 8u * ACIPC_TEST_TICKS_PER_SEC) /
                         elapsed_ticks / 1000u);

    bad_total = g_recv_bad_len + g_recv_bad_magic +
                g_recv_bad_sender + g_recv_bad_data;

    ACIPC_LOG_STAT("TX total=%u pkts/%u MB, win=%u ticks pkts=%u %u KB full=%u fail=%u pps=%u %u MB/s %u kbps",
                    g_tx_ok, tx_total_mb, elapsed_ticks,
                    tx_pkts, tx_win_kb, tx_full, tx_fail,
                    tx_pps, tx_mb_s, tx_kbps);

    ACIPC_LOG_STAT("RX total=%u pkts/%u MB, win=%u ticks pkts=%u %u KB pps=%u %u MB/s %u kbps bad=%u log_drop=%u",
                    g_recv_ok, rx_total_mb, elapsed_ticks,
                    rx_pkts, rx_win_kb, rx_pps, rx_mb_s, rx_kbps,
                    bad_total, acipc_log_get_drop());

#if ACIPC_TEST_LOG_TO_CP
    ACIPC_LOG_TO_CP("STAT tx=%u/%uKB rx=%u/%uKB full=%u bad=%u log_drop=%u",
                    tx_pkts, tx_win_kb, rx_pkts, rx_win_kb,
                    tx_full, bad_total, acipc_log_get_drop());
    (void)acipc_log_flush();
#endif

    g_last_stat_tick  = now;
    g_last_tx_ok      = g_tx_ok;
    g_last_tx_full    = g_tx_full;
    g_last_tx_bytes   = g_tx_bytes;
    g_last_recv_ok    = g_recv_ok;
    g_last_recv_bytes = g_recv_bytes;
    g_last_send_fail  = g_send_fail;
}

/* =========================================================
 * 二、两个 task
 * ========================================================= */

/* 接收任务：驱动里已实现完整排空逻辑，这里只做入口包装 */
static void acipc_test_rx_entry(void *arg)
{
    (void)arg;
    acipc_rx_task();                   /* 永不返回 */
}

/* 发送任务：普通模式周期发包；满速模式连续发包并周期性输出速率 */
static void acipc_test_tx_entry(void *arg)
{
    uint32_t buf[ACIPC_TEST_PAYLOAD_WORDS];
#if ACIPC_TEST_CHECK_PATTERN && !ACIPC_LWIP_TEST_SKIP_COPY
    uint32_t i;
#endif
    uint32_t now_tick;
    uint32_t payload_bytes = ACIPC_TEST_PAYLOAD_BYTES;
    int ret;

    (void)arg;
    for (;;) {
        now_tick = OSAGetTicks();
        acipc_test_report_rates(now_tick);

        /* 业务层用法：先确认 ready，再确认当前能否发送，不能发送就不调用发送接口 */
        if (acipc_is_ready() == 0) {
            OSATaskSleep(ACIPC_TEST_FULL_RETRY_TICKS);
            continue;
        }

        if (acipc_lwip_can_send((uint16_t)payload_bytes) == 0) {
            /* 对端未启动或 pool/控制 ring 暂时无空间时只计数，不逐次打印。 */
            g_tx_full++;
#if ACIPC_TEST_FULL_SPEED
            /* 阻塞等待 RX 侧通知 pool 空间可能已释放，超时后退避 1 tick 再试；
             * 不忙等、不占 CPU，避免把 RX 的处理时间抢走。 */
            if (acipc_lwip_wait_tx_space(ACIPC_TEST_TX_WAIT_TICKS) != ACIPC_LWIP_OK) {
                OSATaskSleep(ACIPC_TEST_FULL_RETRY_TICKS);
            }
#else
            OSATaskSleep(ACIPC_TEST_FULL_RETRY_TICKS);
#endif
            continue;
        }

#if ACIPC_TEST_VERBOSE
        ACIPC_LOG("****** tx start ******");
#endif

        buf[0] = ACIPC_TEST_MAGIC;
        buf[1] = g_tx_seq++;
        buf[2] = (uint32_t)ACIPC_LOCAL_CORE;
        buf[3] = now_tick;
#if ACIPC_TEST_CHECK_PATTERN && !ACIPC_LWIP_TEST_SKIP_COPY
        for (i = 4u; i < ACIPC_TEST_PAYLOAD_WORDS; i++) {
            buf[i] = ACIPC_TEST_PATTERN_BASE + i;
        }
#endif

#if ACIPC_LWIP_TEST_SKIP_COPY
        ret = acipc_lwip_send_no_copy((uint16_t)payload_bytes);
#else
        ret = acipc_lwip_send((const uint8_t *)buf,
                              (uint16_t)payload_bytes);
#endif

        if (ret == ACIPC_LWIP_OK) {
            g_tx_ok++;
            g_tx_bytes += payload_bytes;
#if ACIPC_TEST_VERBOSE
            ACIPC_LOG("TEST TX OK   seq=%u len=%u tick=%u",
                             buf[1], payload_bytes, buf[3]);
#endif
        } else if (ret == ACIPC_LWIP_ERR_FULL) {
            g_tx_full++;
        } else {
            g_send_fail++;
#if ACIPC_TEST_VERBOSE
            ACIPC_LOG("TEST TX FAIL seq=%u ret=%d fail=%u",
                             buf[1], ret, g_send_fail);
#endif
        }

#if ACIPC_TEST_FULL_SPEED
        /* 即使 pool 一直有空间，也定期让出一次，避免 TX task 独占 CPU 导致 RX task 饿死 */
        if (ret == ACIPC_LWIP_OK) {
            g_tx_yield_pkts++;
            if (g_tx_yield_pkts >= ACIPC_TEST_TX_YIELD_PKTS) {
                g_tx_yield_pkts = 0u;
                OSATaskSleep(1u);
            }
        }
#endif

#if ACIPC_TEST_VERBOSE
        ACIPC_LOG("****** tx stop ******\r\n");
#endif

#if ACIPC_TEST_FULL_SPEED
        if (ret != ACIPC_LWIP_OK) {
            OSATaskSleep(ACIPC_TEST_FULL_RETRY_TICKS);
        }
#else
        OSATaskSleep(ACIPC_TEST_SEND_TICKS);
#endif
    }
}

/* =========================================================
 * 三、入口：平台初始化时调用一次
 * ========================================================= */
void acipc_test_init(void)
{
    OSA_STATUS st;

    ACIPC_LOG("TEST INIT begin payload=%u words",
                     ACIPC_TEST_PAYLOAD_WORDS);

    ACIPC_LOG_STAT("INIT full_speed=%d payload_words=%u payload_bytes=%u report_ticks=%u ticks_per_sec=%u rx_prio=%u tx_prio=%u",
                    (int)ACIPC_TEST_FULL_SPEED,
                    (uint32_t)ACIPC_TEST_PAYLOAD_WORDS,
                    (uint32_t)ACIPC_TEST_PAYLOAD_BYTES,
                    (uint32_t)ACIPC_TEST_REPORT_TICKS,
                    (uint32_t)ACIPC_TEST_TICKS_PER_SEC,
                    (uint32_t)ACIPC_TEST_RX_PRIO,
                    (uint32_t)ACIPC_TEST_TX_PRIO);

    acipc_init();
    acipc_lwip_init();
    acipc_log_init();
    acipc_lwip_set_input_cb(acipc_test_lwip_input_cb);

    st = OSATaskCreate(&g_test_rx_task, g_test_rx_stack,
                       ACIPC_TEST_STACK_SIZE, (uint8_t)ACIPC_TEST_RX_PRIO,
                       "ACIPC_RX", acipc_test_rx_entry, NULL);
    ACIPC_LOG("TEST INIT RX task create st=%d", (int)st);

    st = OSATaskCreate(&g_test_tx_task, g_test_tx_stack,
                       ACIPC_TEST_STACK_SIZE, (uint8_t)ACIPC_TEST_TX_PRIO,
                       "ACIPC_TX", acipc_test_tx_entry, NULL);
    ACIPC_LOG("TEST INIT TX task create st=%d", (int)st);

    acipc_test_reset_stat_baseline(OSAGetTicks());
    acipc_set_ready();
    ACIPC_LOG("TEST INIT done, auto test running");
}

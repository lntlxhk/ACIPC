/*
 * 共享内存极简验证：适配当前 480KB 布局，消除读写竞态。
 *
 * 默认测试 ACIPC 核心之后的业务模块区：
 *   SHMTEST_BASE = ACIPC_SHM_BASE + ACIPC_MODULE_AREA_OFFSET
 *   SHMTEST_SIZE = ACIPC_MODULE_AREA_SIZE = 384KB
 * 这样不会踩到 ACIPC 控制 ring/索引头的前 96KB。
 * 该测试不能与 acipc_test / LWIP / LOG 同时运行。
 *
 * 布局：
 *   done[0]  @ word0  core0 写完自己半区后发布轮次 n
 *   done[1]  @ word1  core1 写完自己半区后发布轮次 n
 *   ack[0]   @ word2  core1 校验 core0 数据后回复轮次 n
 *   ack[1]   @ word3  core0 校验 core1 数据后回复轮次 n
 *   ready[0] @ word4  core0 完成本端清零后置 READY_MAGIC
 *   ready[1] @ word5  core1 完成本端清零后置 READY_MAGIC
 *   半区0    @ word6        core0 写，core1 读
 *   半区1    @ word6+半区大小 core1 写，core0 读
 *
 * 初始化：AP/CP 启动时间不同，两端不能各自整块清零，否则晚启动的一端
 *   会把早启动一端已经写完的数据清掉。现在每端只清零自己拥有的区域：
 *   done[me] / ack[peer] / ready[me] / 自己半区；清完置 ready[me]，
 *   task 等 ready[peer]==MAGIC 后才开始握手。
 *
 * 握序：
 *   1) 本端写自己半区 -> done[me]=n 通知对端来读
 *   2) 对端读 done[me] 两次一致且 ==n 后校验数据 -> ack[me]=n
 *   3) 本端看到 ack[me]==n 后，才允许写下一轮 n+1
 * 即对端写完后必须等我 ack，它才会继续写新内容。
 *
 * A7: -DACIPC_LOCAL_CORE=0   R5: -DACIPC_LOCAL_CORE=1
 * 平台初始化调一次 acipc_shm_test_init() 即可。
 * 日志统一走 ACIPC_LOG（定义在 acipc_port.h）。
 */
#include <stdio.h>
#include <stdint.h>
#include "osa.h"
#include "acipc_port.h"
#include "acipc_shm_layout.h"

/* 默认避开 ACIPC 核心 96KB；如要测整块 480KB，把这里改成 ACIPC_SHM_BASE / ACIPC_SHM_SIZE。 */
#define SHMTEST_BASE     (ACIPC_SHM_BASE + ACIPC_MODULE_AREA_OFFSET)
#define SHMTEST_SIZE     ACIPC_MODULE_AREA_SIZE
#define N_WORDS          (SHMTEST_SIZE / 4u)
#define DONE_OFF         0u                    /* done[0], done[1] */
#define ACK_OFF          2u                    /* ack[0], ack[1] */
#define READY_OFF        4u                    /* ready[0], ready[1] */
#define DATA_OFF         6u                    /* 两个半区从 word6 开始 */
#define HALF_WORDS       ((N_WORDS - DATA_OFF) / 2u)
#define SLOT0_BASE       (DATA_OFF)
#define SLOT1_BASE       (DATA_OFF + HALF_WORDS)
#define SHM_READY_MAGIC  0x52414459u           /* 'RDY' */
#define SHM_SKIP_REPORT  10u                   /* wait 10 次才打印一次，避免刷屏 */

typedef char shmtest_size_check[(N_WORDS > DATA_OFF) ? 1 : -1];

static volatile uint32_t *mem = (volatile uint32_t *)SHMTEST_BASE;

static OSATaskRef g_task;
static uint8_t    g_stack[2048];

static uint8_t shm_read_stable(volatile uint32_t *p, uint32_t *out)
{
    uint32_t v1 = *p;
    uint32_t v2;

    OSATaskSleep(1u);
    v2 = *p;
    *out = v2;
    return (v1 == v2) ? 1u : 0u;
}

static void shm_wait_slow(uint32_t *skip_cnt, const char *what,
                          uint32_t n, uint32_t val)
{
    (void)what;
    (void)n;
    (void)val;

    (*skip_cnt)++;
    if (*skip_cnt == SHM_SKIP_REPORT) {
        ACIPC_LOG("SHM wait %s n=%u val=%u skip=%u - check peer core/base/task",
                  what, n, val, *skip_cnt);
        *skip_cnt = 0u;
    }
    OSATaskSleep(399u);        /* + read_stable 1tick = 2 秒 */
}

void acipc_shm_test_dump_range(uint32_t word_off, uint32_t word_cnt)
{
    uint32_t i, end;

    if (word_off >= N_WORDS) {
        ACIPC_LOG("SHM DUMP bad off=%u total=%u", word_off, N_WORDS);
        return;
    }

    end = word_off + word_cnt;
    if ((end < word_off) || (end > N_WORDS)) {
        end = N_WORDS;
    }

    ACIPC_LOG("SHM DUMP begin off=%u cnt=%u base=0x%08x total=%u",
              word_off, end - word_off,
              (uint32_t)SHMTEST_BASE, N_WORDS);
    for (i = word_off; i < end; i++) {
        ACIPC_LOG("SHM DUMP w[%05u] +0x%05x = 0x%08x",
                  i, (i << 2), (uint32_t)mem[i]);
    }
    ACIPC_LOG("SHM DUMP end off=%u cnt=%u", word_off, end - word_off);
}

void acipc_shm_test_dump(void)
{
    acipc_shm_test_dump_range(0u, N_WORDS);
}

static void shm_task(void *arg)
{
    uint32_t me = ACIPC_LOCAL_CORE;
    uint32_t peer = 1u - me;
    uint32_t my_done = DONE_OFF + me;
    uint32_t peer_done = DONE_OFF + peer;
    uint32_t my_ack = ACK_OFF + me;       /* 对端回我的 ack */
    uint32_t peer_ack = ACK_OFF + peer;   /* 我回对端的 ack */
    uint32_t peer_ready = READY_OFF + peer;
    uint32_t my_slot = (me == 0u) ? SLOT0_BASE : SLOT1_BASE;
    uint32_t peer_slot = (me == 0u) ? SLOT1_BASE : SLOT0_BASE;
    uint32_t n = 1u;
    uint32_t skip_cnt = 0u;
    uint32_t i, val, err;
    uint8_t stable;

    (void)arg;

    /* 等对端完成本端清零；避免晚启动的一端把早启动一端数据清掉后直接跑 */
    for (;;) {
        stable = shm_read_stable(&mem[peer_ready], &val);
        if (stable && (val == SHM_READY_MAGIC)) {
            break;
        }
        shm_wait_slow(&skip_cnt, "peer ready", 0u, val);
    }
    skip_cnt = 0u;
    ACIPC_LOG("SHM peer ready, start handshake n=1");

    for (;;) {
        /* 1) 写自己半区，写完才发布 done 通知对端 */
        for (i = 0u; i < HALF_WORDS; i++) {
            mem[my_slot + i] = n + i;
        }
        mem[my_done] = n;
        ACIPC_LOG("SHM write done n=%u, wait peer ack", n);

        /* 2) 等对端写完第 n 轮；严格等 n，避免读到旧/新混合数据 */
        for (;;) {
            stable = shm_read_stable(&mem[peer_done], &val);
            if (stable && (val == n)) {
                break;
            }
            shm_wait_slow(&skip_cnt, "peer done", n, val);
        }
        skip_cnt = 0u;

        /* 3) 校验对端数据 */
        err = 0u;
        for (i = 0u; i < HALF_WORDS; i++) {
            if (mem[peer_slot + i] != (n + i)) {
                err++;
            }
        }
        mem[peer_ack] = n;                 /* 回 ack：对端拿到后才会写 n+1 */
        ACIPC_LOG("SHM peer data n=%u err=%u, ack sent", n, err);

        /* 4) 等 ack；只有对端确认我的数据后，我才能进入下一轮 */
        for (;;) {
            stable = shm_read_stable(&mem[my_ack], &val);
            if (stable && (val == n)) {
                break;
            }
            shm_wait_slow(&skip_cnt, "peer ack", n, val);
        }
        skip_cnt = 0u;

        ACIPC_LOG("SHM ack received n=%u, continue", n);
        n++;
        OSATaskSleep(399u);                /* 保持 2 秒周期 */
    }
}

void acipc_shm_test_init(void)
{
    uint32_t i;
    uint32_t me = ACIPC_LOCAL_CORE;
    uint32_t peer = 1u - me;
    uint32_t my_done = DONE_OFF + me;
    uint32_t my_ready = READY_OFF + me;
    uint32_t my_ack_to_peer = ACK_OFF + peer;
    uint32_t my_slot = (me == 0u) ? SLOT0_BASE : SLOT1_BASE;

    ACIPC_LOG("SHM INIT begin me=%u base=0x%08x total=%u words (%u bytes)",
              me, (uint32_t)SHMTEST_BASE, N_WORDS, (uint32_t)SHMTEST_SIZE);

    /* 先标未就绪，再只清本端拥有的区域，避免清掉对端已写完的数据 */
    mem[my_ready] = 0u;
    mem[my_done] = 0u;
    mem[my_ack_to_peer] = 0u;
    for (i = 0u; i < HALF_WORDS; i++) {
        mem[my_slot + i] = 0u;
    }

    ACIPC_LOG("SHM INIT zero done me=%u done=%u ack_to_peer=%u ready=%u slot=%u..%u",
              me, my_done, my_ack_to_peer, my_ready,
              my_slot, my_slot + HALF_WORDS - 1u);

    mem[my_ready] = SHM_READY_MAGIC;
    ACIPC_LOG("SHM INIT ready set me=%u magic=0x%08x, create task",
              me, SHM_READY_MAGIC);

    OSATaskCreate(&g_task, g_stack, sizeof(g_stack), 22u,
                  "SHM_TEST", shm_task, NULL);
}

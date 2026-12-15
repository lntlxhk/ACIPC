#ifndef ACIPC_TEST_CONFIG_H
#define ACIPC_TEST_CONFIG_H

/*
 * ACIPC 测试专用配置
 *
 * 只由 acipc_test.c 引入，正式版本不包含本文件。
 * 正式驱动开关在 acipc_build_config.h。
 *
 * 当前按性能测试配置：
 *   满速、跳过 payload 拷贝、跳过图案填充/校验。
 * 做完整数据校验时恢复：
 *   ACIPC_TEST_CHECK_PATTERN=1
 *   ACIPC_LWIP_TEST_SKIP_COPY=0
 */

/* =========================================================
 * 当前测试模式
 * ========================================================= */

/* 0：普通周期测试；1：满速连续测试 */
#ifndef ACIPC_TEST_FULL_SPEED
#define ACIPC_TEST_FULL_SPEED            1
#endif

/* 1：发送端填充、接收端校验 payload 图案；0：两边都跳过 */
#ifndef ACIPC_TEST_CHECK_PATTERN
#define ACIPC_TEST_CHECK_PATTERN         0
#endif

/* 1：跳过发送端 payload memcpy，只测 descriptor/ISR/调度路径 */
#ifndef ACIPC_LWIP_TEST_SKIP_COPY
#define ACIPC_LWIP_TEST_SKIP_COPY        1
#endif

/* =========================================================
 * 测试参数
 * ========================================================= */

#ifndef ACIPC_TEST_STACK_SIZE
#if ACIPC_TEST_FULL_SPEED
#define ACIPC_TEST_STACK_SIZE            (8u * 1024u)
#else
#define ACIPC_TEST_STACK_SIZE            (2u * 1024u)
#endif
#endif

#ifndef ACIPC_TEST_PRIO
#define ACIPC_TEST_PRIO                  22u
#endif

/* RX 优先级高于 TX：满速双向时先保证对端数据被排空，TX 让出 pool 空间 */
#ifndef ACIPC_TEST_RX_PRIO
#if ACIPC_TEST_FULL_SPEED
#define ACIPC_TEST_RX_PRIO               3u
#else
#define ACIPC_TEST_RX_PRIO               ACIPC_TEST_PRIO
#endif
#endif

#ifndef ACIPC_TEST_TX_PRIO
#if ACIPC_TEST_FULL_SPEED
#define ACIPC_TEST_TX_PRIO               4u
#else
#define ACIPC_TEST_TX_PRIO               ACIPC_TEST_PRIO
#endif
#endif

#ifndef ACIPC_TEST_PAYLOAD_WORDS
#if ACIPC_TEST_FULL_SPEED
#define ACIPC_TEST_PAYLOAD_WORDS         1791u   /* 7164 字节 */
#else
#define ACIPC_TEST_PAYLOAD_WORDS         32u     /* 128 字节 */
#endif
#endif

#ifndef ACIPC_TEST_SEND_TICKS
#define ACIPC_TEST_SEND_TICKS            400u    /* 普通模式 2 秒 */
#endif

#ifndef ACIPC_TEST_FULL_RETRY_TICKS
#define ACIPC_TEST_FULL_RETRY_TICKS      1u
#endif

/* TX 连续发送 N 包后让出 1 tick；RX 优先级已高于 TX，这里只做低频兜底，
 * 放大到 4096 避免高频 5ms 睡眠成为吞吐上限 */
#ifndef ACIPC_TEST_TX_YIELD_PKTS
#define ACIPC_TEST_TX_YIELD_PKTS         4096u
#endif

/* 满速模式：TX 等待 RX 通知 pool 空间的最长时间（tick），超时后退避 1 tick 再试 */
#ifndef ACIPC_TEST_TX_WAIT_TICKS
#define ACIPC_TEST_TX_WAIT_TICKS         1u
#endif

#ifndef ACIPC_TEST_TICKS_PER_SEC
#define ACIPC_TEST_TICKS_PER_SEC         200u
#endif

#ifndef ACIPC_TEST_REPORT_TICKS
#define ACIPC_TEST_REPORT_TICKS          ACIPC_TEST_TICKS_PER_SEC
#endif

#ifndef ACIPC_TEST_REPORT_PKTS
#define ACIPC_TEST_REPORT_PKTS           10u
#endif

#ifndef ACIPC_TEST_VERBOSE
#if ACIPC_TEST_FULL_SPEED
#define ACIPC_TEST_VERBOSE               0
#else
#define ACIPC_TEST_VERBOSE               1
#endif
#endif

#ifndef ACIPC_TEST_LOG_TO_CP
#define ACIPC_TEST_LOG_TO_CP             1
#endif

#endif /* ACIPC_TEST_CONFIG_H */

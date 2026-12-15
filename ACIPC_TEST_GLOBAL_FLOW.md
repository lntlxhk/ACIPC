# ACIPC 自动化测试流程说明

> 适用范围：当前 `ACIPC/port` 下的 `acipc.c`、`acipc_bsp.c`、`acipc_lwip.c`、`acipc_log.c`、`acipc_test.c` 及对应头文件。  
> 本文描述的是当前“ LWIP 共享 buffer + ACIPC descriptor ”版本的 `acipc_test` 流程，可直接导入飞书文档。  
> 更新时间：2026-12-14

---

## 1. 一句话总览

`acipc_test` 在 AP/CP 两端各创建一个 TX task 和一个 RX task：

- TX task 通过 `acipc_lwip_send()` 把测试 payload 写入 LWIP 共享 pool，再通过 ACIPC 发送 16 字节 descriptor。
- RX task 被 IPC doorbell 唤醒后，从 ACIPC 控制 ring 解析 descriptor，再从共享 pool 取回 payload，调用测试 callback 做校验。
- 周期统计通过 `ACIPC_LOG_STAT` 本地打印；AP 侧还可通过 LOG 通道把统计送到 CP USB 打印。

当前版本的核心思想是：

```text
ACIPC 控制 ring 只传 descriptor；
LWIP payload 放在自己的共享 pool；
LOG 正文放在 LOG ring；
大块业务数据不再直接塞进 ACIPC 控制 ring。
```

---

## 2. 编译与运行方式

### 2.1 两端共同编译文件

测试参数统一放在：

```text
port/inc/acipc_test_config.h
```

由 `acipc_port.h` 统一引入，编译脚本不需要再逐个添加 `-D`。

AP 和 CP 都使用同一份源码，通过 `ACIPC_LOCAL_CORE` 区分角色：

```text
AP / A7 / core0 : -DACIPC_LOCAL_CORE=0
CP / R5 / core1 : -DACIPC_LOCAL_CORE=1
```

建议两端都编译：

```text
acipc.c
acipc_bsp.c
acipc_lwip.c
acipc_log.c
acipc_test.c
```

其中 `acipc_log.c` 两端都需要：

- AP 侧负责写 LOG ring 并发送 LOG descriptor。
- CP 侧负责接收 LOG descriptor，把 LOG 内容通过 `ACIPC_LOG_USB_PRINT()` 打印到 USB/PC。

### 2.2 平台入口

平台初始化时调用一次：

```c
acipc_test_init();
```

之后测试自动运行，无需人工干预。

### 2.3 满速测试配置

直接在 `acipc_test_config.h` 中设置：

```text
ACIPC_TEST_FULL_SPEED      1
ACIPC_DEBUG                0
IRQTEST_REG_TRACE          0
ACIPC_TEST_TX_YIELD_PKTS   256
ACIPC_TEST_CHECK_PATTERN   0
ACIPC_LWIP_TEST_SKIP_COPY  1
```

如果 CP 侧 USB 打印函数不是 `printf`，仍需在平台编译配置中指定：

```text
-DACIPC_LOG_USB_PRINT=mcu_uart_printf
```

---

## 3. 关键配置宏

| 宏 | 当前值 | 含义 |
|---|---:|---|
| `ACIPC_TEST_FULL_SPEED` | `1` | 0：普通周期发包；1：满速连续发包 |
| `ACIPC_TEST_PAYLOAD_WORDS` | 普通 `32`，满速 `1791` | payload word 数；普通 128B，满速约 7164B |
| `ACIPC_TEST_STACK_SIZE` | 普通 `2KB`，满速 `8KB` | TX/RX task 栈大小 |
| `ACIPC_TEST_PRIO` | `22` | 普通模式 task 优先级 |
| `ACIPC_TEST_RX_PRIO` | 满速 `4` | 满速 RX task 优先级 |
| `ACIPC_TEST_TX_PRIO` | 满速 `4` | 满速 TX task 优先级 |
| `ACIPC_TEST_SEND_TICKS` | `400` | 普通模式发包周期 |
| `ACIPC_TEST_FULL_RETRY_TICKS` | `1` | 满速模式 full/not ready 时让出 tick |
| `ACIPC_TEST_TX_YIELD_PKTS` | `256` | 满速模式每成功发送 N 包 sleep 1 tick |
| `ACIPC_TEST_TICKS_PER_SEC` | `200` | 系统 tick 频率 |
| `ACIPC_TEST_REPORT_TICKS` | `200` | 速率统计周期，默认约 1 秒 |
| `ACIPC_TEST_VERBOSE` | 普通 `1`，满速 `0` | 是否打印逐包日志 |
| `ACIPC_TEST_LOG_TO_CP` | `1` | 周期统计是否通过 LOG 通道送到 CP USB |
| `ACIPC_TEST_CHECK_PATTERN` | `0` | 1=发送端填充、接收端校验 payload 图案；0=两边都跳过 |
| `ACIPC_LWIP_TEST_SKIP_COPY` | `1` | 1=发送端跳过 payload memcpy，只测 descriptor/ISR/调度路径 |
| `ACIPC_DEBUG` | `0` | 驱动调试日志开关 |
| `IRQTEST_REG_TRACE` | `0` | 寄存器读写跟踪开关 |

满速模式 RX=4、TX=4，收发任务使用相同优先级，避免任一方向长期抢占另一个方向。若平台需要不同的调度策略，可通过编译宏覆盖。

---

## 4. 共享内存布局

当前共享内存大小为 `480KB`，起始地址默认：

```text
ACIPC_SHM_BASE = 0x07E08000
```

总体布局：

```text
0x07E08000
├── ACIPC A→B control ring       16KB
├── ACIPC B→A control ring       80KB - 16B
├── ACIPC index header           16B
├── LWIP A→C ctrl                16B
├── LWIP A→C pool                100KB
├── LWIP C→A ctrl                16B
├── LWIP C→A pool                100KB
├── LOG A→C ctrl                 16B
├── LOG A→C ring                 128KB
└── reserve                      约 56KB
0x07E80000
```

方向说明：

```text
A2C = AP(core0) -> CP(core1)
C2A = CP(core1) -> AP(core0)
```

本机 TX/RX pool 映射：

| 本端 | TX pool | RX pool |
|---|---|---|
| AP / core0 | A→C 100KB | C→A 100KB |
| CP / core1 | C→A 100KB | A→C 100KB |

---

## 5. 初始化流程

### 5.1 `acipc_test_init()` 调用链

```text
acipc_test_init()
  |
  +-- acipc_init()
  |     +-- BSP 初始化和 IPC 时钟使能
  |     +-- 设置 g_tx_ring / g_rx_ring / g_tx_words / g_rx_words
  |     +-- 设置共享索引头 g_sh
  |     +-- 清零 g_handlers[]
  |     +-- 归一化并初始化 ring 索引
  |     +-- 发布 my_write / my_read
  |     +-- 清 ICR
  |     +-- 创建 RD / ACK HISR
  |     +-- 使能 IPC IRQ
  |
  +-- acipc_lwip_init()
  |     +-- 设置 LWIP A2C/C2A ctrl->size
  |     +-- 各 core 只重置自己独占的 write/read 索引
  |     +-- 注册 set_id=1 的 LWIP handler
  |
  +-- acipc_log_init()
  |     +-- 设置 LOG ring size
  |     +-- AP 重置 write/drop/notified
  |     +-- CP 重置 read
  |     +-- 注册 set_id=0 的 LOG handler
  |
  +-- acipc_lwip_set_input_cb(acipc_test_lwip_input_cb)
  |
  +-- 创建 ACIPC_RX task
  +-- 创建 ACIPC_TX task
  +-- 初始化速率统计基线
  +-- acipc_set_ready()
```

### 5.2 初始化后的状态

```text
acipc_is_ready() == 1
LWIP handler 已注册到 ACIPC_LWIP_SET_ID
LOG handler 已注册到 ACIPC_SET_LOG
ACIPC_RX task 阻塞等待信号量
ACIPC_TX task 开始发包和周期统计
```

---

## 6. TX task 流程

TX task 入口：

```c
acipc_test_tx_entry()
```

主循环：

```text
1. 读取当前 tick：now_tick = OSAGetTicks()
2. 调用 acipc_test_report_rates(now_tick) 做周期统计
3. 等待 acipc_is_ready()
4. 调用 acipc_lwip_can_send(payload_bytes) 检查 pool + descriptor ring 空间
5. 构造 payload
6. 调用 acipc_lwip_send(buf, payload_bytes)
7. 根据返回值更新统计
8. 满速模式按策略让出 CPU 或退避
```

### 6.1 payload 结构

payload word 布局：

| word | 内容 | 含义 |
|---:|---|---|
| `0` | `ACIPC_TEST_MAGIC` | 固定 magic |
| `1` | `g_tx_seq++` | 本端发送序号 |
| `2` | `ACIPC_LOCAL_CORE` | 发送端 core |
| `3` | `now_tick` | 发送 tick |
| `4..N` | `ACIPC_TEST_PATTERN_BASE + i` | 固定校验图案 |

注意：

```text
g_tx_seq 在发送构造阶段就递增；
如果本次发送失败，seq 已经被消耗；
当前没有做 seq 连续性校验。
```

### 6.2 TX 返回值统计

| 返回值 | 统计动作 | 含义 |
|---|---|---|
| `ACIPC_LWIP_OK` | `g_tx_ok++`、`g_tx_bytes += len` | 发送成功 |
| `ACIPC_LWIP_ERR_FULL` | `g_tx_full++` | pool 空间不足或 descriptor ring 空间不足，属于流控 |
| 其他错误 | `g_send_fail++` | 非 full 的异常发送失败 |

`full` 不是真正的发送失败，主要是共享 pool 或控制 ring 暂时没有空间。

### 6.3 满速模式让出策略

满速模式下即使发送成功，也每 `ACIPC_TEST_TX_YIELD_PKTS` 包 sleep 1 tick：

```text
避免 TX task 长时间独占 CPU；
保证 RX task 有机会排空接收 ring；
避免一端 TX 过快导致另一端 RX 饿死。
```

---

## 7. LWIP 发送流程

TX task 调用的是：

```c
acipc_lwip_send(buf, len)
```

不是直接调用 `acipc_send()`。

### 7.1 发送步骤

```text
1. 检查 ready
2. 检查 buf 和 len
3. 取本端 TX ctrl / TX pool
4. 加 ACIPC_LWIP_SEND_LOCK()
5. 检查 pool 已用空间
6. 检查 ACIPC 控制 ring 是否能放 16B descriptor
7. 计算 write 对应的 offset 和 tail
8. 把 payload 写入共享 pool，必要时跨尾分两段拷贝
9. memory barrier
10. 发布 ctrl->write
11. 填 acipc_buf_desc_t：
      magic / seq / len / flags / offset / reserved
12. 调用 acipc_send(set=1, sub=1, descriptor)
13. 如果 descriptor 发送失败，回滚 ctrl->write
14. 解锁并返回
```

### 7.2 descriptor 内容

`acipc_buf_desc_t` 为 16 字节：

| 字段 | 含义 |
|---|---|
| `magic` | descriptor 魔数 |
| `seq` | LWIP descriptor 序号 |
| `len` | payload 字节数 |
| `flags` | bit0 表示 payload 是否跨尾 |
| `offset` | payload 的绝对写位置，接收端按此跳过启动前旧数据 |
| `reserved` | 预留 |

### 7.3 关键顺序

```text
payload 写入共享 pool
  -> memory barrier
  -> 发布 ctrl->write
  -> 发送 descriptor
```

接收端必须收到 descriptor 后再读 payload。

---

## 8. ACIPC 控制 ring 发送流程

`acipc_send()` 当前只承载控制 descriptor，不承载 LWIP payload。

流程：

```text
1. 参数检查
2. 计算 total_words = (4 + len + 3) >> 2
3. 用 peer_read 和 g_tx_write 检查控制 ring 空间
4. 记录 start = g_tx_write
5. 写 header：
      opcode = (set_id << 8) | sub_op
      length = len
6. 写 descriptor 数据到 ring，跨尾时分两段
7. 更新 g_tx_write
8. 发布 *my_write()
9. 写 ISRW = ACIPC_BIT_RD，敲对端 doorbell
```

当前测试中的两类 descriptor：

| set_id | sub_op | 来源 | 内容 |
|---:|---:|---|---|
| `1` | `1` | LWIP | LWIP payload descriptor |
| `0` | `0` | LOG | LOG ring descriptor |

---

## 9. 中断与 RX task 流程

### 9.1 LISR：`acipc_isr()`

收到 doorbell 后：

```text
1. IPC_IIR = 0              // dummy write，锁存中断源
2. status = IPC_IIR
3. 如果 RD：
     - mask 本核 IPC IRQ
     - g_ipc_irq_masked = 1
     - 清 RD ICR
     - 激活 RD HISR
4. 如果 ACK：
     - 清 ACK ICR
     - 激活 ACK HISR
```

满速模式下 RD 中断先 mask IRQ，是为了避免 ISR 风暴导致 HISR/RX task 得不到运行。

### 9.2 RD HISR：`acipc_rd_hisr()`

```text
peer_w = *peer_write()
g_rx_write = peer_w
g_rx_pending = (g_rx_read != peer_w)
释放 RX 信号量
```

HISR 不解析数据，只唤醒 RX task。

### 9.3 RX task：`acipc_rx_task()`

```text
for (;;)
{
    sem_take()

    do {
        drain_rx()
    } while (g_rx_read != *peer_write())

    if (IPC IRQ 被 mask) {
        如果还有新数据：再 sem_give()
        否则：清 RD sticky
        恢复 IPC IRQ
    }
}
```

### 9.4 `drain_rx()`

```text
1. peer_w = *peer_write()
2. g_rx_write = peer_w
3. while (g_rx_read != peer_w && guard < 1024):
       g_rx_read = process_one(g_rx_read)
4. 发布 *my_read() = g_rx_read
5. 如果处理过包，发送 ACK
```

ACK 只表示“我处理了一批数据”。真正释放发送端空间的是 `my_read`。

---

## 10. LWIP 接收流程

ACIPC 控制 ring 解析出 descriptor 后，根据 set_id 分发到 LWIP handler。

### 10.1 `acipc_lwip_rx_handler_forward()`

流程：

```text
1. 检查 set_id == ACIPC_LWIP_SET_ID
2. 检查 sub_op == ACIPC_LWIP_SUB_BUF
3. 检查 descriptor 长度 == 16B
4. 校验 magic / len
5. 取本端 RX ctrl / RX pool
6. 检查 pool ring 状态：
      ctrl->size 是否匹配
      write - read 是否合法
7. 检查 desc.len <= used
8. 检查 desc.offset 到 ctrl->write 的数据范围
9. 如果 desc.offset 领先 ctrl->read，跳过启动前的旧数据
10. memory barrier
10. 从共享 pool 读取 payload：
      不跨尾：直接用 pool + offset
      跨尾：先线性化到对齐临时 buffer
11. 调用 g_lwip_input_cb(ptr, desc.len)
12. 更新 ctrl->read
13. memory barrier
```

### 10.2 测试 callback

测试代码设置：

```c
acipc_lwip_set_input_cb(acipc_test_lwip_input_cb);
```

callback 调用：

```c
acipc_test_handler(set_id, opcode, (uint32_t *)data, len);
```

### 10.3 测试校验：`acipc_test_handler()`

校验顺序：

```text
1. words < 5                  -> g_recv_bad_len++
2. magic 错误                 -> g_recv_bad_magic++
3. sender 等于本端 core        -> g_recv_bad_sender++
4. 固定图案错误               -> g_recv_bad_data++
5. 全部通过                   -> g_recv_ok++，g_recv_bytes += len
```

当前没有校验：

```text
seq 是否连续
seq 是否重复
seq 是否乱序
tick 延迟
```

---

## 11. LOG 流程

LOG 通道用于 AP 把日志送到 CP，再由 CP USB 打印到 PC。

### 11.1 AP 侧

调用链：

```text
ACIPC_LOG_TO_CP(fmt, ...)
  -> acipc_log_write()
  -> vsnprintf 到 line buffer
  -> 写 LOG record 到 128KB LOG ring
  -> 发布 LOG ctrl->write
  -> 达到 ACIPC_LOG_FLUSH_BYTES 或显式 flush 时：
       acipc_log_flush_pending()
       -> 发 set_id=0 的 16B descriptor
```

LOG record 头：

| 字段 | 含义 |
|---|---|
| `len` | 日志正文长度 |
| `seq` | 日志 record 序号 |
| `tick` | 预留时间戳 |

LOG ring 满时：

```text
drop++
直接丢弃当前日志
不阻塞业务
```

### 11.2 CP 侧

CP 收到 LOG descriptor 后：

```text
acipc_log_rx_handler()
  -> 校验 set_id / sub_op / magic / len / offset
  -> 从 LOG ring 依次读取 record
  -> 调用 ACIPC_LOG_USB_PRINT("%s\r\n", line)
  -> 更新 ctrl->read
```

### 11.3 acipc_test 中的 LOG 使用

周期统计时：

```text
1. ACIPC_LOG_STAT 本地打印 TX/RX 速率
2. 如果 ACIPC_TEST_LOG_TO_CP=1：
      ACIPC_LOG_TO_CP("STAT ...")
      acipc_log_flush()
```

CP 侧调用 `acipc_log_write()` 会直接返回 `ACIPC_LOG_ERR_NOT_AP`，不会真正写 LOG ring。

---

## 12. 速率统计流程

### 12.1 触发位置

TX task 每轮循环开头都会调用：

```c
acipc_test_report_rates(now_tick);
```

只有达到 `ACIPC_TEST_REPORT_TICKS` 才真正输出。

### 12.2 统计字段

TX 统计：

```text
TX total=%u pkts/%u bytes
win=%u ticks
pkts=%u bytes=%u
full=%u fail=%u
pps=%u kbps=%u KBps=%u
```

RX 统计：

```text
RX total=%u pkts/%u bytes
win=%u ticks
pkts=%u bytes=%u
pps=%u kbps=%u KBps=%u
bad=%u log_drop=%u
```

字段含义：

| 字段 | 含义 |
|---|---|
| `total` | 累计成功包数 / 字节数 |
| `pkts` | 当前统计窗口内成功包数 |
| `bytes` | 当前统计窗口内成功字节数 |
| `full` | 当前窗口内 pool 或 descriptor ring 无空间次数 |
| `fail` | 当前窗口内非 full 的发送失败次数 |
| `pps` | 每秒包数 |
| `kbps` | 每秒 kilobit 数 |
| `KBps` | 每秒 KByte 数 |
| `bad` | 累计接收校验错误数 |
| `log_drop` | LOG ring 满导致的日志丢弃数 |

### 12.3 tick 回绕保护

统计开始时如果：

```text
g_last_stat_tick == 0
now <= g_last_stat_tick
```

会调用 `acipc_test_reset_stat_baseline(now)` 重建基线，避免：

```text
now - g_last_stat_tick
```

在 tick 回绕时得到超大窗口，导致速率异常。

---

## 13. 主要全局变量

### 13.1 `acipc_test.c`

| 变量 | 含义 |
|---|---|
| `g_tx_seq` | 本端发送序号 |
| `g_tx_ok` | 发送成功包数 |
| `g_tx_full` | pool/control ring 无空间次数 |
| `g_tx_bytes` | 累计发送字节数 |
| `g_tx_yield_pkts` | 满速模式成功发送后的让出计数 |
| `g_recv_ok` | 校验通过包数 |
| `g_recv_bytes` | 累计接收字节数 |
| `g_recv_bad_len` | 长度错误计数 |
| `g_recv_bad_magic` | magic 错误计数 |
| `g_recv_bad_sender` | sender 错误计数 |
| `g_recv_bad_data` | payload 图案错误计数 |
| `g_send_fail` | 非 full 的发送失败计数 |
| `g_last_*` | 速率统计窗口基线 |

### 13.2 `acipc.c`

| 变量 | 含义 |
|---|---|
| `g_tx_ring` | 本端发送控制 ring |
| `g_rx_ring` | 本端接收控制 ring |
| `g_tx_words` | 发送 ring word 数 |
| `g_rx_words` | 接收 ring word 数 |
| `g_tx_write` | 本端写索引 |
| `g_rx_read` | 本端读索引 |
| `g_rx_write` | 对端 write 快照 |
| `g_rx_pending` | 是否有待处理数据，当前只取 0/1 |
| `g_local_buf` | descriptor payload 临时 buffer |
| `g_handlers` | set_id handler 表 |
| `g_acipc_ready` | 驱动 ready 状态 |
| `g_ipc_irq_masked` | RD 中断后 IPC IRQ 是否被 mask |

### 13.3 `acipc_lwip.c`

| 变量 | 含义 |
|---|---|
| `g_lwip_input_cb` | LWIP 收包 callback |
| `g_lwip_rx_linear32` | 跨尾线性化 buffer，按 4 字节对齐 |
| `g_lwip_desc_seq` | LWIP descriptor 序号 |

### 13.4 `acipc_log.c`

| 变量 | 含义 |
|---|---|
| `g_log_notified_write` | AP 已通过 descriptor 通知到的 LOG write 位置 |
| `g_log_desc_seq` | LOG descriptor 序号 |
| `g_log_record_seq` | LOG record 序号 |

---

## 14. 边界保护

当前代码已加入以下边界保护：

```text
1. ACIPC 控制 ring：
   - ring 跨尾判断使用剩余空间比较
   - peer_read 归一化到 ring 范围
   - 保留至少一个 word 空隙

2. LWIP pool ring：
   - ctrl->size 必须等于预期 pool size
   - write - read 不能大于 ring size
   - descriptor offset 使用绝对写位置，启动时允许跳过旧数据
   - 跨尾 payload 线性化 buffer 4 字节对齐
   - descriptor 发送失败时回滚 write

3. LOG ring：
   - ctrl->size 必须等于 LOG ring size
   - write - read 不能大于 ring size
   - notified 指针落后超过整环时重新同步
   - descriptor 长度和 offset 校验
   - ring 满时丢日志并统计 drop

4. 速率统计：
   - tick 回绕时重建统计基线
```

---

## 15. 正常跑测预期

### 15.1 正常状态

```text
g_tx_ok 持续增长
g_recv_ok 持续增长
g_send_fail 保持 0
bad 保持 0
full 允许存在，属于反压结果
log_drop 最好保持 0
```

### 15.2 常见现象解释

| 现象 | 说明 |
|---|---|
| `full` 增长 | pool 或控制 ring 暂时无空间，属于流控，不是发送失败 |
| `fail` 增长 | 非 full 的异常发送失败，需要排查 |
| `bad` 增长 | payload 校验失败，可能是边界、对齐或内存被踩 |
| `log_drop` 增长 | LOG ring 消费跟不上，CP USB 打印过慢或 LOG 产生过快 |
| 一侧快一侧慢 | 可能受 TX/RX 优先级、USB 打印、任务调度或流控影响 |

---

## 16. 双向数据流总图

### 16.1 AP → CP

```text
AP TX task
  |
  | acipc_lwip_can_send()
  | acipc_lwip_send()
  |   写 A→C LWIP pool
  |   发布 pool write
  |   构造 descriptor
  |
  v
ACIPC A→B control ring
  |
  | descriptor(16B)
  | RD doorbell
  v
CP LISR / RD HISR
  |
  | sem give
  v
CP RX task
  |
  | drain_rx()
  | process_one()
  | lwip handler
  |   校验 descriptor
  |   读 A→C LWIP pool
  |   acipc_test_lwip_input_cb()
  |   acipc_test_handler()
  |   更新 pool read
  |
  | my_read + ACK
  v
AP 侧 peer_read 前进，释放空间
```

### 16.2 CP → AP

```text
CP TX task
  |
  | acipc_lwip_can_send()
  | acipc_lwip_send()
  |   写 C→A LWIP pool
  |   发布 pool write
  |   构造 descriptor
  |
  v
ACIPC B→A control ring
  |
  | descriptor(16B)
  | RD doorbell
  v
AP LISR / RD HISR
  |
  | sem give
  v
AP RX task
  |
  | drain_rx()
  | process_one()
  | lwip handler
  |   校验 descriptor
  |   读 C→A LWIP pool
  |   acipc_test_lwip_input_cb()
  |   acipc_test_handler()
  |   更新 pool read
  |
  | my_read + ACK
  v
CP 侧 peer_read 前进，释放空间
```

### 16.3 AP LOG → CP USB

```text
AP acipc_test_report_rates()
  |
  | ACIPC_LOG_TO_CP()
  | acipc_log_write()
  |   写 LOG ring
  |   发布 LOG write
  | acipc_log_flush()
  |
  v
ACIPC set_id=0 descriptor
  |
  | RD doorbell
  v
CP RX task
  |
  | LOG handler
  |   读 LOG ring
  |   ACIPC_LOG_USB_PRINT()
  |   更新 LOG read
  v
PC 串口/USB 工具
```

---

## 17. 总结

当前 `acipc_test` 的闭环可以概括为：

```text
TX 写共享 pool；
ACIPC 只传 descriptor；
RX 按 descriptor 取共享 payload；
测试 handler 做 magic / sender / pattern 校验；
read 索引释放空间；
ACK 只做通知；
速率统计由 TX task 周期触发；
AP 统计可通过 LOG ring 送到 CP USB 打印。
```

当前设计的关键点是：

```text
控制面：ACIPC control ring，传 16B descriptor
数据面：LWIP 共享 pool，传真实 payload
日志面：LOG 共享 ring，传日志正文
```

这套结构避免了大块 payload 直接占用 ACIPC 控制 ring，使控制 ring 只承担指令/通知职责，同时保留 LWIP 大 buffer 吞吐能力。

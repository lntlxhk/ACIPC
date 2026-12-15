# ACIPC IPC 传输流程梳理

## 1. 基本角色

```text
ACIPC_LOCAL_CORE = 0：AP / A7 / core0
ACIPC_LOCAL_CORE = 1：CP / R5 / core1
```

共享内存基址：

```text
ACIPC_SHM_BASE = 0x07E08000
总大小         = 96KB
```

---

## 2. 共享内存布局

```text
0x07E08000  +------------------------------+
            | A -> B ring，AP 写，CP 读    |
            | 16KB                         |
0x07E0C000  +------------------------------+
            | B -> A ring，CP 写，AP 读    |
            | 80KB - 16B                   |
0x07E1FFF0  +------------------------------+
            | 16B index header             |
0x07E20000  +------------------------------+
```

index header：

| 地址 | 字段 | 写者 | 读者 | 含义 |
|---:|---|---|---|---|
| `0x07E1FFF0` | `b2a_read` | AP | CP | AP 读 CP 数据的位置 |
| `0x07E1FFF4` | `b2a_write` | CP | AP | CP 写数据的位置 |
| `0x07E1FFF8` | `a2b_read` | CP | AP | CP 读 AP 数据的位置 |
| `0x07E1FFFC` | `a2b_write` | AP | CP | AP 写数据的位置 |

索引单位都是 **word（4 字节）**。

---

## 3. IPC 寄存器

| 角色 | 基址 | ISRW | ICR | IIR |
|---|---:|---:|---:|---:|
| AP | `0xD401D000` | `0xD401D008` | `0xD401D00C` | `0xD401D010` |
| CP | `0xD401D800` | `0xD401D808` | `0xD401D80C` | `0xD401D810` |

寄存器含义：

```text
ISRW：写 1 敲对端 doorbell
ICR ：写 1 清本端中断 bit
IIR ：读本端收到的 bit，读前先 dummy write 0
```

doorbell bit：

```text
ACIPC_BIT_RD  = bit8 = 0x0100
ACIPC_BIT_ACK = bit9 = 0x0200
```

---

## 4. Clock / Reset

| 角色 | 寄存器 | 地址 | bit | 配置流程 |
|---|---|---:|---|---|
| AP | `APBC_IPC_CLK_RST` | `0xD4015024` | bit2 RST，bit1 FNCLK，bit0 APBCLK | 写 `0x7`，延时，写 `0x3` |
| CP | `AICER` | `0xD403B038` | bit2 SW_RESET，bit1 CLOCK_ENABLE | 写 `0x6`，延时，写 `0x2` |

---

## 5. 数据包格式

每个包写入 ring 的内容：

```text
word0:
  opcode[15:8] = set_id
  opcode[7:0]  = sub_op
  length[15:0] = payload 字节数

word1 ~ wordN:
  payload，按 uint32 对齐
```

当前 set_id 定义：

| set_id | 名称 | 定义位置 | 说明 |
|---:|---|---|---|
| `0` | `ACIPC_SET_LOG` | `acipc_port.h` | LOG 指令号，当前保留 |
| `1` | `ACIPC_LWIP_SET_ID` | `acipc_lwip.h` | LWIP 使用 |
| `2 ~ 5` | 预留 | 各业务模块头文件 | 后续扩展使用 |

`ACIPC_NUM_SETID` 仍为 `6`，表示 set_id 取值范围是 `0 ~ 5`。IPC 核心层只维护分发表，不在 `acipc_port.h` 中定义 LWIP 业务宏。

长度计算：

```text
total_words = (4 + len + 3) >> 2
```

自动化测试 payload：

```text
[0]     = 0xAC1C7000     magic
[1]     = seq            递增序号
[2]     = local_core     发送端 core
[3]     = OSAGetTicks()  时间戳
[4..]   = 0xA5A50000 + i 固定图案
```

---

## 6. 初始化流程

```text
acipc_init()
  |
  +-- acipc_bsp_init()
  |     创建接收信号量
  |
  +-- acipc_bsp_ipc_clk_enable()
  |     AP/CP 分别配置 IPC clock/reset
  |
  +-- 设置 tx/rx ring 指针
  |     AP: tx=A->B, rx=B->A
  |     CP: tx=B->A, rx=A->B
  |
  +-- 只写自己独占的两个索引
  |     AP: a2b_write = a2b_read
  |         b2a_read  = b2a_write
  |     CP: b2a_write = b2a_read
  |         a2b_read  = a2b_write
  |
  +-- 清本端 ICR
  |
  +-- 创建 RD/ACK HISR
  |
  +-- 绑定并使能 IPC IRQ
```

驱动独立初始化模块在 RX task 创建成功、链路可对外服务后调用：

```c
acipc_set_ready();
```

注意：

```text
初始化时只写自己拥有的索引，避免 AP/CP 启动时间不同导致互相覆盖。

上层模块不应调用 acipc_init()，只需等待 acipc_is_ready() 返回 1。
```

---

## 7. AP -> CP 完整传输流程

```text
AP acipc_send()
  |
  +-- 检查空间：used = g_tx_write - a2b_read
  |
  +-- 写 A->B ring @ 0x07E08000
  |     header + payload
  |
  +-- 更新 g_tx_write
  |
  +-- 发布 a2b_write @ 0x07E1FFFC
  |
  +-- 写 AP ISRW @ 0xD401D008 = 0x0100
  |
  v
CP IIR @ 0xD401D810 收到 0x0100
  |
  +-- CP 清 ICR @ 0xD401D80C = 0x0100
  |
  +-- 激活 CP RD_HISR
  |
  +-- RD_HISR 读 a2b_write @ 0x07E1FFFC
  |
  +-- 若有数据，唤醒 CP RX task
  |
  +-- CP drain_rx 从 A->B ring 解析包
  |
  +-- 发布 a2b_read @ 0x07E1FFF8
  |
  +-- 写 CP ISRW @ 0xD401D808 = 0x0200 ACK
```

---

## 8. CP -> AP 完整传输流程

```text
CP acipc_send()
  |
  +-- 检查空间：used = g_tx_write - b2a_read
  |
  +-- 写 B->A ring @ 0x07E0C000
  |     header + payload
  |
  +-- 更新 g_tx_write
  |
  +-- 发布 b2a_write @ 0x07E1FFF4
  |
  +-- 写 CP ISRW @ 0xD401D808 = 0x0100
  |
  v
AP IIR @ 0xD401D010 收到 0x0100
  |
  +-- AP 清 ICR @ 0xD401D00C = 0x0100
  |
  +-- 激活 AP RD_HISR
  |
  +-- RD_HISR 读 b2a_write @ 0x07E1FFF4
  |
  +-- 若有数据，唤醒 AP RX task
  |
  +-- AP drain_rx 从 B->A ring 解析包
  |
  +-- 发布 b2a_read @ 0x07E1FFF0
  |
  +-- 写 AP ISRW @ 0xD401D008 = 0x0200 ACK
```

---

## 9. LISR / HISR 分工

```text
LISR / acipc_isr(InterruptInfo)
  |
  +-- 打印 ISR 入口和 InterruptInfo，便于确认是否进入中断
  |
  +-- dummy write IIR
  +-- read IIR
  +-- RD：先 mask 本核 IPC IRQ（只 mask 一次），再清 RD ICR
  +-- RD：激活 RD_HISR
  +-- ACK：清 ACK ICR 并激活 ACK_HISR（ACK 不参与流控）
  +-- 打印 ISR 退出日志，流程结束追加 \r\n

独立 IRQ 测试 / acipc_irq_test_isr(InterruptInfo)
  |
  +-- 与 acipc_isr 同步：入口打印 InterruptInfo
  +-- dummy write IIR
  +-- read IIR
  +-- 按 bit 清 ICR
  +-- 激活对应 HISR
  +-- 打印 ISR 退出日志，流程结束追加 \r\n
  +-- 说明：该测试没有 RX task/ring，只验证 doorbell，保持 ISR 内直接清 ICR

RD_HISR
  |
  +-- 读 peer_write
  +-- 无条件 sem_give：即使本轮快照无数据，也要让 RX task 恢复 IPC IRQ
  +-- 不逐包解析，不逐包发 ACK

ACK_HISR
  |
  +-- 当前只打印
  +-- ACK 不参与流控

RX task
  |
  +-- sem_take
  +-- drain_rx 按 peer_write 快照排空
  +-- 发布 my_read
  +-- 本轮处理了数据后统一发 ACK
  +-- 排空后若 IPC IRQ 处于 mask 状态：
  |     +-- 无新数据：清 RD sticky
  |     +-- 有新数据：保留 sticky 并再 sem_give
  |     +-- 恢复 IPC IRQ
  +-- 满速时中断被合并为“每轮排空一次”，避免 ISR 风暴导致 RX task 饿死
```

---

## 10. 流控机制

流控完全靠共享索引，ACK 不负责释放空间。

| 方向 | 发送端看 | 接收端发布 |
|---|---|---|
| AP -> CP | AP 看 `a2b_read` | CP 发布 `a2b_read` |
| CP -> AP | CP 看 `b2a_read` | AP 发布 `b2a_read` |

满判断：

```text
if g_tx_write >= peer_read:
    used = g_tx_write - peer_read
else:
    used = ring_words - peer_read + g_tx_write

if used + total_words >= ring_words:
    return ACIPC_ERR_FULL
```

注意：`peer_read` 是 32-bit，`g_tx_write` 是 16-bit，直接相减会发生无符号下溢。

错误示例：

```text
peer_read = 20460
tx_write  = 17
错误计算：17 - 20460 = 4294946853
正确 used: 20476 - 20460 + 17 = 33
```

当前实现：

```c
uint16_t peer_r = (uint16_t)*peer_read();

if (g_tx_write >= peer_r) {
    used = (uint32_t)(g_tx_write - peer_r);
} else {
    used = (uint32_t)(g_tx_words - peer_r + g_tx_write);
}
```

---

## 11. 当前调试场景：CP 只敲中断，AP 走正常测试

日志现象：

```text
AP 收到 ACK：
  ISR status=0x0200
  ACK_HISR entered

AP 收到 RD：
  ISR status=0x0100
  ISR RD: IPC IRQ masked, ICR cleared, activate HISR
  RD_HISR enter, peer_write=9785 rx_read=9785
  RD_HISR stop, sem give, peer_write=9785 rx_read=9785 pending=0 mask=1
  RX_TASK IPC IRQ resumed, read=9785 peer_write=9785
```

这说明：

```text
AP 中断链路正常
AP LISR/HISR 正常
CP 只敲了 doorbell，但没有写 ring，也没有发布 b2a_write
```

`9785` 的含义：

```text
9785 words = 39140 bytes = 0x98E4
对应 B->A ring 内地址：
0x07E0C000 + 0x98E4 = 0x07E158E4
```

对应字段：

```text
b2a_write @ 0x07E1FFF4 = 9785
AP g_rx_read           = 9785
```

两者相等表示：

```text
CP->AP 方向没有新数据
```

所以 `RD_HISR ... pending=0` 后由 RX task 恢复 IPC IRQ 是正确行为。

如果希望 AP 收到数据，CP 必须：

```text
写 B->A ring @ 0x07E0C000
发布 b2a_write @ 0x07E1FFF4
再写 CP ISRW = 0x0100
```

如果希望释放 AP 的发送窗口，CP 必须：

```text
发布 a2b_read @ 0x07E1FFF8
再写 CP ISRW = 0x0200 ACK
```

---

## 12. 已知风险点

1. 初始化时机不同：
   - 后启动方会按对端当前索引同步自己的起点；
   - 启动前的数据会被丢弃。
   - 这是当前设计策略。

2. 中途重新 init：
   - 不建议运行中重复调用 `acipc_init()`；
   - 可能导致窗口跳变和数据丢失。

3. guard 限制：
   - `drain_rx()` 每轮最多处理 1024 包；
   - 若达到限制，不应提前发布 read 索引；
   - 否则可能覆盖未处理数据。

4. 内存屏障：
   - 发布 `my_write` 前建议加内存屏障；
   - 发布 `my_read` 前建议加内存屏障；
   - `volatile` 不保证跨核可见顺序。

---

## 13. 自动化测试文件

整体流程测试文件：

```text
ACIPC/port/src/acipc_test.c
```

编译目标：

```text
acipc.c + acipc_bsp.c + acipc_lwip.c + acipc_test.c
```

默认配置：

```text
真实 IPC IRQ
payload = 32 words = 128 bytes
每 2 秒发一包
收到 10 包打印一次统计
```

payload 校验：

```text
magic
sender core 不能等于本核
固定图案
序号
时间戳
```

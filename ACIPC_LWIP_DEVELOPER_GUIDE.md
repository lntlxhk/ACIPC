# LWIP 集成：只改 3 处

> 目标：把你工程里现有的 LWIP 网卡驱动换成 ACIPC。
> 只需要动发送、接收、初始化三个地方，其他都不碰。

## 先确认两件事

1. 工程里编入 `ACIPC/port/src/acipc_lwip.c`，头文件路径加 `ACIPC/port/inc`
2. 编译宏配对：`-DACIPC_LOCAL_CORE=0`（AP/core0）、`=1`（CP/core1）

---

## 改动 1：发送 —— 改 `low_level_output()`

**文件**：`ethernetif.c`（你的 LWIP 网卡移植文件）
**函数**：`low_level_output()`
**怎么改**：把原来"把 pbuf 交给网卡发送"的代码整个替换成下面这段。

```c
static err_t low_level_output(struct netif *netif, struct pbuf *p)
{
    static uint32_t tx_buf[(ACIPC_MAX_PKG + 3u) >> 2];
    uint16_t len = (uint16_t)p->tot_len;

    (void)netif;

    if (len > ACIPC_MAX_PKG) {
        return ERR_MEM;                        /* 单包上限 7KB */
    }

    /* pbuf 可能是链式的，先拷成连续内存 */
    if (pbuf_copy_partial(p, tx_buf, len, 0) != len) {
        return ERR_MEM;
    }

    if (acipc_lwip_can_send(len) == 0) {
        return ERR_MEM;                        /* 没空间，让上层重试 */
    }

    if (acipc_lwip_send((const uint8_t *)tx_buf, len) != ACIPC_LWIP_OK) {
        return ERR_IF;
    }

    return ERR_OK;
}
```

不需要额外加锁时删掉 `ACIPC_LWIP_SEND_LOCK/UNLOCK`；有多个任务调用发送才需要加：

```c
ACIPC_LWIP_SEND_LOCK();
ret = acipc_lwip_send((const uint8_t *)tx_buf, len);
ACIPC_LWIP_SEND_UNLOCK();
```

---

## 改动 2：接收 —— 新增一个回调

**文件**：`ethernetif.c`
**位置**：文件里任意位置，新增一个函数（不要塞进中断）
**怎么改**：原工程里"从网卡读包 → 调 `netif->input()`"的逻辑不用了，改成由 ACIPC 把数据送进来。

```c
int acipc_lwip_input_indication(uint8_t *data, uint16_t len)
{
    struct pbuf *p;

    if ((data == NULL) || (len == 0u)) {
        return ACIPC_LWIP_ERR_PARAM;
    }

    p = pbuf_alloc(PBUF_RAW, len, PBUF_POOL);
    if (p == NULL) {
        return ACIPC_LWIP_ERR_DROP;
    }

    if (pbuf_take(p, (const void *)data, len) != ERR_OK) {
        pbuf_free(p);
        return ACIPC_LWIP_ERR_DROP;
    }

    if (g_lwip_netif->input(p, g_lwip_netif) != ERR_OK) {
        pbuf_free(p);
        return ACIPC_LWIP_ERR_DROP;
    }

    return ACIPC_LWIP_OK;
}
```

函数名写死成 `acipc_lwip_input_indication` 就行（驱动里是弱符号，会被你这个强符号覆盖）。

如果工程不允许重名，改成在初始化里注册：

```c
acipc_lwip_set_input_cb(my_input_cb);   /* my_input_cb 签名同上，二选一 */
```

---

## 改动 3：初始化 —— 等 ready

**文件**：网卡初始化那一段（`netif_add()` / `netif_set_default()` 附近）
**怎么改**：在调用 `netif_set_up()` 之前，加一个等待循环。

```c
/* ACIPC 准备好之前，不要启收发 */
while (acipc_is_ready() == 0) {
    platform_delay_ms(10);
}

netif_set_up(g_lwip_netif);
```

顺序不能反：ACIPC 内部的 `acipc_init()`、`acipc_lwip_init()`、RX task、`acipc_set_ready()` 都由平台侧完成，LWIP 只负责"等到 ready"。

---

## 必须知道的 6 条

1. 不要调用 `acipc_init()` / `acipc_lwip_init()`，平台侧已调用。
2. 不要注册 `ACIPC_LWIP_SET_ID` 的 handler，`acipc_lwip_init()` 已注册，重复注册会覆盖。
3. 不要把 pbuf 链直接交给驱动，必须先 `pbuf_copy_partial` 拍平。
4. 收包回调里 `data` 只在回调期间有效，要留就 `pbuf_take` 复制。
5. 回调在 RX task 中执行，不要在里面长时间阻塞。
6. 满了不要 `while` 忙等，用 `acipc_lwip_wait_tx_space()` 等通知，或直接返回 `ERR_MEM`。

---

## 用到的接口

| API | 在哪用 |
|---|---|
| `acipc_is_ready()` | 初始化时等待 |
| `acipc_lwip_can_send(len)` | `low_level_output()` 发送前 |
| `acipc_lwip_send(buf, len)` | `low_level_output()` 发送 |
| `acipc_lwip_wait_tx_space(tick)` | 发送没空间时阻塞等待（可选） |
| `acipc_lwip_input_indication(data, len)` | 收包回调（你实现） |
| `acipc_lwip_set_input_cb(cb)` | 收包回调注册（与上面二选一） |

返回值：`0`成功、`-1`参数错、`-2`未ready、`-3`超7KB、`-4`满了、`-5`发送错误。

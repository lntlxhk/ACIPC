#ifndef ACIPC_LOG_H
#define ACIPC_LOG_H

#include <stdint.h>
#include "acipc_port.h"
#include "acipc_shm_layout.h"

/*
 * AP -> CP LOG over ACIPC
 *
 * AP 把格式化后的日志写入自己的 128KB 共享 LOG ring，
 * 然后通过 ACIPC_SET_LOG 发送一个 buffer descriptor；
 * CP 收到 descriptor 后直接从 LOG ring 读取并通过 USB 打印。
 *
 * 本模块不修改 ACIPC 核心；只占用 set_id = ACIPC_SET_LOG。
 */

#define ACIPC_LOG_SUB_DESC        0u

#define ACIPC_LOG_OK              0
#define ACIPC_LOG_ERR_PARAM       (-1)
#define ACIPC_LOG_ERR_NOT_AP      (-2)
#define ACIPC_LOG_ERR_FULL        (-3)
#define ACIPC_LOG_ERR_SEND        (-4)

#ifndef ACIPC_LOG_TO_CP_ENABLE
#define ACIPC_LOG_TO_CP_ENABLE    1
#endif

#ifndef ACIPC_LOG_RECORD_MAX
#define ACIPC_LOG_RECORD_MAX      512u   /* 单条日志最大长度 */
#endif

#ifndef ACIPC_LOG_FLUSH_BYTES
#define ACIPC_LOG_FLUSH_BYTES     1024u  /* 积累到该字节数再发 descriptor */
#endif

#ifndef ACIPC_LOG_USB_PRINT
#define ACIPC_LOG_USB_PRINT       printf
#endif

void acipc_log_init(void);
int  acipc_log_write(const char *fmt, ...);
int  acipc_log_flush(void);
uint32_t acipc_log_get_drop(void);

#if ACIPC_LOG_TO_CP_ENABLE
#define ACIPC_LOG_TO_CP(fmt, ...) acipc_log_write(fmt, ##__VA_ARGS__)
#else
#define ACIPC_LOG_TO_CP(...)      ((void)0)
#endif

#endif /* ACIPC_LOG_H */

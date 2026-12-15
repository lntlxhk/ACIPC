#ifndef ACIPC_BUILD_CONFIG_H
#define ACIPC_BUILD_CONFIG_H

/*
 * ACIPC 正式版本编译配置
 *
 * 这里只放驱动本身需要的开关，不包含测试专用配置。
 */

/* 驱动调试日志：0=关闭，1=打开 */
#ifndef ACIPC_DEBUG
#define ACIPC_DEBUG             0
#endif

/* 寄存器读写跟踪：0=关闭，1=打开 */
#ifndef IRQTEST_REG_TRACE
#define IRQTEST_REG_TRACE       0
#endif

#endif /* ACIPC_BUILD_CONFIG_H */

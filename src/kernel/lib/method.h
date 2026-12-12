#pragma once

/* print.c: 标准输出与错误处理函数 */

void print_init(void);
void console_write(const char *buf, unsigned int len);
void printf(const char *fmt, ...);
void panic(const char *s) __attribute__((noreturn));
void assert(bool condition, const char *warning);

/* uart.c: UART驱动函数 */

void uart_init(void);
void uart_enable_rx_interrupt(void);
// 调用 raw 前须已关闭本核中断。
void uart_putc_raw(int c);
void uart_putc_emergency(int c);
void uart_putc_sync(int c);
int uart_getc_sync(void);
void uart_intr(void);
bool uart_tx_ready(void);
unsigned int uart_try_write(const char *buf, unsigned int len);
void uart_echo_worker(void) __attribute__((noreturn));

/* cpu.c: 获得CPU信息 */

int mycpuid(void);
cpu_t *mycpu(void);
proc_t *myproc(void);

/* utils.c: 一些常用的工具函数 */

void memset(void *begin, uint8 data, uint32 n);
void memmove(void *dst, const void *src, uint32 n);
int strncmp(const char *p, const char *q, uint32 n);
int strlen(const char *str);

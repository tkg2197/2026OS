/* low-level driver routines for 16550a UART. */

#include "mod.h"
#include "../proc/mod.h"

// panic 开始后停止普通输出。
extern int panicked;

enum { RX_CAPACITY = 512, RX_BATCH = 32, TX_FIFO_BURST = 16 };
static uint8 rx_ring[RX_CAPACITY];
static unsigned int rx_head, rx_tail;
static spinlock_t rx_lock;

// uart 初始化
void uart_init(void)
{
    spinlock_init(&rx_lock, "uart rx");
  	// 关闭中断
	WriteReg(IER, 0x00);
	// 清零和使能FIFO模式
	WriteReg(FCR, FCR_FIFO_ENABLE | FCR_FIFO_CLEAR);

#ifndef VISIONFIVE2
	// 进入设置比特率的模式
	WriteReg(LCR, LCR_BAUD_LATCH);

	// 设置比特率的低位和高位，最终设置为38.4K
	WriteReg(0, 0x03);
  	WriteReg(1, 0x00);

	// 设置传输字节长度为8bit,不校验
	WriteReg(LCR, LCR_EIGHT_BITS);
#endif
	WriteReg(IER, 0x00);
}

// 打开UART接收中断
void uart_enable_rx_interrupt(void)
{
	WriteReg(IER, IER_RX_ENABLE);
}

bool uart_tx_ready(void)
{
    return (ReadReg(LSR) & LSR_TX_IDLE) != 0;
}

// Called under the console lock. THRE means the enabled TX FIFO is empty.
unsigned int uart_try_write(const char *buf, unsigned int len)
{
    if (!uart_tx_ready() || __atomic_load_n(&panicked, __ATOMIC_RELAXED))
        return 0;
    unsigned int n = len < TX_FIFO_BURST ? len : TX_FIFO_BURST;
    for (unsigned int i = 0; i < n; i++)
        WriteReg(THR, (uint8)buf[i]);
    return n;
}

void uart_putc_raw(int c)
{
    while (__atomic_load_n(&panicked, __ATOMIC_RELAXED))
        ;
    while ((ReadReg(LSR) & LSR_TX_IDLE) == 0)
        ;
    WriteReg(THR, (uint8)c);
}

void uart_putc_sync(int c)
{
    push_off();
    uart_putc_raw(c);
    pop_off();
}

// panic 可能发生在持锁期间；UART 故障时每个字符最多轮询有限次。
void uart_putc_emergency(int c)
{
    for (int i = 0; i < 1000000; i++) {
        if (ReadReg(LSR) & LSR_TX_IDLE) {
            WriteReg(THR, (uint8)c);
            return;
        }
    }
}

// 单个字符输入
// 失败返回-1
int uart_getc_sync(void)
{
	if (ReadReg(LSR) & LSR_RX_READY)
		return (uint8)ReadReg(RHR);
	else
		return -1;
}

// Leave unread bytes in the hardware FIFO when the software ring fills.
// The consumer unmasks RX as soon as it frees space.
void uart_intr(void)
{
    spinlock_acquire(&rx_lock);
    bool was_empty = rx_head == rx_tail;
    for (unsigned int i = 0; i < RX_BATCH && rx_head - rx_tail < RX_CAPACITY; i++) {
        int c = uart_getc_sync();
        if (c < 0)
            break;
        rx_ring[rx_head++ % RX_CAPACITY] = (uint8)c;
    }
    if (rx_head - rx_tail == RX_CAPACITY)
        WriteReg(IER, 0);
    bool wake = was_empty && rx_head != rx_tail;
    spinlock_release(&rx_lock);
    if (wake)
        proc_wake_uart();
}

// Caller excludes RX interrupts while moving a bounded batch off the ring.
static unsigned int read_batch(uint8 *buf)
{
    unsigned int available = rx_head - rx_tail;
    unsigned int n = available < RX_BATCH ? available : RX_BATCH;
    for (unsigned int i = 0; i < n; i++)
        buf[i] = rx_ring[rx_tail++ % RX_CAPACITY];
    if (available == RX_CAPACITY)
        WriteReg(IER, IER_RX_ENABLE);
    return n;
}

static void echo_batch(const uint8 *buf, unsigned int n)
{
    char out[TX_FIFO_BURST];
    unsigned int len = 0;
    for (unsigned int i = 0; i < n; i++) {
        // Keep each erase or newline together across concurrent print calls.
        if (sizeof(out) - len < 3) {
            console_write(out, len);
            len = 0;
        }
        uint8 c = buf[i];
        if (c == '\b' || c == 0x7f) {
            out[len++] = '\b';
            out[len++] = ' ';
            out[len++] = '\b';
        } else if (c == '\r' || c == '\n') {
            out[len++] = '\r';
            out[len++] = '\n';
        } else {
            out[len++] = c;
        }
    }
    console_write(out, len);
}

void uart_echo_worker(void)
{
    uint8 buf[RX_BATCH];
    for (;;) {
        spinlock_acquire(&rx_lock);
        while (rx_head == rx_tail)
            proc_sleep(rx_ring, &rx_lock);
        unsigned int n = read_batch(buf);
        spinlock_release(&rx_lock);
        echo_batch(buf, n);
    }
}

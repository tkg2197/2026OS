/* low-level driver routines for 16550a UART. */

#include "mod.h"

// panic 开始后停止普通输出。
extern int panicked;

enum { TX_FIFO_BURST = 16 };

// uart 初始化
void uart_init(void)
{
  	// 关闭中断
	WriteReg(IER, 0x00);

	// 进入设置比特率的模式
	WriteReg(LCR, LCR_BAUD_LATCH);

	// 设置比特率的低位和高位，最终设置为38.4K
	WriteReg(0, 0x03);
  	WriteReg(1, 0x00);

	// 设置传输字节长度为8bit,不校验
	WriteReg(LCR, LCR_EIGHT_BITS);

	// 清零和使能FIFO模式
	WriteReg(FCR, FCR_FIFO_ENABLE | FCR_FIFO_CLEAR);

	// 使能输出队列和接收队列的中断
	WriteReg(IER, IER_TX_ENABLE | IER_RX_ENABLE);
}

// Called under the console lock. THRE means the enabled TX FIFO is empty.
unsigned int uart_try_write(const char *buf, unsigned int len)
{
    if ((ReadReg(LSR) & LSR_TX_IDLE) == 0 || __atomic_load_n(&panicked, __ATOMIC_RELAXED))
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
	if (ReadReg(LSR) & 0x01)
		return ReadReg(RHR);
	else
		return -1;
}

// 中断处理(键盘输入->屏幕输出)
void uart_intr(void)
{
	while (1)
	{
		int c = uart_getc_sync();
		if (c == -1)
		break;
		uart_putc_sync(c);
	}
}

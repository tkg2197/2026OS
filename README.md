# lab3

下面是一些我的个人优化



## 减少中断时需要保存的寄存器数量

如果简单考虑，可能会将kernel_vector和user_vector一样，保存全部的32个寄存器。但是实际上在kernel_vector中，只用保存16个寄存器。下面具体阐述：

首先，s0-s11都是被调用者保存寄存器，而kernel_vector调用kernel_trap_handler本来就是一次正常的函数调用，遵守这个约定，所以kernel_vector完全没必要再保存一次s0-s11。

其次，zero,gp,tp不会被执行程序更改，sp只要在函数正确返回的前提下也不会变，所以这些寄存器也不需要保存。真正需要保存的寄存器只有如下：

```c
kernel_vector:
    addi sp, sp, -128

    sd ra,   0(sp)
    sd t0,   8(sp)
    sd t1,  16(sp)
    sd t2,  24(sp)
    sd t3,  32(sp)
    sd t4,  40(sp)
    sd t5,  48(sp)
    sd t6,  56(sp)

    sd a0,  64(sp)
    sd a1,  72(sp)
    sd a2,  80(sp)
    sd a3,  88(sp)
    sd a4,  96(sp)
    sd a5, 104(sp)
    sd a6, 112(sp)
    sd a7, 120(sp)

    call trap_kernel_handler

    ld ra,   0(sp)
    ld t0,   8(sp)
    ld t1,  16(sp)
    ld t2,  24(sp)
    ld t3,  32(sp)
    ld t4,  40(sp)
    ld t5,  48(sp)
    ld t6,  56(sp)

    ld a0,  64(sp)
    ld a1,  72(sp)
    ld a2,  80(sp)
    ld a3,  88(sp)
    ld a4,  96(sp)
    ld a5, 104(sp)
    ld a6, 112(sp)
    ld a7, 120(sp)

    addi sp, sp, 128
    sret
```

为什么user_vector不能采用一样的优化呢？主要有以下原因:

1. **sp和tp会发生变化**。内核态中断和用户态中断最大的区别之一，就是用户态中断需要切换执行环境。

![image-20261201104554368](pictures/lab3/user-trap-context.png)

进入内核后：

- `sp` 必须从用户栈指针切换为内核栈指针。
- `tp` 必须从用户程序的线程指针切换为内核使用的 hartid。
- `gp` 属于用户程序的上下文，也需要保证返回时正确恢复。

因此必须保存这些寄存器。

2. **trapframe负责建立用户进程的上下文快照**。fork和exec都依赖trapframe来方便的复制进程的上下文，如果trapframe不保存用户进程的s0-s11寄存器，虽然理论上也能被正确恢复，但是要从一层层函数帧中找到这些寄存器就变得很困难。



## 消除时钟中断的累计漂移

普通实现通过以下方法来设置下一次时钟时间：

```c
sbi_set_timer(r_time() + INTERVAL);
```

这段代码存在一个问题：**下一次中断的时间依赖于本次中断实际被处理的时间，而不是原本计划触发的时间。**

![image-20261201105145454](pictures/lab3/timer-drift.png)

可以为每个 CPU 维护一个 `next_deadline`，每次在上一次计划触发时间的基础上增加 `INTERVAL`：

```c
next_deadline[hartid] += INTERVAL;
sbi_set_timer(next_deadline[hartid]);
```

还可以进一步考虑，如果 CPU 长时间关闭中断，错过了多个时钟周期，该怎么办？

可以计算错过的周期数量：

n = [(now - deadline)/INTERVAL]+1

当 `now >= deadline` 时，将下一次截止时间推进 \(n\) 个周期，同时让 CPU0 的共享 `ticks` 增加 \(n\)。

这样即使由于长临界区错过了若干次时钟中断，也能补偿时间计数。



## 使用原子变量代替时钟自旋锁

普通的实现中，每次`timer_update()` 和 `timer_get_ticks()` 都需要获取自旋锁，但临界区实际上只进行了一次计数器自增或者读取。

```c
void timer_create(void)
{
    spinlock_init(&system_timer.lk, "ticks");
    system_timer.ticks = 0;
}
```

这是浪费的，特别是现在只允许cpu0来修改ticks。可以用原子操作来替代：

```c
static uint64 ticks = 0;

// 只允许 CPU0 在不可重入的时钟中断中调用
void timer_update(void)
{
    uint64 old = __atomic_load_n(
        &ticks, __ATOMIC_RELAXED);

    __atomic_store_n(
        &ticks, old + 1, __ATOMIC_RELAXED);
}

// 任意 CPU 均可调用
uint64 timer_get_ticks(void)
{
    return __atomic_load_n(
        &ticks, __ATOMIC_RELAXED);
}
```



## uart批量输出，避免频繁加锁

普通的uart的实现要在每次读取到字符时调用printf来输出：

```c
void uart_intr(void)
{
	while (1)
	{
		int c = uart_getc_sync();
		if (c == -1)
		break;
        if (c == '\b' || c == 0x7f)
            printf("\b \b");
        else if (c == '\r' || c == '\n')
            printf("\r\n");
        else
            printf("%c", c);
	}
}
```

每次 `printf()` 都要经过格式化、获取打印锁、输出、释放打印锁的流程，是比较大的开销。可以先将读取到的字符放入一个有容量限制的缓冲区，在其中完成退格和换行字符的转换，然后设计一个 `console_write(buf, len)` 函数，一次性获取打印锁并批量输出。

这个优化对正常逐字输入的收益可能不大，但对于一次性粘贴大量字符的场景会更加有效。



## 实现uart输出的上半部和下半部

普通的uart处理流程存在一个问题：：在中断处理期间调用 `printf()`，而 `printf()` 最终又需要不断轮询 UART，等待串口能够发送数据。

整个过程中始终持有锁，CPU 的普通中断处于关闭状态。这意味着如果串口输出比较慢，就会影响其他中断的响应，例如时钟中断。可以借鉴 Linux 中断上半部与下半部的设计思想，将其拆成两个阶段。

![img](pictures/lab3/uart-interrupt-halves.svg)

注：在没有实现进程调度时，先在main中实现简化版的下半部。在有实现进程调度的分支中再实现完成版本。

这里的核心想法是，中断处理程序应当尽可能短，只完成必须立即执行的操作，将耗时工作推迟处理，从而提高系统整体的中断响应能力。

现在的代码处理流程是这样的：

![image-20261201124833539](pictures/lab3/uart-echo-flow.png)

具体来说，先建立一个环形缓冲区：

```c
enum { RX_CAPACITY = 512, RX_BATCH = 32, TX_FIFO_BURST = 16 };
static uint8 rx_ring[RX_CAPACITY];
static unsigned int rx_head, rx_tail;
```

在上半部，我们每次限制读取32个字符，如果环形缓冲区慢了就关闭中断，防止中断被错误的反复触发：

```c
void uart_intr(void)
{
    for (unsigned int i = 0; i < RX_BATCH; i++) {
        if (rx_head - rx_tail == RX_CAPACITY)
            break;

        int c = uart_getc_sync();

        if (c < 0)
            break;

        rx_ring[rx_head % RX_CAPACITY] = (uint8)c;
        rx_head++;
    }

    if (rx_head - rx_tail == RX_CAPACITY)
        WriteReg(IER, 0);
}
```

在下半部，我们建立一个缓冲区buf，来把共享缓冲区中的数据复制到buf中来进一步处理，此后便可以开中断来运行：

```c
void uart_echo_poll(void)
{
    uint8 buf[RX_BATCH];

    push_off();

    if (rx_head == rx_tail) {
        asm volatile("wfi" ::: "memory");
    }

    unsigned int n = read_batch(buf);

    pop_off();

    echo_batch(buf, n);
}
```

同时，利用uart_try_write来批量输出，减少printf轮询等待的时间：

```c
unsigned int n = len < TX_FIFO_BURST
               ? len : TX_FIFO_BURST;
```

```c
static void flush(struct printbuf *out)
{
    if (!out->locked) {
        spinlock_acquire(&print_lk);
        out->locked = true;
    }

    unsigned int pos = 0;

    while (pos < out->len) {
        pos += uart_try_write(
            out->data + pos,
            out->len - pos
        );
    }

    out->len = 0;
}
```

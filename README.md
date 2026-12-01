# lab6

下面是我个人做的一些优化

## 优化睡眠机制，避免反复唤醒

普通方案的`timer_wait()` 通过循环检查已经过去的 ticks，在未达到指定时间时继续睡眠。而 `timer_update()` 每次更新 ticks 后都会调用 `proc_wakeup(&ticks)`，唤醒所有等待时钟的进程。

假设一个进程调用 `sleep(30)`：

![image-20261201190012415](picture/lab6/optimizations/timer-sleep.png)

具体方法是， 在 PCB 中新增一个字段：

```c
uint64 wakeup_tick;
```

进程睡眠时记录目标唤醒时间：

```c
p->wakeup_tick = timer_get_ticks() + ntick;
```

时钟中断更新 ticks 后，仅唤醒满足以下条件的进程：

```c
if (p->state == SLEEPING &&
    p->sleep_space == timer_channel &&
    ticks >= p->wakeup_tick)
{
    p->state = RUNNABLE;
}
```

更进一步，可以使用按唤醒时间排序的链表，避免每次时钟中断都遍历整个进程数组。



## 使用就绪队列替代循环扫描进程数组

普通方案的调度器采用循环扫描，每次遍历进程数组时都需要获取各个进程的自旋锁，检查其是否处于 `RUNNABLE` 状态。这样的最坏时间复杂度是O(n)

![image-20261201190627614](picture/lab6/optimizations/scheduler-scan.png)

我们可以维护一个就绪队列，当进程进入 `RUNNABLE` 状态时，将其加入就绪队列；调度器直接从队首获取进程；时间片耗尽的进程重新进入队尾。

但是全局就绪队列也会带来新的问题：多个 CPU 需要竞争同一把队列锁。

因此我们还需要进一步采用：

- 每个 CPU 维护独立的就绪队列。
- 尽量让进程在原来的 CPU 上继续运行，提高 Cache 和 TLB 命中率。
- CPU 空闲时从其他 CPU 的队列中获取任务（Work Stealing）。

这样才是一个较优的调度算法

关键逻辑如下：

```c
// yield、wakeup、fork 完成等路径，持有 p->lk
p->state = RUNNABLE;
ready_enqueue(p); // 内部获取队列锁，防止重复入队

// scheduler：出队后释放队列锁，再获取进程锁
proc_t *p = ready_dequeue();
if (p) {
    spinlock_acquire(&p->lk);
    // 设置 RUNNING，再执行原来的上下文切换逻辑
    // ...
    spinlock_release(&p->lk);
}
```



## COW

不用说，这又是一个经典优化。

ork 时让父子进程共享已经分配的物理页，将原本可写的页标记为只读的 COW 页，而不是立即复制

```c
pte_t shared = *src;
if (shared & PTE_W) {
    shared = (shared & ~PTE_W) | PTE_COW;
    *src = shared;
}
page_incref(PTE_TO_PA(shared));
*dst = shared;
```

其中 `PTE_COW` 是拟新增的软件标记，`page_incref()` 是拟新增的物理页引用计数接口。当进程写入 COW 页时，若引用计数大于 1，则申请新页、复制内容并更新当前进程的映射；若引用计数为 1，则可直接恢复写权限。

## 缩短进程创建和回收过程的持锁时间

当前的 `proc_wait()` 持有全局 `wait_lock` 和子进程的锁时，会调用 `proc_free()`。而 `proc_free()` 需要销毁页表、释放物理页、释放 mmap 节点等。

问题在于，即使两个 CPU 正在回收完全没有关联的进程，也需要竞争同一把 `wait_lock`。

可以新增一个 `REAPING` 状态：

![img](picture/lab6/optimizations/process-reaping.svg)

这样可以将父子关系的处理和耗时的资源释放操作分离。只要保证处于 `REAPING` 状态的进程不能被调度、重复回收或重新分配，就可以将大量资源释放工作移出全局锁的临界区。

同样，`proc_fork()` 在复制大量用户页时也一直持有子进程锁。我们同样可以利用该状态，在耗时的内存复制阶段暂时释放子进程锁，避免其他 CPU 的调度器长时间自旋等待。

我们同样可以在进程创建的时候新增EMBRYO状态来减少进程创建时候的持锁时间：

![img](picture/lab6/optimizations/process-creation.svg)

在 `proc_fork()` 中，子进程可以在不持有自身锁的情况下重新按照 `wait_lock → child->lk` 的顺序获取锁，完成父子关系的建立，而不用担心子进程被提前调度。



## 避免睡眠锁的惊群效应

普通方案的`sleeplock_release()` 会调用 `proc_wakeup(lk)`，唤醒所有等待这把锁的进程。

假设有10个进程等待同一把睡眠锁：

![image-20261201191627243](picture/lab6/optimizations/sleeplock-wakeup.png)

可以为睡眠锁维护独立的 FIFO 等待队列，释放锁时只唤醒一个等待者，既减少无效调度，也能改善公平性。

在 `sleeplock_acquire()` 中，发现锁被占用时，将当前进程加入等待队列，然后使用原有的 `proc_sleep()` 进入睡眠。在释放锁时只从队首取出一个进程

```c
// 已持有 lk->lock，并验证当前进程是锁的持有者
lk->locked = 0;
lk->pid = 0;
proc_t *p = waitq_pop(&lk->waiters);
if (p)
    wake_one(p, lk); // 持有 p->lk，检查睡眠位置后置 RUNNABLE
spinlock_release(&lk->lock);
```

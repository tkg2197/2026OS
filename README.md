# lab4

以下是我的一些个人优化



## 利用 ASID 避免频繁刷新 TLB

进程切换的过程中，刷新TLB是一项很大的开销。而在普通实现中，`trampoline.S` 的 `user_vector` 和 `user_return` 中，切换页表都需要执行：

```c
csrw satp, t1
sfence.vma zero, zero
```

这意味着，每次系统调用、用户态时钟中断，都需要进行两次全量 TLB 刷新。这不仅有刷新指令本身的开销，还会增加后续访问内存时的页表遍历次数。

实际上，risc_v已经设计了ASID字段来解决这个问题，但是普通方案中并没有利用起来这个字段。我们完全可以利用ASID来区分不同进程的TLB表项，避免全量的TLB刷新。不过这在单进程的lab4比较容易实现，但是到了lab6会比较复杂。

![image-20261201135709362](pictures/lab4/optimizations/image-20261201135709362.png)

下面来具体讲解一下怎么实现。

### 单进程

我们都知道，在使用ASID的情况下，TLB表项的查找逻辑是：

```c
(ASID, VPN) → PPN
```

首先，在 `proc_make_first()` 中，用户页表构造完成后，会执行：

```c
p->user_satp = MAKE_SATP(p->pgtbl);

if (cpu->max_asid) {
    p->user_satp |= USER_ASID << SATP_ASID_SHIFT;
    sfence_vma_asid(USER_ASID);
}
```

给新进程分配asid。对于lab4和lab5，内核页表的asid是0，用户页表的asid是1

![image-20261201143700173](pictures/lab4/optimizations/image-20261201143700173.png)

这样，在trampoline.S中，我们就可以利用用户进程的asid是否为1来判断是否启动了asid。如果启用，那么在用户和内核页面的切换过程中甚至不需要刷新TLB：

```c
.macro fence_if_untagged user_satp
    slli t2, \user_satp, 4
    srli t2, t2, 48
    bnez t2, 1f
    sfence.vma zero, zero
1:
.endm
```

相当于：

```c
uint64 asid = (user_satp >> 44) & 0xffff;

if (asid == 0)
    sfence_vma();
```

这样，普通系统调用和用户态设备中断的往返过程中，就可以省去原来的两次显式全量刷新。

```c
ld t1, 0(a0)

csrrw t2, satp, t1

fence_if_untagged t2

jr t0
```

```c
csrw satp, a1

fence_if_untagged a1
```

而如果用户页表被修改，也只需要刷新对应asid的TLB表项：

```c
sfence_vma_asid(USER_ASID);
```



### 多进程

到了 Lab6，情况变得复杂了，因为除了用户态和内核态切换，还会发生：

- 不同用户进程之间的切换。
- 进程退出后 ASID 被新进程复用。
- 同一进程迁移到不同 CPU。
- 硬件支持的 ASID 数量不足。
- 页表修改后，其他 CPU 上仍然存在旧的 TLB 表项。

目前只是实现了一套比较轻量级的asid管理方式。

首先，我们根据进程槽位的下标来确定对应的asid：

```c
p->slot_asid = (uint16)(p - proc_list + 1);
p->tlb_clean_harts = 0;
```

![image-20261201150046058](pictures/lab4/optimizations/image-20261201150046058.png)

在这种设计下，**普通的进程切换不需要刷新TLB**,因为进程之间的asid互不相同，查询TLB时并不会相互干扰。

需要刷新的第一种情况是一个进程退出后槽位被新的进程占据。在这种情况下，如果不刷新，新进程有可能错误的访问旧进程的TLB。所以需要刷新。

目前设计利用在`proc_alloc()` 每次分配进程时，都会执行：

```c
p->tlb_clean_harts = 0;
```

这个变量的含义就是：**哪些 CPU 已经针对当前进程的最新页表完成了 TLB 同步。**

将它置零，意味着所有 CPU 在下一次运行这个新进程之前，都需要重新同步对应的 ASID。

因此即使 ASID 被复用，也不会错误地访问旧进程的物理内存。

具体来说，这个变量是一个64位图，每一位对应一个hart:

![image-20261201150648503](pictures/lab4/optimizations/image-20261201150648503.png)

而在trap_user返回用户态时，不再像之前那样直接使用预先计算好的 `p->user_satp`，而是通过 `user_satp()` 函数动态生成。

```c
uint64 hart_bit = 1ULL << r_tp();

if (!(p->tlb_clean_harts & hart_bit)) {
    sfence_vma_asid(asid);
    p->tlb_clean_harts |= hart_bit;
}
```

如果当前 CPU 对应的位置是 0，就说明可能存在过期的 TLB 表项，需要进行一次 ASID 定向刷新，然后将该位置为 1。

同时，现在的实现采用**TLB惰性失效机制**。每次用户页表改变时，不立即执行`sfence.vma`，只是将位图置零。

```c
static void user_table_changed(pgtbl_t table)
{
    proc_t *p = myproc();
    if (p && p->pgtbl == table)
        p->tlb_clean_harts = 0;
}
```

下次任何 CPU 准备切换到这个用户页表时，都必须先经过 `user_satp()` 的检查，保证不会使用过期的TLB表项。



## 在处理系统调用期间允许设备中断

普通方案中处理系统调用的过程中始终处于关中断状态：

```c
if (cause == 8)
{
    p->tf->user_to_kern_epc += 4;

    if (p->tf->a7 == SYS_helloworld)
    {
        printf("proczero: hello world!\n");
        p->tf->a0 = 0;
    }
}
```

如果系统调用需要执行大量计算或者进行 I/O 操作，那么当前 CPU 在整个系统调用期间都无法响应普通的 S-mode 设备中断，这是不好的。

实际上，我们可以在完成用户现场保存后、处理系统调用前开启中断：

```c
if (cause == 8)
{
    p->tf->user_to_kern_epc += 4;

    intr_on();

    // 处理系统调用
}
```

`trap_user_return()` 本身就会关闭中断，所以可以在那里重新进入关中断状态。

![image-20261201140912462](pictures/lab4/optimizations/image-20261201140912462.png)

考虑到在处理系统调用之前就已经保存好了stvec,sepc等关键寄存器的值，此时完全可以中断后正确的继续回来执行，所以此时可以开中断。



## 减少trapframe中的重复赋值

每次返回用户态之前，都需要执行以下操作：

```c
p->tf->user_to_kern_satp = r_satp();
p->tf->user_to_kern_sp = p->kstack + PGSIZE;
p->tf->user_to_kern_trapvector = (uint64)trap_user_handler;
p->tf->user_to_kern_hartid = mycpuid();
```

但这些信息并不是每次都发生变化。

| 字段                      | 什么时候发生变化         |
| ------------------------- | ------------------------ |
| `user_to_kern_satp`       | 内核页表发生变化         |
| `user_to_kern_sp`         | 进程内核栈发生变化       |
| `user_to_kern_trapvector` | 陷阱处理函数入口发生变化 |
| `user_to_kern_hartid`     | 进程迁移到其他 CPU       |

在 Lab4 中，proczero 始终在 CPU0 上运行，这四个字段实际上都是固定的。

因此可以将它们移到 `proc_make_first()` 中初始化，而不必在每次返回用户态时重新写入。

这样每次 trap 往返都能减少四次字段写入，以及读取 `satp` 和获取 CPU 编号等相关操作。

到了 Lab6，只需要在进程迁移等相应事件发生时更新相关字段即可。

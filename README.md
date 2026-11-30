# LAB-5: 系统调用流程建立 + 用户态虚拟内存管理

[查看五项课程测试的 QEMU 与实板结果](#课程测试结果2026-11-30)

**前言**

在lab-4中, 我们初步实现了第一个用户进程`proczero`

它通过`sys_helloworld`系统调用, 利用内核的系统服务发出了"第一声啼哭"

本次实验的核心目的是完善和发展`proczero`, 具体包括两个方面:

- 赋予`proczero`更强的内存掌控能力, 包括堆、栈、离散映射三个部分

- 赋予`proczero`完善的请求服务能力, 建立真正的系统调用流程

## 代码组织结构

```
ECNU-OSLAB-2025-TASK
├── LICENSE        开源协议
├── .vscode        配置了可视化调试环境
├── registers.xml  配置了可视化调试环境
├── .gdbinit.tmp-riscv xv6自带的调试配置
├── common.mk      Makefile中一些工具链的定义
├── Makefile       编译运行整个项目 (CHANGE, PLATFORM=qemu/vf2)
├── kernel.ld      定义了内核程序在链接时的布局 (CHANGE, 条件编译入口地址)
├── pictures       README使用的图片目录 (CHANGE, 日常更新)
├── spec           系统规格与各实验验收契约
│   ├── design.yaml (CHANGE, Lab5总体设计)
│   ├── modules     模块契约
│   │   ├── arch.yaml
│   │   ├── boot.yaml
│   │   ├── console.yaml
│   │   ├── lock.yaml
│   │   ├── memory.yaml
│   │   ├── process.yaml
│   │   ├── syscall.yaml (NEW)
│   │   ├── toolchain.yaml
│   │   ├── trap.yaml
│   │   ├── user.yaml
│   │   ├── usertrap.yaml
│   │   └── uvm.yaml (NEW)
│   └── patches     各实验增量与验收场景
│       ├── lab1.yaml
│       ├── lab2.yaml
│       ├── lab3.yaml
│       ├── lab4.yaml
│       └── lab5.yaml (NEW)
├── README.md      实验指导书 (CHANGE, 日常更新)
└── src            源码
    ├── kernel     内核源码
    │   ├── arch   RISC-V相关
    │   │   ├── method.h
    │   │   ├── mod.h
    │   │   └── type.h (TODO, NCPU与FIRST_HART)
    │   ├── boot   机器启动
    │   │   ├── entry.S (CHANGE, Image头与次级入口)
    │   │   └── start.c (CHANGE, boot_hartid)
    │   ├── lock   锁机制
    │   │   ├── spinlock.c
    │   │   ├── method.h
    │   │   ├── mod.h
    │   │   └── type.h
    │   ├── lib    常用库
    │   │   ├── cpu.c
    │   │   ├── print.c
    │   │   ├── uart.c (CHANGE, 开发板寄存器宽度)
    │   │   ├── utils.c
    │   │   ├── method.h (CHANGE)
    │   │   ├── mod.h
    │   │   └── type.h (TODO, UART)
    │   ├── mem    内存模块
    │   │   ├── pmem.c
    │   │   ├── kvm.c
    │   │   ├── uvm.c (TODO, 用户态虚拟内存管理主体)
    │   │   ├── mmap.c (TODO, mmap节点资源仓库)
    │   │   ├── method.h (CHANGE, 日常更新)
    │   │   ├── mod.h
    │   │   └── type.h (TODO, KERNEL_BASE与PTE_MACHINE)
    │   ├── trap   陷阱模块
    │   │   ├── plic.c (CHANGE)
    │   │   ├── timer.c
    │   │   ├── trap_kernel.c (CHANGE, boot_hartid)
    │   │   ├── trap_user.c (TODO, 系统调用处理 + pagefault处理)
    │   │   ├── trap.S
    │   │   ├── trampoline.S
    │   │   ├── method.h
    │   │   ├── mod.h (CHANGE, 日常更新)
    │   │   └── type.h (TODO, INTERVAL与PLIC)
    │   ├── proc   进程模块
    │   │   ├── proc.c (TODO, proczero->mmap初始化)
    │   │   ├── swtch.S
    │   │   ├── method.h
    │   │   ├── mod.h
    │   │   └── type.h (CHANGE, 进程结构体里新增mmap字段)
    │   ├── syscall 系统调用模块
    │   │   ├── syscall.c (NEW, 系统调用通用逻辑)
    │   │   ├── sysfunc.c (TODO, 各个系统调用的处理逻辑)
    │   │   ├── method.h (NEW)
    │   │   ├── mod.h (NEW)
    │   │   └── type.h (NEW)
    │   └── main.c (CHANGE, boot_hartid)
    └── user       用户程序
        ├── initcode.c (CHANGE, 按照测试需求来设置)
        ├── sys.h
        ├── syscall_arch.h
        └── syscall_num.h (CHANGE, 日常更新)
```

**标记说明**

**NEW**: 新增源文件, 直接拷贝即可, 无需修改

**CHANGE**: 旧的源文件发生了更新, 直接拷贝即可, 无需修改

**TODO**: 你需要实现新功能 / 你需要完善旧功能

## 从QEMU走向VisionFive2

本次实验默认在QEMU上完成, 同时也要把**当前内核已经具备的全部功能**做到**VisionFive2**(昉 星光2)开发板上

开发板链接: https://www.starfivetech.com/site/boards

这不是另一份内核。启动、时钟、串口、中断、物理内存、页表、锁、进程和系统调用, 在开发板上都要能工作。后面任务1到任务5的测试同样要在开发板上跑通

开发板沿用板上已有的OpenSBI和U-Boot, 不需要自己编译或刷写固件

核数、hart编号、内核加载地址、UART/PLIC的访问方式和中断号、时钟频率, 请查阅芯片手册、板上DTB或U-Boot的`bdinfo`, 不要照搬QEMU的数字

### 第0步: 编译

QEMU是默认平台:

```
make
make run
```

产物位于`target/qemu/kernel/kernel-qemu.elf`

开发板需要显式选择平台:

```
make PLATFORM=vf2
```

产物位于`target/vf2/kernel/kernel-vf2.elf`和同目录的`kernel-vf2.bin`

`make run PLATFORM=vf2`不会启动QEMU, 请用U-Boot的`booti`加载`kernel-vf2.bin`

### 第1步: OpenSBI、条件编译和平台常量

当前内核从OpenSBI交接后一直运行在S-mode, 不再自己做M-mode委托

我们希望同时兼容QEMU和VisionFive2, 编译开发板内核时会加上`CFLAGS += -DVISIONFIVE2`

```c
#ifdef VISIONFIVE2
// 开发板一侧的常量, 请查阅手册或DTB后填写
#else
// QEMU一侧已经给出
#endif
```

请你完成开发板一侧的常量, 以及`spec/design.yaml`里`machine.platforms.vf2`的各个字段:

- `src/kernel/arch/type.h` 的`NCPU`、`FIRST_HART`

- `src/kernel/mem/type.h` 的`KERNEL_BASE`、`PTE_MACHINE`

- `src/kernel/trap/type.h` 的`INTERVAL`、`PLIC_SCONTEXT`

- `src/kernel/lib/type.h` 的`Reg`、`UART_IRQ`

- `kernel.ld` 的 VISIONFIVE2 链接起点, 必须和`KERNEL_BASE`一致

填写前`make PLATFORM=vf2`过不了编译, 这是正常的

### 第2步: 内核启动路径

启动核的路径是: **OpenSBI** -> **entry.S 的 _entry** -> **start.c** -> **main.c**

其他有效hart由启动核通过SBI HSM唤醒, 从`_entry_secondary`进入, 不会再次清BSS

请查阅开发板的hart布局后再填写`NCPU`和`FIRST_HART`。有效hart满足`FIRST_HART <= hartid < NCPU`, 用物理hart ID做下标, 不要改成逻辑编号

`boot_hartid`记录实际启动的那个hart, 不要求它固定为0。`start.c`里请你完成`w_tp`并进入`main`

### 第3步: 时钟

S-mode通过`r_time`读时间, 通过`sbi_set_timer`设置下一次绝对时间。每个hart都要处理自己的时钟中断, 只有启动核更新共享的`ticks`

`timer_init`已经给出。请你填写`INTERVAL`, 让两套平台都大约0.1s触发一次, 并完成`timer_create`、`timer_update`、`timer_get_ticks`

`timer_interrupt_handler`里请补上`sbi_set_timer(r_time() + INTERVAL)`, 否则同一拍中断会连打

### 第4步: 串口和PLIC

本实验在开发板上直接访问UART和PLIC, 不使用SBI legacy console

`uart_init`、`uart_enable_rx_interrupt`和`plic_inithart`已经给出。请查阅手册或DTB, 填写`Reg`、`UART_IRQ`、`PLIC_SCONTEXT`

开发板的串口沿用U-Boot已经正常工作的配置, 内核不要重配波特率。RX中断只在本核PLIC、stvec、SEIE就绪后由启动核打开一次, 不要打开TX空中断

请你完成`external_interrupt_handler`: claim到UART就交给`uart_intr`, 非零IRQ处理完必须complete

`trap_kernel_handler`里请接上S-mode时钟中断和S-mode外部中断。`uart_intr`的退格和换行编辑仍按原实验要求补全

### 第5步: 页表项和内存映射

请查阅手册后填写`KERNEL_BASE`和`PTE_MACHINE`

`vm_mappages`给叶项赋值时, 在原有权限和`PTE_V`之外还要带上`PTE_MACHINE`; 非叶项仍然只设置`PTE_V`

`kvm_init`仍要完成UART首4KiB和完整PLIC的映射, 以及内核代码、数据、可分配区。`sbi_remote_sfence_vma`已经提供, 当前单用户阶段不要求每次改页表都做远程刷新

`pmem_init`等物理内存函数同样要在开发板上工作, 管理窗口不要和固件、U-Boot、DTB打架

### 第6步: 锁、进程和系统调用

自旋锁、用户页表、copyin/copyout、brk、mmap、syscall 这些空函数, 开发板上也要全部实现

启动核创建并进入唯一用户进程, 辅助hart完成本地初始化后留在可响应中断的`wfi`。不要为开发板另写一套用户程序

### 第7步: 加载和上板

加载前请用手册、DTB和`bdinfo`确认: 串口已经能输出, DRAM布局和内核窗口不冲突, 匹配板卡的DTB放在内核管理窗口外面。内核不解析DTB

地址请自己填, 不要套用QEMU的数字:

```
setenv kernel_addr_r <与KERNEL_BASE一致的地址>
setenv fdt_addr_r <管理窗口外的DTB地址>
```

**从存储加载** (先用`mmc list`和`part list`确认设备和分区, 下面的1:1只是写法示例):

```
load mmc 1:1 ${kernel_addr_r} kernel-vf2.bin
load mmc 1:1 ${fdt_addr_r} <与板卡匹配的.dtb>
booti ${kernel_addr_r} - ${fdt_addr_r}
```

**从TFTP加载** (`ipaddr`和`serverip`按实验室网络设置, 不要`saveenv`):

```
tftpboot ${kernel_addr_r} kernel-vf2.bin
tftpboot ${fdt_addr_r} <与板卡匹配的.dtb>
booti ${kernel_addr_r} - ${fdt_addr_r}
```

加载失败就停下来, 不要booti内存里的旧镜像

期望每个有效hart各打印一次启动信息, 手册或DTB里不跑内核的hart不应出现

## 任务1：用户态和内核态的数据迁移

回忆一下上个实验的`sys_helloworld`系统调用, 它的作用是让内核输出`"hello world"`

一个明显的问题: 用户态程序无法向内核程序传递参数, 导致系统服务非常僵硬和受限

我们可以从普通函数的参数传递获得启示, 传参方法无非两种:

- 直接传递值: `add(int a, int b)`, 本质是将参数值放到寄存器里

- 基于地址做间接传递: `strcmp(char *s1, char *s2, int len)`, 本质是将地址放到寄存器里

通过阅读`user/syscall_arch.h`, 可以发现系统调用编号默认放在a7寄存器, a0到a5寄存器则是存放参数

```c
static inline long __syscall6(long n, long a, long b, long c, long d, long e, long f)
{
    register long a7 __asm__("a7") = n;
    register long a0 __asm__("a0") = a;
    register long a1 __asm__("a1") = b;
    register long a2 __asm__("a2") = c;
    register long a3 __asm__("a3") = d;
    register long a4 __asm__("a4") = e;
    register long a5 __asm__("a5") = f;
    __asm_syscall("r"(a7), "0"(a0), "r"(a1), "r"(a2), "r"(a3), "r"(a4), "r"(a5))
}
```

内核可以通过访问`proc->tf->ax`直接拿到这些参数 (trapframe实在太好用了~)

- 对于值传递, `arg_uint32`和`arg_uint64`可以很好地完成任务

- 对于地址传递, 必须考虑用户地址空间和内核地址空间不匹配的问题:

**用户传入的地址空间是基于用户页表的, 但是进入内核后使用的是内核页表**

解决这个问题需要手动查询用户页表, 找到虚拟地址对应的物理地址, 之后再做数据迁移

请你完成`kernel/mem/uvm.c`的第一部分, 包括`uvm_copyin`、`uvm_copyout`、`uvm_copyin_str`三个部分

随后, 你需要补全`trap_user_handler`中的系统调用的处理逻辑:

- 调用`syscall`进行分类跳转

- 补全三个具体的处理逻辑 `sys_copyin`、`sys_copyout`、`sys_copyinstr`

- 注意: 这三个系统调用只服务于本次测试, 不是长期保存的系统调用

## 测试1：用户态和内核态的数据迁移

测试逻辑:

- 用户读取内核中的数组 (1 2 3 4 5)

- 用户将读到的数组传递给内核, 内核收到后打印出来

- 用户将自己的字符串传递给内核, 内核收到后打印出来

```c
// in initcode.c
#include "sys.h"

int main()
{
    int L[5];
    char* s = "hello, world";
    syscall(SYS_copyout, L);
    syscall(SYS_copyin, L, 5);
    syscall(SYS_copyinstr, s);
    while(1);
    return 0;
}
```

测试结果见`picture/test-1.png`

## 任务2：堆的手动管理与栈的自动管理

上次实验中, 栈空间被设置为4KB, 堆空间被设置为0KB, 对于非常简单的`initcode.c`是足够的

然而, 现实世界的应用程序需要可以动态增长的栈和堆, 本次实验我们做一个初步的实现

### 堆的管理是手动的

**堆-HEAP**为用户提供了一块连续的大范围内存空间, 它的生长方向的是低地址到高地址

内核给用户程序提供了一个`sys_brk`系统调用, 允许用户改变堆顶的位置

`sys_brk`的效果可以进一步分为:

- 空间增加: old_heap_top < new_heap_top

- 空间减少: old_heap_top > new_heap_top

- 空间不变: old_heap_top == new_heap_top

- 查询当前栈顶: new_heap_top == 0

涉及内存页面的申请释放、用户页表的修改、`proc->heap_top`的更新

请你完成`sys_brk`、`uvm_heap_grow`、`uvm_heap_ungrow`几个函数

### 栈的管理是自动的

**栈-STACK**为用户的临时变量和函数执行提供了一块连续的内存空间, 它的生长方向是高地址到低地址

用户程序无需显式地管理栈空间, 由内核根据用户需要进行自动管理 (自动的内存申请和映射)

内核不会在进程初始化时直接分配一个很大的栈空间 (默认分配4KB), 而是根据程序运行的需要逐步分配足够大的空间

当用户读或写一块未分配的地址空间时, 会触发**13号异常(Load Page Fault)** / **15号异常(Store/AMO Page Fault)**

我们在`trap_user_handler`里识别这两种异常, 然后调用`uvm_ustack_grow`来处理缺页异常

`uvm_ustack_grow`首先判断发生page fault的地址 (放在stval寄存器) 是否是合理的栈扩展地址

确认合法性后: 申请物理页面、修改用户页表、更新`proc->ustack_npage`

需要提醒的是: 一次可以扩展多个页面, 扩展后不会发生收缩 (和堆的管理不同)

### 边界检查

需要提醒的是: 我们在栈和堆的中间区域里, 划分了一段地址空间作为离散内存空间的区域 (mmap_region)

这块区域的起点地址被定义为`MMAP_BEGIN`, 终点被定义为`MMAP_END` (in `kernl/mem/type.h`)

因此, 栈的生长不应该越过`MMAP_END`, 堆的生长不应该越过`MMAP_BEGIN`

mmap_region的详细介绍放在任务3和和任务4, 这里只需要注意边界检查即可

## 测试2：堆的手动管理与栈的自动管理

**堆的管理**

```c
// in initcode.c
#include "sys.h"

#define PGSIZE 4096

int main()
{
    long long heap_top = 0;

    heap_top = syscall(SYS_brk, 0);
    heap_top = syscall(SYS_brk, heap_top + PGSIZE * 9);
    heap_top = syscall(SYS_brk, heap_top);
    heap_top = syscall(SYS_brk, heap_top - PGSIZE * 5);

    while(1);
    return 0;
}
```

你需要在`sys_brk`中增加一些调试性输出

测试结果见`picture/test-2(1)(2).png`

**栈的管理**

函数内定义非static的长数组就能让栈的大小超过4KB

你也可以通过深度函数递归来实现类似的效果 (比如汉诺塔问题)

```c
// in initcode.c
#include "sys.h"

#define PGSIZE 4096

int main()
{
    char tmp[PGSIZE * 4];

    tmp[PGSIZE * 3] = 'h';
    tmp[PGSIZE * 3 + 1] = 'e';
    tmp[PGSIZE * 3 + 2] = 'l';
    tmp[PGSIZE * 3 + 3] = 'l';
    tmp[PGSIZE * 3 + 4] = 'o';
    tmp[PGSIZE * 3 + 5] = '\0';

    syscall(SYS_copyinstr, tmp + PGSIZE * 3);

    tmp[0] = 'w';
    tmp[1] = 'o';
    tmp[2] = 'r';
    tmp[3] = 'l';
    tmp[4] = 'd';
    tmp[5] = '\0';

    syscall(SYS_copyinstr, tmp);

    while (1);
    return 0;
}
```

你需要在`trap_user_handler`中增加一些调试性输出

测试结果见`picture/test-3.png`

## 任务3: mmap_region_node 仓库管理

应用程序有了堆和栈就足够了吗? 应用程序有时需要临时申请一块内存空间, 过一会就释放掉

- 用栈来申请的话无法手动释放 (释放函数里数组占用的空间?)

- 用堆来申请的话可能面临碎片化风险 (堆更适合管理大片逻辑连续的内存空间)

因此, 我们需要设计一种可以动态申请释放的离散内存资源管理方法

直观的想法就是链表结构: 将多个内存资源节点通过链表链接在一起, 在进程结构体里存储表头!

说明: 在真实的操作系统里, 堆、栈、内存映射区的细节和定位与我们这里说的有所区别

结构体 `mmap_region_t` 用于描述一块连续地址空间, 它起始于`begin`, 包括`npages`个页面

进程会记录地址空间中的第一个`mmap_region_t`, 各个资源节点通过`next`指针串联 (构成单链表)

**特别提醒: mma_region_t 描述的是已分配出去的空间, 和2024版本是反过来的!**

```c
/* mmap_region 描述了一个 mmap区域 */
typedef struct mmap_region
{
    uint64 begin;             // 起始地址
    uint32 npages;            // 管理的页面数量
    struct mmap_region *next; // 链表指针
} mmap_region_t;
```

理解这部分后我们继续考虑另一个问题: `mmap_region_t`结构体本身也是一种资源

我们规定OS内核可以提供`N_MMAP`个这样的结构体, 各个进程需要有序获取该资源

为了保证各个进程可以高效和有序地共享这种资源, 我们在`kernel/mem/mmap.c`里维护了一个资源仓库

```c
/* mmap_region_node 是 mmap_region 在仓库里的包装 */
typedef struct mmap_region_node
{
    mmap_region_t mmap;
    struct mmap_region_node *next;
} mmap_region_node_t;


// mmap_region_node_t 仓库(单向链表) + 链表头节点(不可分配) + 保护仓库的自旋锁
static mmap_region_node_t node_list[N_MMAP];
static mmap_region_node_t list_head;
static spinlock_t list_lk;
```

具体来说:

- 首先将 `mmap_region_t` 包装为 `mmap_region_node_t`, 以维护资源仓库的单链表结构

- 然后通过全局的自旋锁 `list_lk` 确保任何时候只有一个进程在获取资源或释放资源

- 提供`mmap_init`、`mmap_region_alloc`、`mmap_region_free`作为资源仓库的对外接口

## 测试3: mmap_region_node 仓库管理

我们先来测试一下, 作为资源仓库, 它能不能在多核竞争的条件下保证资源申请和释放的有序性

```c
// in main.c
volatile static int started = 0;
volatile static bool over_1 = false, over_2 = false;
volatile static bool over_3 = false, over_4 = false;

void* mmap_list[N_MMAP];

int main()
{
    int cpuid = r_tp();

    if(cpuid == 0) {

        print_init();
        printf("cpu %d is booting!\n", cpuid);
        pmem_init();
        kvm_init();
        kvm_inithart();
        trap_kernel_init();
        trap_kernel_inithart();

        // 初始化 + 初始状态显示
        mmap_init();
        mmap_show_nodelist();
        printf("\n");

        __sync_synchronize();
        started = 1;

        // 申请
        for(int i = 0; i < N_MMAP / 2; i++)
            mmap_list[i] = mmap_region_alloc();
        over_1 = true;

        // 屏障
        while(over_1 == false ||  over_2 == false);

        // 释放
        for(int i = 0; i < N_MMAP / 2; i++)
            mmap_region_free(mmap_list[i]);
        over_3 = true;

        // 屏障
        while (over_3 == false || over_4 == false);

        // 查看结束时的状态
        mmap_show_nodelist();

    } else {

        while(started == 0);
        __sync_synchronize();
        printf("cpu %d is booting!\n", cpuid);
        kvm_inithart();
        trap_kernel_inithart();

        // 申请
        for(int i = N_MMAP / 2; i < N_MMAP; i++)
            mmap_list[i] = mmap_region_alloc();
        over_2 = true;

        // 屏障
        while(over_1 == false || over_2 == false);

        // 释放
        for(int i = N_MMAP / 2; i < N_MMAP; i++)
            mmap_region_free(mmap_list[i]);
        over_4 = true;
    }

    while (1);
}
```

测试结果见`picture/test-4(1)(2).png`

- 第一部分的输出应该是 `node X index = X` (X从0增加到255)

- 第二部分输出应该是两股输出交替 (node从0增加到255, 一股index从255减到128, 另一股index从127减到0)

## 任务4: mmap 与 munmap

资源仓库的建立使得 `mmap_region_t` 结构体的申请和释放更加方便和安全, 服务于mmap和munamp操作

我们以mmap为例, 从系统调用出发, 梳理它的逻辑过程:

- 用户程序发出 `sys_mmap(uint64 begin, uint32 len)` 申请一块内存空间

- 调用`uvm_mmap(begin, len / PGSIZE, PTE_R | PTE_W)`进行具体处理

- `uvm_mmap()`首先创建一个新的 mmap_region_t 用于描述这块新的地址空间

- 随后将将这块 new_mmap_region 插入进程 mmap 链表的合适位置 (保持整体有序)

- 新插入的节点可能和前面的节点相邻, 可能和后面的节点相邻, 也可能同时相邻

- 考虑到仓库里资源受限的问题, 我们应该将相邻的节点进行尽可能的合并 (逻辑较为复杂, 建议你画图分析)

- 我们提供了辅助函数`mmap_merge()`用于帮助你完成这些合并, 你可以研究一下怎么用

- 合并完成后, 进行物理页申请和页表修改的步骤 (这里比较简单)

**注意: 当用户传入的begin=0时, 从头到尾扫描, 找到第一个足够大的空间即可**

**另外: 记得为proc结构体增加mmap字段, 并在proc_make_first函数中增加对应的初始化逻辑**

munmap的整体流程于mmap相近, 你应该具备举一反三的能力, 这里不做详细介绍

## 测试4: mmap 与 munmap

我们给出了测试用例用于检测uvm_mmap()和uvm_munmap()中可能的遗漏和错误

请你理解它在测试哪些情况, 以及预期的输出是什么样的

当然, 你应该补充更多测试用例, 以确保实现的完备性

```c
// in initcode.c
#include "sys.h"

// 与内核保持一致
#define VA_MAX       (1ul << 38)
#define PGSIZE       4096
#define MMAP_END     (VA_MAX - (16 * 256 + 2) * PGSIZE)
#define MMAP_BEGIN   (MMAP_END - 64 * 256 * PGSIZE)

int main()
{
    // 建议画图理解这些地址和长度的含义

    // sys_mmap 测试
    syscall(SYS_mmap, MMAP_BEGIN + 4 * PGSIZE, 3 * PGSIZE);
    syscall(SYS_mmap, MMAP_BEGIN + 10 * PGSIZE, 2 * PGSIZE);
    syscall(SYS_mmap, MMAP_BEGIN + 2 * PGSIZE,  2 * PGSIZE);
    syscall(SYS_mmap, MMAP_BEGIN + 12 * PGSIZE, 1 * PGSIZE);
    syscall(SYS_mmap, MMAP_BEGIN + 7 * PGSIZE, 3 * PGSIZE);
    syscall(SYS_mmap, MMAP_BEGIN, 2 * PGSIZE);
    syscall(SYS_mmap, 0, 10 * PGSIZE);

    // sys_munmap 测试
    syscall(SYS_munmap, MMAP_BEGIN + 10 * PGSIZE, 5 * PGSIZE);
    syscall(SYS_munmap, MMAP_BEGIN, 10 * PGSIZE);
    syscall(SYS_munmap, MMAP_BEGIN + 17 * PGSIZE, 2 * PGSIZE);
    syscall(SYS_munmap, MMAP_BEGIN + 15 * PGSIZE, 2 * PGSIZE);
    syscall(SYS_munmap, MMAP_BEGIN + 19 * PGSIZE, 2 * PGSIZE);
    syscall(SYS_munmap, MMAP_BEGIN + 22 * PGSIZE, 1 * PGSIZE);
    syscall(SYS_munmap, MMAP_BEGIN + 21 * PGSIZE, 1 * PGSIZE);

    while(1);
    return 0;
}
```

请你在`sys_mmap()`和`sys_munmap()`中增加提示性输出

```c
    proc_t *p = myproc();
    uvm_show_mmaplist(p->mmap);
    vm_print(p->pgtbl);
    printf("\n");
```

测试结果见`picture/test-5(1)(2)(3)(4)(5)(6)(7)(8).png`

## 任务5: 页表的复制与销毁

虽然目前我们只有一个进程且永不退出，但是需要为下一个实验做一些准备

你需要完成页表复制和销毁的函数 uvm_destroy_pgtbl() 和 uvm_copy_pgtbl()

需要提醒的是:

- 第一个函数考虑如何使用递归完成

- 第二个函数深入理解用户地址空间各个区域的特点

## 测试5: 页表的复制与销毁

请你参考前4个测试点的设计, 自行决定如何测试页表的复制和销毁

**尾声**

本次实验大概分成以下三个逻辑阶段:

- 首先关注如何实现用户态和内核态的数据传递 (以trapframe为媒介), 并建立规范的系统调用流程

- 随后讨论了用户态内存空间的管理: 堆、栈、mmap_region

- 最后讨论了用户页表整体的复制和销毁, 为下一个实验做准备

经过两次实验的打磨, proczero现在已经比较强大和完善了, 但是似乎有些孤单?

**我们将在下一个实验引入它的子子孙孙, 从单进程走向多进程！**

## 本分支的实现与验收

任务模板版本为 `4a0f4b7`。在 WSL Ubuntu 或 Linux 中执行以下命令，需安装 RISC-V GCC、binutils、QEMU、make、xxd 与 Python 3。

```bash
make build
make run
make build PLATFORM=vf2
python3 tests/lab5/run.py
```

默认用户程序执行指导书的测试 1，终端先显示 `1 2 3 4 5`，再显示 `hello, world`。验收脚本分开运行用户复制、`brk`、栈增长和 `mmap/munmap` 示例，并验证多核节点池以及页表复制与销毁。QEMU 使用双核，脚本也交叉构建 VF2 镜像。

VisionFive2 参数来自 JH7110 的 [Linux SoC DTS](https://github.com/torvalds/linux/blob/v6.12/arch/riscv/boot/dts/starfive/jh7110.dtsi)、[板级 DTS](https://github.com/torvalds/linux/blob/v6.12/arch/riscv/boot/dts/starfive/jh7110-common.dtsi) 及 [U-Boot 板卡配置](https://github.com/u-boot/u-boot/blob/v2024.04/include/configs/starfive-visionfive2.h)。内核从 `0x40200000` 启动，使用 `[0x40200000, 0x48200000)` 管理窗口。有效 hart 是 1–4，PLIC S-context 是 2、4、6、8。UART0 使用 IRQ 32 和 32 位寄存器访问，timebase 为 4 MHz。

默认的开发板镜像位于 `target/vf2/kernel/kernel-vf2.bin`。执行 `python3 tests/lab5/run.py --vf2-output /tmp/lab5-vf2-images` 可保留各用例的交叉编译镜像。

## 课程测试结果（2026-11-30）

基于 `83858f9`，五项课程测试在双核 QEMU 8.2.2 和 VisionFive 2 v1.3B 实板上均通过。

| 课程测试 | 两个平台的实测结果 |
| --- | --- |
| 1. 用户态与内核态数据传递 | `copyout` 将数组写入用户空间，`copyin` 读回并打印 `1 2 3 4 5`，`copyinstr` 读回字符串 `hello, world`。 |
| 2. 堆调整与栈增长 | 堆顶从 `0x2000` 扩到 `0xb000`，重复请求后仍为 `0xb000`，随后缩到 `0x6000`。用户栈从 1 页增至 2 页，再增至 5 页，两次写入的字符串均能读回。 |
| 3. 多核节点池 | 并发申请的 256 个节点互不重复，耗尽时再申请返回空指针。全部归还后，空闲链表中索引 0–255 各出现一次。 |
| 4. `mmap` 与 `munmap` | 逐次检查 7 次映射和 7 次解除映射后的区间。14 次均与预期一致，覆盖相邻区间合并、中间拆分和边界收缩，最后区间链表为空。 |
| 5. 页表复制与销毁 | 副本读出原页内容 `A`，在副本写入 `B` 并销毁副本后，原页仍能读出 `A`。内核输出 `VM PASS`。 |

### QEMU 双核

执行上面的 `python3 tests/lab5/run.py`，脚本分别启动各用例并交叉编译开发板镜像。第二张图按调用顺序列出了实际映射区间，页号相对 `MMAP_BEGIN`，右端点不包含在区间内。

![QEMU 串口输出、节点池与页表检查，以及开发板镜像构建结果](picture/lab5/2026-11-30/qemu-vf2-build.png)

![QEMU 上七次 mmap 和七次 munmap 后的区间变化](picture/lab5/2026-11-30/mmap-munmap.png)

### VisionFive 2 v1.3B 实板

先单独验证用户态数据传递和 UART 回显，再将四段课程用户程序与节点池、页表检查放进同一个测试镜像。U-Boot 通过串口将镜像加载到内存 `0x40200000`，校验 CRC32 为 `74b45d19`，并使用与板型匹配的设备树启动。串口记录了 hart 1、2、3、4 各启动一次。

![实板型号、镜像校验、四核启动、用户程序输出和时钟采样](picture/lab5/2026-11-30/vf2-boot-and-vm.png)

实板还逐字节验证了 UART 的字符、退格和换行回显。两次采样相隔约 1.25 秒，时钟计数从 22 增至 35。切换测试时，固件曾报告无法读取电源管理寄存器，软件重启失败。重新上电后，组合镜像完成了上表全部五项测试。

![实板五项测试、串口与时钟检查，以及十四次映射区间核对结果](picture/lab5/2026-11-30/vf2-test-results.png)

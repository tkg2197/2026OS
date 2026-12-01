#pragma once
#include "../arch/type.h"
#include "../lock/type.h"

// 同优先级的上下文
typedef struct context
{
    uint64 ra; // 返回地址
    uint64 sp; // 栈指针

    // callee-saved通用寄存器
    uint64 s0;
    uint64 s1;
    uint64 s2;
    uint64 s3;
    uint64 s4;
    uint64 s5;
    uint64 s6;
    uint64 s7;
    uint64 s8;
    uint64 s9;
    uint64 s10;
    uint64 s11;
} context_t;

// 跨优先级的上下文
typedef struct trapframe
{
    /*   0 */ uint64 user_to_kern_satp;       // kernel page table
    /*   8 */ uint64 user_to_kern_sp;         // top of process's kernel stack
    /*  16 */ uint64 user_to_kern_trapvector; // usertrap()
    /*  24 */ uint64 user_to_kern_epc;        // saved user program counter
    /*  32 */ uint64 user_to_kern_hartid;     // saved kernel tp

    // 全部通用寄存器
    /*  40 */ uint64 ra;
    /*  48 */ uint64 sp;
    /*  56 */ uint64 gp;
    /*  64 */ uint64 tp;
    /*  72 */ uint64 t0;
    /*  80 */ uint64 t1;
    /*  88 */ uint64 t2;
    /*  96 */ uint64 s0;
    /* 104 */ uint64 s1;
    /* 112 */ uint64 a0;
    /* 120 */ uint64 a1;
    /* 128 */ uint64 a2;
    /* 136 */ uint64 a3;
    /* 144 */ uint64 a4;
    /* 152 */ uint64 a5;
    /* 160 */ uint64 a6;
    /* 168 */ uint64 a7;
    /* 176 */ uint64 s2;
    /* 184 */ uint64 s3;
    /* 192 */ uint64 s4;
    /* 200 */ uint64 s5;
    /* 208 */ uint64 s6;
    /* 216 */ uint64 s7;
    /* 224 */ uint64 s8;
    /* 232 */ uint64 s9;
    /* 240 */ uint64 s10;
    /* 248 */ uint64 s11;
    /* 256 */ uint64 t3;
    /* 264 */ uint64 t4;
    /* 272 */ uint64 t5;
    /* 280 */ uint64 t6;
} trapframe_t;

// 外部结构体
typedef uint64 *pgtbl_t;
typedef struct mmap_region mmap_region_t;

/*
    可能的进程状态转换：
    UNUSED -> EMBRYO -> RUNNABLE 进程初始化
    RUNNABLE -> RUNNING 进程获得CPU使用权
    RUNNING -> RUNNABLE 进程失去CPU使用权
    RUNNING -> SLEEPING 进程睡眠
    SLEEPING -> RUNNABLE 进程苏醒
    RUNNING -> ZOMBIE 进程宣布退出
    ZOMBIE -> REAPING -> UNUSED 进程被父进程回收
*/
enum proc_state
{
    UNUSED,   // 未被使用
    EMBRYO,   // 构造中，尚不可调度
    RUNNABLE, // 准备就绪
    RUNNING,  // 运行中
    SLEEPING, // 睡眠等待
    ZOMBIE,   // 濒临死亡
    REAPING,  // 已取得回收权，资源释放完后才能复用
};

// 进程
typedef struct proc
{
    int pid;       // 标识符
    char name[16]; // 进程名称

    spinlock_t lk;         // 保护state、exit_code和sleep_space
    enum proc_state state; // 进程状态
    struct proc *parent;   // 由wait_lock保护
    int exit_code;         // 进程退出状态(父进程关心)
    void *sleep_space;     // 进程睡眠位置(等待的资源)
    int last_hart;         // Preferred run queue, protected by lk.
    struct proc *run_next; // Protected by the run queue's lock.
    struct proc *wait_next; // Protected by the timer or sleeplock being waited on.
    uint64 wakeup_tick;    // Protected by the timer queue lock.

    uint16 slot_asid;       // User slot + 1; the kernel reserves ASID 0.
    uint64 tlb_clean_harts; // Harts synchronized since the last page-table change.
    pgtbl_t pgtbl;       // 用户态页表
    uint64 heap_top;     // 用户堆顶(以字节为单位)
    uint64 ustack_npage; // 用户栈占用的页面数量
    mmap_region_t *mmap; // 用户态mmap区域
    trapframe_t *tf;     // 用户态内核态切换时的运行环境暂存空间

    uint64 kstack; // 内核栈的虚拟地址
    context_t ctx; // 内核态进程上下文
} proc_t;

// 系统中最多同时存在N_PROC个进程
#define N_PROC 32
// The UART worker has a guarded kernel stack and no user PID or address space.
#define UART_WORKER_SLOT N_PROC
#define N_SCHED_SLOTS (N_PROC + 1)

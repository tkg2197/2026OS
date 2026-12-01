#pragma once
#include "type.h"

/* OpenSBI调用 */
sbi_ret_t sbi_ecall(uint64 eid, uint64 fid,
                    uint64 arg0, uint64 arg1, uint64 arg2,
                    uint64 arg3, uint64 arg4, uint64 arg5);
sbi_ret_t sbi_hart_start(uint64 hartid, uint64 start_addr, uint64 opaque);
sbi_ret_t sbi_hart_stop(void);
sbi_ret_t sbi_set_timer(uint64 stime_value);
sbi_ret_t sbi_remote_sfence_vma(uint64 hart_mask, uint64 hart_mask_base, uint64 start_addr, uint64 size);
sbi_ret_t sbi_system_reset(uint64 reset_type, uint64 reset_reason);

/* RISC-V相关的寄存器读写 */

// 读取sstatus寄存器
static inline uint64 r_sstatus()
{
    uint64 x;
    asm volatile("csrr %0, sstatus" : "=r"(x));
    return x;
}

// 写入sstatus寄存器
static inline void w_sstatus(uint64 x)
{
    asm volatile("csrw sstatus, %0" : : "r"(x));
}

// 读取sip寄存器
static inline uint64 r_sip()
{
    uint64 x;
    asm volatile("csrr %0, sip" : "=r"(x));
    return x;
}

// 写入sip寄存器
static inline void w_sip(uint64 x)
{
    asm volatile("csrw sip, %0" : : "r"(x));
}

// 读取sie寄存器
static inline uint64 r_sie()
{
    uint64 x;
    asm volatile("csrr %0, sie" : "=r"(x));
    return x;
}

// 写入sie寄存器
static inline void w_sie(uint64 x)
{
    asm volatile("csrw sie, %0" : : "r"(x));
}

// S-mode发生异常时，返回地址存在sepc寄存器
// 写入sepc寄存器
static inline void w_sepc(uint64 x)
{
    asm volatile("csrw sepc, %0" : : "r"(x));
}

// 读取sepc寄存器
static inline uint64 r_sepc()
{
    uint64 x;
    asm volatile("csrr %0, sepc" : "=r"(x));
    return x;
}

// 写入stvec寄存器
static inline void w_stvec(uint64 x)
{
    asm volatile("csrw stvec, %0" : : "r"(x));
}

// 读取stvec寄存器
static inline uint64 r_stvec()
{
    uint64 x;
    asm volatile("csrr %0, stvec" : "=r"(x));
    return x;
}

// 写入satp寄存器
static inline void w_satp(uint64 x)
{
    asm volatile("csrw satp, %0" : : "r"(x) : "memory");
}

// 读取satp寄存器
static inline uint64 r_satp()
{
    uint64 x;
    asm volatile("csrr %0, satp" : "=r"(x));
    return x;
}

// 写入sscratch寄存器
static inline void w_sscratch(uint64 x)
{
    asm volatile("csrw sscratch, %0" : : "r"(x));
}

// 读取r_scause寄存器
static inline uint64 r_scause()
{
    uint64 x;
    asm volatile("csrr %0, scause" : "=r"(x));
    return x;
}

// 读取r_stval寄存器
static inline uint64 r_stval()
{
    uint64 x;
    asm volatile("csrr %0, stval" : "=r"(x));
    return x;
}

// 读取时钟信息
static inline uint64 r_time()
{
    uint64 x;
    asm volatile("csrr %0, time" : "=r"(x));
    return x;
}

// 打开设备中断
static inline void intr_on()
{
    asm volatile("csrsi sstatus, %0" : : "i"(SSTATUS_SIE) : "memory");
}

// 关闭本核中断，返回原来的 SIE 状态。
static inline int intr_save_off(void)
{
    uint64 old;
    asm volatile("csrrci %0, sstatus, %1" : "=r"(old) : "i"(SSTATUS_SIE) : "memory");
    return (old & SSTATUS_SIE) != 0;
}

static inline void intr_off()
{
    intr_save_off();
}

// 设备中断是否打开
static inline int intr_get()
{
    uint64 x = r_sstatus();
    return (x & SSTATUS_SIE) != 0;
}

// 读取sp寄存器
static inline uint64 r_sp()
{
    uint64 x;
    asm volatile("mv %0, sp" : "=r"(x));
    return x;
}

// 读取tp寄存器（存储hartid）
static inline uint64 r_tp()
{
    uint64 x;
    asm volatile("mv %0, tp" : "=r"(x));
    return x;
}

// 写入tp寄存器
static inline void w_tp(uint64 x)
{
    asm volatile("mv tp, %0" : : "r"(x));
}

// 读取ra寄存器
static inline uint64 r_ra()
{
    uint64 x;
    asm volatile("mv %0, ra" : "=r"(x));
    return x;
}

// 刷新TLB (页表切换使用)
static inline void sfence_vma()
{
    asm volatile("sfence.vma zero, zero" ::: "memory");
}

// User mappings are non-global. Call with a supported, nonzero ASID.
static inline void sfence_vma_asid(uint64 asid)
{
    asm volatile("sfence.vma zero, %0" : : "r"(asid) : "memory");
}

#include "sys.h"

#define PAGE 4096

__attribute__((section(".text.entry")))
int main(void)
{
    volatile int *page = (void *)mmap(0, PAGE);
    if (!page)
        goto fail;
    for (int round = 1; round <= 12; round++) {
        *page = round;
        int child = syscall(SYS_fork);
        if (child < 0)
            goto fail;
        if (!child) {
            if (*page != round)
                syscall(SYS_exit, -1);
            *page = -round;
            syscall(SYS_sleep, 1);
            if (*page != -round || munmap((void *)page, PAGE))
                syscall(SYS_exit, -2);
            volatile int *other = (void *)((unsigned long)page + PAGE);
            if (mmap((void *)other, PAGE) != (unsigned long)other ||
                mmap((void *)page, PAGE) != (unsigned long)page)
                syscall(SYS_exit, -3);
            *other = round;
            *page = -round;
            syscall(SYS_exit, *other);
        }
        int status = 0;
        if (syscall(SYS_wait, &status) != child || status != round || *page != round)
            goto fail;
    }
    syscall(SYS_print_str, "ASID reuse PASS\n");
    for (;;) ;
fail:
    syscall(SYS_print_str, "LAB6 FAIL: ASID reuse\n");
    for (;;) ;
}

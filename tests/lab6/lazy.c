#include "sys.h"

#define PAGE 4096ul

__attribute__((section(".text.entry")))
int main(void)
{
    unsigned long heap = syscall(SYS_brk, 0);
    unsigned long end = heap + (512ul << 20);
    volatile int *first = (void *)heap;
    volatile int *last = (void *)(end - PAGE);
    volatile int *map = (void *)mmap(0, 3 * PAGE);
    if (syscall(SYS_brk, end) != end || !map || *first || *last || *map)
        goto fail;
    *last = 73;
    int child = syscall(SYS_fork);
    if (child < 0)
        goto fail;
    if (!child) {
        volatile int *hole = (void *)(heap + PAGE);
        volatile int *reserved = map + PAGE / sizeof(int);
        if (*last != 73 || *hole || *reserved)
            syscall(SYS_exit, -1);
        *hole = *reserved = *last = 19;
        syscall(SYS_exit, *hole);
    }
    // wait's copyout first touches a different, previously absent heap page.
    int *status = (void *)(heap + 2 * PAGE);
    if (syscall(SYS_wait, status) != child || *status != 19 || *last != 73 ||
        *(volatile int *)(heap + PAGE) || map[PAGE / sizeof(int)])
        goto fail;
    if (munmap((void *)map, 3 * PAGE) || syscall(SYS_brk, heap) != heap ||
        syscall(SYS_brk, end) != end || *last)
        goto fail;
    syscall(SYS_print_str, "lazy VM PASS\n");
    for (;;) ;
fail:
    syscall(SYS_print_str, "lazy VM FAIL\n");
    for (;;) ;
}

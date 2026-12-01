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
    if (syscall(SYS_copyout, heap + PAGE) != 5 ||
        *(volatile int *)(heap + PAGE) != 1 || *last != 73)
        goto fail;
    if (munmap((void *)map, 3 * PAGE) || syscall(SYS_brk, heap) != heap ||
        syscall(SYS_brk, end) != end || *last)
        goto fail;
    syscall(SYS_copyinstr, "lazy VM PASS\n");
    for (;;) ;
fail:
    syscall(SYS_copyinstr, "lazy VM FAIL\n");
    for (;;) ;
}

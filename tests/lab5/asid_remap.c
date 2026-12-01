#include "sys.h"

#define PAGE 4096

__attribute__((section(".text.entry")))
int main(void)
{
    volatile char *a = (void *)mmap(0, PAGE);
    if (!a)
        goto fail;
    *a = 'A'; // Warm the old translation before releasing the page.
    if (munmap((void *)a, PAGE))
        goto fail;
    volatile char *b = (void *)((unsigned long)a + PAGE);
    if (mmap((void *)b, PAGE) != (unsigned long)b ||
        mmap((void *)a, PAGE) != (unsigned long)a)
        goto fail;
    *b = 'B';
    *a = 'C';
    if (*b != 'B' || *a != 'C')
        goto fail;
    syscall(SYS_copyinstr, "ASID remap PASS\n");
    for (;;) ;
fail:
    syscall(SYS_copyinstr, "ASID remap FAIL\n");
    for (;;) ;
}

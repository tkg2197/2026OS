#include "sys.h"

#define PROBE(op, arg) syscall(11, op, arg)

__attribute__((section(".text.entry")))
int main(void)
{
    int child = PROBE(9, 0);
    if (!child) {
        PROBE(4, 1);
        syscall(SYS_exit, 0);
    }
    if (child < 0 || syscall(SYS_wait, 0) != child || !PROBE(1, 0))
        goto fail;

    for (int order = 1; order <= 4; order++) {
        child = syscall(SYS_fork);
        if (!child) {
            PROBE(1, 0);
            int observed = PROBE(8, 0);
            PROBE(2, 0);
            syscall(SYS_exit, observed == order ? 0 : 1);
        }
        if (child < 0 || PROBE(7, child))
            goto fail;
    }
    PROBE(2, 0);
    PROBE(1, 0);
    if (PROBE(8, 0) != 5)
        goto fail;
    PROBE(2, 0);
    for (int i = 0; i < 4; i++) {
        int status;
        if (syscall(SYS_wait, &status) < 0 || status)
            goto fail;
    }
    syscall(SYS_print_str, "queues PASS\n");
    for (;;) ;
fail:
    syscall(SYS_print_str, "LAB6 FAIL: queues\n");
    for (;;) ;
}

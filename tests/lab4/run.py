"""Boot Lab 4 normally and retry the first user process after allocation and mapping failures."""
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROBE = r'''
#include "proc/mod.h"

extern void __real_proc_make_first(void);
extern void *__real_pmem_try_alloc(bool);
extern bool __real_vm_try_mappage(pgtbl_t, uint64, uint64, int);

static int fail_alloc;
static uint64 fail_va;

void *__wrap_pmem_try_alloc(bool kernel)
{
    if (!kernel && fail_alloc && --fail_alloc == 0)
        return NULL;
    return __real_pmem_try_alloc(kernel);
}

bool __wrap_vm_try_mappage(pgtbl_t pt, uint64 va, uint64 pa, int perm)
{
    if (fail_va && va == fail_va) {
        fail_va = 0;
        return false;
    }
    return __real_vm_try_mappage(pt, va, pa, perm);
}

static void check_rollback(int allocation, uint64 va)
{
    uint32 kernel = pmem_freepages(true);
    uint32 user = pmem_freepages(false);
    fail_alloc = allocation;
    fail_va = va;
    __real_proc_make_first();
    assert(!fail_alloc && !fail_va, "fault was not injected");
    assert(!myproc(), "published incomplete process");
    assert(user == pmem_freepages(false), "leaked user page");
    assert(kernel == pmem_freepages(true), "leaked kernel page");
}

void __wrap_proc_make_first(void)
{
    check_rollback(1, 0);
    check_rollback(2, 0);
    check_rollback(0, USTACK);
    check_rollback(0, USER_BASE);
    printf("Process rollback PASS\n");
    __real_proc_make_first();
}
'''


def boot(source):
    subprocess.run(["make", "-s", "-j4", "build"], cwd=source, check=True)
    qemu = ["qemu-system-riscv64", "-machine", "virt", "-bios", "default",
            "-kernel", "target/kernel/kernel-qemu.elf", "-m", "130M", "-smp", "2", "-nographic"]
    try:
        result = subprocess.run(qemu, cwd=source, stdin=subprocess.DEVNULL,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=3)
    except subprocess.TimeoutExpired as capture:
        # The user program loops after its two system calls.
        return (capture.stdout or b"").decode(errors="replace").replace("\r", "")
    raise AssertionError(result.stdout.decode(errors="replace"))


def check(inject):
    with tempfile.TemporaryDirectory(prefix="lab4-") as tmp:
        source = Path(tmp)
        shutil.copytree(ROOT / "src", source / "src")
        for name in ("Makefile", "common.mk", "kernel.ld", "user.ld"):
            shutil.copy(ROOT / name, source)
        if inject:
            (source / "src/kernel/rollback.c").write_text(PROBE)
            with (source / "common.mk").open("a") as config:
                config.write("\nLDFLAGS += --wrap=proc_make_first --wrap=pmem_try_alloc --wrap=vm_try_mappage\n")
        log = boot(source)

    for marker in ("panic!", "panic:", "user fault"):
        if marker in log:
            raise AssertionError(log)
    expected = {
        "cpu 0 is booting with OpenSBI!": 1,
        "cpu 1 is booting with OpenSBI!": 1,
        "proczero: creation failed": 4 if inject else 0,
        "Process rollback PASS": 1 if inject else 0,
        "proczero: hello world!": 2,
    }
    for marker, count in expected.items():
        if log.count(marker) != count:
            raise AssertionError(f"Expected {count} occurrences of {marker!r}\n{log}")
    print("PASS Lab4 recovery after four failed allocations or mappings" if inject
          else "PASS Lab4 normal startup")


if __name__ == "__main__":
    check(inject=False)
    check(inject=True)

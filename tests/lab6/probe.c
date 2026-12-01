#include "../proc/mod.h"
#include "../syscall/mod.h"
#include "../trap/mod.h"

static sleeplock_t test_lock;
static uint32 flags;
static unsigned lock_order;

static void test_cow_pages(void)
{
    pgtbl_t parent = pmem_alloc(true), child = pmem_alloc(true);
    uint64 text = (uint64)pmem_alloc(false), data = (uint64)pmem_alloc(false);
    uint64 end = USER_HEAP_BASE + PGSIZE;
    assert(parent && child && text && data, "COW test pages");
    assert(!vm_mappages(parent, USER_BASE, text, PGSIZE, PTE_R | PTE_X | PTE_U) &&
           !vm_mappages(parent, USER_HEAP_BASE, data, PGSIZE, PTE_R | PTE_W | PTE_U),
           "COW test source");
    // Fail after staging the shared code page. Rollback must drop its reference.
    assert(!vm_mappages(child, USER_HEAP_BASE, 0, PGSIZE, PTE_R) &&
           uvm_copy_pgtbl(parent, child, end, 0, NULL) < 0 &&
           pmem_user_exclusive(text) && (*vm_getpte(parent, USER_HEAP_BASE, false) & PTE_W),
           "failed fork preserves parent");
    vm_unmappages(child, USER_HEAP_BASE, PGSIZE, false);
    assert(!uvm_copy_pgtbl(parent, child, end, 0, NULL), "COW retry");
    pte_t *src = vm_getpte(parent, USER_HEAP_BASE, false);
    pte_t *dst = vm_getpte(child, USER_HEAP_BASE, false);
    assert(PTE_TO_PA(*src) == data && PTE_TO_PA(*dst) == data &&
           (*src & (PTE_COW | PTE_W)) == PTE_COW &&
           (*dst & (PTE_COW | PTE_W)) == PTE_COW, "fork shares writable leaf");
    char byte = 42;
    assert(PTE_TO_PA(*vm_getpte(child, USER_BASE, false)) == text &&
           uvm_copyout(child, USER_BASE, (uint64)&byte, 1) < 0, "text stays read-only");
    assert(!uvm_copyout(child, USER_HEAP_BASE, (uint64)&byte, 1) &&
           PTE_TO_PA(*dst) != data && *(char *)data == 0 &&
           *(char *)PTE_TO_PA(*dst) == byte, "kernel copyout splits shared page");
    uvm_destroy_pgtbl(child);
    assert(pmem_user_exclusive(text) && pmem_user_exclusive(data) &&
           !uvm_copyout(parent, USER_HEAP_BASE, (uint64)&byte, 1) &&
           PTE_TO_PA(*src) == data && (*src & (PTE_COW | PTE_W)) == PTE_W,
           "last owner restores write permission in place");
    uvm_destroy_pgtbl(parent);
}

static void test_table_lifetime(void)
{
    const uint64 middle = 1ul << VA_SHIFT(1);
    const uint64 boundary = 1ul << VA_SHIFT(2);
    const uint64 begin = boundary - 10 * middle;
    pgtbl_t root = pmem_alloc(true);
    assert(root && !vm_mappages(root, boundary, 0, PGSIZE, PTE_R), "seed mapping");
    pte_t saved = *vm_getpte(root, boundary, false);

    // Cross ten leaf tables (and spill the journal) before the collision.
    assert(vm_mappages(root, begin, 0, boundary - begin + PGSIZE, PTE_R) < 0,
           "transaction collision");
    assert(!root[0] && *vm_getpte(root, boundary, false) == saved, "rollback isolation");
    assert(!vm_mappages(root, begin, 0, boundary - begin, PTE_R), "retry map");
    vm_unmappages(root, begin, boundary - begin - PGSIZE, false);
    pgtbl_t mid = (pgtbl_t)PTE_TO_PA(root[0]);
    assert(!mid[VA_TO_VPN(begin, 1)] && mid[511] &&
           vm_getpte(root, boundary - PGSIZE, false), "prune empty siblings");
    vm_unmappages(root, boundary - PGSIZE, PGSIZE, false);
    assert(!root[0] && *vm_getpte(root, boundary, false) == saved, "last leaf prunes ancestors");

    // Leave enough memory to link just the first of two missing levels.
    page_node_t *held = NULL, *page;
    while ((page = pmem_alloc(true))) {
        page->next = held;
        held = page;
    }
    assert(held != NULL, "kernel pool");
    page = held;
    held = page->next;
    pmem_free((uint64)page, true);
    assert(vm_mappages(root, 0, 0, PGSIZE, PTE_R) < 0 && !root[0], "intermediate OOM");
    // A writable 4 KiB slot inside a 1 GiB leaf needs two new tables.
    pte_t huge = PTE_V | PTE_R | PTE_MACHINE;
    root[0] = huge;
    assert(!vm_getpte(root, 0, true) && root[0] == huge, "split OOM preserves huge leaf");
    root[0] = 0;
    page = pmem_alloc(true);
    assert(page && !pmem_alloc(true), "intermediate page returned");
    pmem_free((uint64)page, true);
    while (held) {
        page = held;
        held = held->next;
        pmem_free((uint64)page, true);
    }
    vm_freewalk(root);
}

static void test_lazy_permissions(void)
{
    proc_t *p = myproc();
    uint64 base = ALIGN_UP(MMAP_BEGIN, 1ul << VA_SHIFT(1));
    assert(uvm_mmap(base, 3, PTE_R) == base, "reserve read-only range");
    char byte = 'x';
    assert(!vm_getpte(p->pgtbl, base, false), "reservation needs no leaf table");
    assert(uvm_copyout(p->pgtbl, base, (uint64)&byte, 1) < 0 &&
           uvm_lazy_fault(base, PTE_X) < 0, "deny write and execute");
    assert(!vm_getpte(p->pgtbl, base, false), "denied access allocated a table");
    assert(!uvm_copyin(p->pgtbl, (uint64)&byte, base, 1) && !byte, "kernel first read");
    byte = 'x';
    assert(!uvm_copyin_str(p->pgtbl, (uint64)&byte, base + 2 * PGSIZE, 1) && !byte,
           "kernel first string read");
    assert(uvm_munmap(base + PGSIZE, 1) == 0 &&
           uvm_copyin(p->pgtbl, (uint64)&byte, base + PGSIZE, 1) < 0, "unmapped hole");
    assert(!uvm_munmap(base, 1) && !uvm_munmap(base + 2 * PGSIZE, 1) &&
           !vm_getpte(p->pgtbl, base, false), "release last read-only page");
}

// Check the boot mapping, then split a copy without touching live device mappings.
static void test_plic_pages(void)
{
    const uint64 size = 1ul << VA_SHIFT(1);
    pgtbl_t kernel = (pgtbl_t)((r_satp() & ((1ull << 44) - 1)) << 12);
    pte_t parent = kernel[VA_TO_VPN(PLIC_BASE, 2)];
    assert((parent & PTE_V) && PTE_CHECK(parent), "PLIC parent");
    pgtbl_t middle = (pgtbl_t)PTE_TO_PA(parent);
    for (uint64 pa = PLIC_BASE; pa < PLIC_BASE + PLIC_SIZE; pa += size)
    {
        pte_t leaf = middle[VA_TO_VPN(pa, 1)];
        assert((leaf & (PTE_V | PTE_PERM)) == (PTE_V | PTE_R | PTE_W) &&
               PTE_TO_PA(leaf) == pa, "PLIC 2 MiB identity mapping");
    }

    pgtbl_t root = pmem_alloc(true);
    pgtbl_t table = pmem_alloc(true);
    assert(root && table, "PLIC test tables");
    root[VA_TO_VPN(PLIC_BASE, 2)] = PA_TO_PTE(table) | PTE_V;
    unsigned slot = VA_TO_VPN(PLIC_BASE, 1);
    table[slot] = middle[slot];
    table[slot + 1] = middle[slot + 1];
    assert(vm_mappages(root, PLIC_BASE, 0, PGSIZE, PTE_R) < 0,
           "4 KiB map must reject an existing large leaf");
    vm_unmappages(root, PLIC_BASE + PGSIZE, PGSIZE, false);
    assert(*vm_getpte(root, PLIC_BASE + PGSIZE, false) == 0, "PLIC split hole");
    assert(PTE_TO_PA(*vm_getpte(root, PLIC_BASE, false)) == PLIC_BASE &&
           PTE_TO_PA(*vm_getpte(root, PLIC_BASE + 2 * PGSIZE, false)) ==
               PLIC_BASE + 2 * PGSIZE, "PLIC split neighbors");
    assert(table[slot + 1] == middle[slot + 1], "adjacent large leaf changed");
    vm_freewalk(root);
}

void lab6_test_init(void)
{
    sleeplock_init(&test_lock, "lab6 test");
}

uint64 lab6_test_probe(void)
{
    uint64 arg = arg_raw(1);
    switch (arg_raw(0))
    {
    case 0:
        return timer_get_ticks();
    case 1:
        sleeplock_acquire(&test_lock);
        return sleeplock_holding(&test_lock);
    case 2:
        sleeplock_release(&test_lock);
        return sleeplock_holding(&test_lock);
    case 3:
        return sleeplock_holding(&test_lock);
    case 4:
        __atomic_fetch_or(&flags, (uint32)arg, __ATOMIC_RELEASE);
        return 0;
    case 5: {
        // On one hart another process can set the bit only after preemption.
        uint64 start = r_time();
        while (!(__atomic_load_n(&flags, __ATOMIC_ACQUIRE) & arg))
        {
            if (r_time() - start > 20 * INTERVAL)
                return -1;
        }
        return 0;
    }
    case 6: {
        test_table_lifetime();
        test_cow_pages();
        test_lazy_permissions();
        test_plic_pages();
        pgtbl_t root = (pgtbl_t)((r_satp() & ((1ull << 44) - 1)) << 12);
        for (int i = 0; i < N_PROC; i++)
        {
            pte_t *stack = vm_getpte(root, KSTACK(i), false);
            pte_t *guard = vm_getpte(root, KSTACK(i) + PGSIZE, false);
            if (!stack || (*stack & (PTE_V | PTE_PERM)) != (PTE_V | PTE_R | PTE_W) ||
                (guard && (*guard & PTE_V)))
                return -1;
            for (int j = 0; j < i; j++)
                if (PTE_TO_PA(*stack) == PTE_TO_PA(*vm_getpte(root, KSTACK(j), false)))
                    return -1;
        }
        return 0;
    }
    case 7: {
        // Wait until this particular contender is parked before adding another.
        uint64 start = r_time();
        do {
            spinlock_acquire(&test_lock.lock);
            bool parked = test_lock.tail && test_lock.tail->pid == (int)arg;
            spinlock_release(&test_lock.lock);
            if (parked)
                return 0;
            proc_yield();
        } while (r_time() - start < 10 * INTERVAL);
        return -1;
    }
    case 8:
        assert(sleeplock_holding(&test_lock), "check FIFO under lock");
        return ++lock_order;
    case 9: {
        // With local preemption masked, only a stealing hart can run the child.
        push_off();
        int pid = proc_fork();
        uint64 start = r_time();
        while (pid > 0 && HART_LIMIT - FIRST_HART > 1 &&
               !__atomic_load_n(&flags, __ATOMIC_ACQUIRE)) {
            if (r_time() - start > 10 * INTERVAL) {
                pid = -1;
                break;
            }
        }
        pop_off();
        return pid;
    }
    default:
        return -1;
    }
}

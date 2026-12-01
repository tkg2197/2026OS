#include "mod.h"
#include "../proc/mod.h"

static mmap_region_t *nodes[N_MMAP];
static uint32 arrivals[3];

static void barrier(uint32 phase)
{
    __atomic_add_fetch(&arrivals[phase], 1, __ATOMIC_ACQ_REL);
    while (__atomic_load_n(&arrivals[phase], __ATOMIC_ACQUIRE) != NCPU - FIRST_HART)
        ;
}

void lab5_pool_test(uint64 hart)
{
    uint32 count = N_MMAP / (NCPU - FIRST_HART);
    uint32 start = (hart - FIRST_HART) * count;
    if (hart == boot_hartid)
    {
        mmap_show_nodelist();
        printf("POOL INITIAL\n");
    }
    barrier(0);
    for (uint32 i = start; i < start + count; i++)
    {
        nodes[i] = mmap_region_alloc();
        assert(nodes[i] != NULL, "pool allocation");
    }
    barrier(1);
    assert(!mmap_region_alloc(), "pool exhaustion");
    for (uint32 i = start; i < start + count; i++)
        for (uint32 j = i + 1; j < N_MMAP; j++)
            assert(nodes[i] != nodes[j], "pool duplicate");

    // All harts finish observing the empty pool before any node is returned.
    barrier(2);
    for (uint32 i = start; i < start + count; i++)
        mmap_region_free(nodes[i]);

    static uint32 returned;
    __atomic_add_fetch(&returned, 1, __ATOMIC_ACQ_REL);
    if (hart == boot_hartid)
    {
        while (__atomic_load_n(&returned, __ATOMIC_ACQUIRE) != NCPU - FIRST_HART)
            ;
        mmap_show_nodelist();
        printf("POOL PASS\n");
    }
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

// 测试 5：副本拥有独立的用户页，销毁后原进程仍能读取自己的数据。
void lab5_vm_test(void)
{
    test_table_lifetime();
    test_lazy_permissions();
    test_plic_pages();
    proc_t *p = myproc();
    uint64 va = uvm_mmap(0, 1, PTE_R | PTE_W);
    char value = 'A';
    assert(va && uvm_copyout(p->pgtbl, va, (uint64)&value, 1) == 0,
           "prepare source page");

    void *tf = pmem_alloc(true);
    assert(tf != NULL, "allocate trapframe");
    pgtbl_t copy = proc_pgtbl_init((uint64)tf);
    assert(copy != NULL, "allocate page table");
    assert(uvm_copy_pgtbl(p->pgtbl, copy, p->heap_top, p->ustack_npage, p->mmap) == 0,
           "copy page table");

    value = 0;
    assert(uvm_copyin(copy, (uint64)&value, va, 1) == 0 && value == 'A',
           "read copied page");
    value = 'B';
    assert(uvm_copyout(copy, va, (uint64)&value, 1) == 0, "write copied page");
    uvm_destroy_pgtbl(copy);
    pmem_free((uint64)tf, true);

    assert(uvm_copyin(p->pgtbl, (uint64)&value, va, 1) == 0 && value == 'A',
           "source page survived");
    assert(uvm_munmap(va, 1) == 0, "release source page");
    printf("VM PASS\n");
}

#include "mod.h"
#include "../proc/mod.h"

static pgtbl_t kernel_pgtbl;
extern char trampoline[];

// Only a detached or inactive page table may carry these temporary RSW bits.
// Both newly linked tables and newly installed leaves are marked for rollback.
#define PTE_STAGED (1ul << 8)
#define PA_MAX (1ull << 56)
#define PT_ENTRIES (PGSIZE / sizeof(pte_t))

#define MEGAPAGE (1ul << VA_SHIFT(1))

// Walk to the requested level, or return an existing larger leaf and its level.
static pte_t *walk(pgtbl_t pgtbl, uint64 va, int *level, bool alloc, pte_t new_flag)
{
    if (!pgtbl || va >= VA_MAX)
        return NULL;

    pte_t *first_new = NULL;
    for (int depth = 2; depth > *level; depth--)
    {
        pte_t *entry = &pgtbl[VA_TO_VPN(va, depth)];
        if (*entry & PTE_V)
        {
            if (!PTE_CHECK(*entry))
            {
                *level = depth;
                return entry;
            }
            pgtbl = (pgtbl_t)PTE_TO_PA(*entry);
            continue;
        }
        if (!alloc)
            return NULL;
        pgtbl = pmem_alloc(true);
        if (!pgtbl)
        {
            // Sv39 has two intermediate levels. Only the first can have
            // been created when allocating the second fails.
            if (first_new)
            {
                pmem_free(PTE_TO_PA(*first_new), true);
                *first_new = 0;
            }
            return NULL;
        }
        *entry = PA_TO_PTE(pgtbl) | PTE_V | new_flag;
        first_new = entry;
    }
    return &pgtbl[VA_TO_VPN(va, *level)];
}

static bool split_leaf(pte_t *entry, int level)
{
    pgtbl_t child = pmem_alloc(true);
    if (!child)
        return false;
    uint64 pa = PTE_TO_PA(*entry);
    uint64 flags = PTE_FLAGS(*entry);
    uint64 step = 1ul << VA_SHIFT(level - 1);
    for (unsigned i = 0; i < PT_ENTRIES; i++)
        child[i] = PA_TO_PTE(pa + i * step) | flags;
    __sync_synchronize();
    *entry = PA_TO_PTE(child) | PTE_V | (flags & PTE_G);
    return true;
}

// Published user tables are private to their running process. Detached
// tables will be synchronized on first use, after construction is complete.
static void user_table_changed(pgtbl_t table)
{
    proc_t *p = myproc();
    if (p && p->pgtbl == table)
        p->tlb_clean_harts = 0;
}

pte_t *vm_getpte(pgtbl_t pgtbl, uint64 va, bool alloc)
{
    int level = 0;
    pte_t *pte = walk(pgtbl, va, &level, alloc, 0);
    if (level == 0)
        return pte;
    if (!alloc || !split_leaf(pte, level))
        return NULL;
    if (r_satp() == MAKE_SATP(pgtbl))
        sfence_vma();
    else
        user_table_changed(pgtbl);
    return vm_getpte(pgtbl, va, true);
}

bool vm_valid_perm(int perm)
{
    return !(perm & ~PTE_PERM) && (perm & (PTE_R | PTE_X)) &&
           (!(perm & PTE_W) || (perm & PTE_R));
}

int vm_stage_page(pgtbl_t pgtbl, uint64 va, uint64 pa, int perm)
{
    if (va % PGSIZE || pa % PGSIZE || pa >= PA_MAX || !vm_valid_perm(perm))
        return -1;
    int level = 0;
    pte_t *pte = walk(pgtbl, va, &level, true, PTE_STAGED);
    if (!pte || (*pte & PTE_V))
        return -1;
    *pte = PA_TO_PTE(pa) | perm | PTE_V | PTE_MACHINE | PTE_STAGED;
    return 0;
}

static void finish(pgtbl_t pgtbl, int level, bool commit, bool free_data)
{
    for (uint32 i = 0; i < PT_ENTRIES; i++)
    {
        pte_t pte = pgtbl[i];
        if (!(pte & PTE_V))
            continue;
        if (level && PTE_CHECK(pte))
            finish((pgtbl_t)PTE_TO_PA(pte), level - 1, commit, free_data);
        if (!(pte & PTE_STAGED))
            continue;
        pgtbl[i] = commit ? pte & ~PTE_STAGED : 0;
        if (!commit && (level || free_data))
            pmem_free(PTE_TO_PA(pte), level != 0);
    }
}

void vm_finish(pgtbl_t pgtbl, bool commit, bool free_data)
{
    if (pgtbl) {
        finish(pgtbl, 2, commit, free_data);
        user_table_changed(pgtbl);
    }
}

int vm_mappages(pgtbl_t pgtbl, uint64 va, uint64 pa, uint64 len, int perm)
{
    if (!pgtbl || va >= VA_MAX || !len || len > VA_MAX - va ||
        va % PGSIZE || pa % PGSIZE || pa >= PA_MAX || !vm_valid_perm(perm))
        return -1;
    uint64 size = ALIGN_UP(len, PGSIZE);
    if (size > PA_MAX - pa)
        return -1;

    for (uint64 off = 0; off < size; off += PGSIZE)
    {
        if (vm_stage_page(pgtbl, va + off, pa + off, perm) < 0)
        {
            vm_finish(pgtbl, false, false);
            return -1;
        }
    }
    vm_finish(pgtbl, true, false);
    return 0;
}

void vm_unmappages(pgtbl_t pgtbl, uint64 va, uint64 len, bool freeit)
{
    assert(pgtbl && va < VA_MAX && len && len <= VA_MAX - va &&
           va % PGSIZE == 0, "vm_unmappages: range");
    uint64 start = va;
    uint64 end = va + ALIGN_UP(len, PGSIZE);
    bool active = r_satp() == MAKE_SATP(pgtbl);
    while (va < end)
    {
        int level = 0;
        pte_t *pte = walk(pgtbl, va, &level, false, 0);
        assert(pte && (*pte & PTE_V) && !PTE_CHECK(*pte),
               "vm_unmappages: missing leaf");
        uint64 size = 1ul << VA_SHIFT(level);
        assert(!freeit || level == 0, "vm_unmappages: huge backing has its own owner");
        if ((va & (size - 1)) || size > end - va)
        {
            assert(split_leaf(pte, level), "vm_unmappages: cannot split leaf");
            continue;
        }
        uint64 pa = PTE_TO_PA(*pte);
        *pte = active && freeit ? (*pte & ~PTE_V) : 0;
        if (freeit && !active)
            pmem_free(pa, check_inkernel(pa));
        va += size;
    }
    if (!active) {
        user_table_changed(pgtbl);
        return;
    }
    sfence_vma();
    if (freeit)
    {
        // Invalid entries retained the backing addresses until the local fence.
        for (va = start; va < end; va += PGSIZE)
        {
            pte_t *pte = vm_getpte(pgtbl, va, false);
            uint64 pa = PTE_TO_PA(*pte);
            *pte = 0;
            pmem_free(pa, check_inkernel(pa));
        }
    }
}

static void freewalk(pgtbl_t pgtbl, int level, bool free_user)
{
    for (uint32 i = 0; i < PT_ENTRIES; i++)
    {
        pte_t pte = pgtbl[i];
        if (!(pte & PTE_V))
            continue;
        uint64 pa = PTE_TO_PA(pte);
        if (level && PTE_CHECK(pte))
            freewalk((pgtbl_t)pa, level - 1, free_user);
        else if (free_user && (pte & PTE_U))
            pmem_free(pa, false);
    }
    pmem_free((uint64)pgtbl, true);
}

void vm_freewalk(pgtbl_t pgtbl)
{
    if (pgtbl)
        freewalk(pgtbl, 2, false);
}

void uvm_destroy_pgtbl(pgtbl_t pgtbl)
{
    if (pgtbl)
        freewalk(pgtbl, 2, true);
}

// The kernel owns this unpublished root; kvm_init discards it on any failure.
static int map_plic(pgtbl_t root)
{
    _Static_assert(PLIC_BASE % MEGAPAGE == 0 && PLIC_SIZE % MEGAPAGE == 0,
                   "PLIC must cover whole 2 MiB pages");
    for (uint64 pa = PLIC_BASE; pa < PLIC_BASE + PLIC_SIZE; pa += MEGAPAGE)
    {
        int level = 1;
        pte_t *pte = walk(root, pa, &level, true, 0);
        if (!pte || (*pte & PTE_V))
            return -1;
        *pte = PA_TO_PTE(pa) | PTE_V | PTE_R | PTE_W | PTE_MACHINE;
    }
    return 0;
}

void kvm_init(void)
{
    pgtbl_t root = pmem_alloc(true);
    uint64 data = (uint64)KERNEL_DATA;
    if (!root ||
        vm_mappages(root, UART_BASE, UART_BASE, PGSIZE, PTE_R | PTE_W) ||
        map_plic(root) ||
        vm_mappages(root, KERNEL_BASE, KERNEL_BASE, data - KERNEL_BASE, PTE_R | PTE_X) ||
        vm_mappages(root, data, data, (uint64)ALLOC_END - data, PTE_R | PTE_W) ||
        vm_mappages(root, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X))
        goto fail;
    for (int i = 0; i < N_SCHED_SLOTS; i++)
    {
        void *stack = pmem_alloc(true);
        if (!stack)
            goto free_stacks;
        if (vm_mappages(root, KSTACK(i), (uint64)stack, PGSIZE, PTE_R | PTE_W))
        {
            pmem_free((uint64)stack, true);
            goto free_stacks;
        }
    }
    kernel_pgtbl = root;
    return;

free_stacks:
    for (int i = 0; i < N_SCHED_SLOTS; i++)
    {
        pte_t *pte = vm_getpte(root, KSTACK(i), false);
        if (!pte || !(*pte & PTE_V))
            break;
        vm_unmappages(root, KSTACK(i), PGSIZE, true);
    }
fail:
    vm_freewalk(root);
    panic("kvm_init");
}

void kvm_inithart(void)
{
    sfence_vma();
    uint64 kernel_satp = MAKE_SATP(kernel_pgtbl);
    w_satp(kernel_satp | SATP_ASID_MASK);
    uint16 max_asid = (r_satp() & SATP_ASID_MASK) >> SATP_ASID_SHIFT;
    w_satp(kernel_satp);
    sfence_vma();
    mycpu()->max_asid = max_asid;
}

static void print_entries(pgtbl_t table, int level)
{
    for (uint32 i = 0; i < PT_ENTRIES; i++)
    {
        pte_t pte = table[i];
        if (!(pte & PTE_V))
            continue;
        printf("level %d index %d: pte %x pa %x\n",
               level, i, pte, PTE_TO_PA(pte));
        if (level && PTE_CHECK(pte))
            print_entries((pgtbl_t)PTE_TO_PA(pte), level - 1);
    }
}

void vm_print(pgtbl_t pgtbl)
{
    printf("pgtbl: %x\n", (uint64)pgtbl);
    print_entries(pgtbl, 2);
}

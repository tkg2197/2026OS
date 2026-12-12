#include "vm_internal.h"
#include "../fs/mod.h"
#include "../proc/mod.h"

static pgtbl_t kernel_pgtbl;
extern char trampoline[];

// The owner serializes table edits. RSW marks new mappings and invalid
// entries whose backing pages must survive until translation synchronization.
#define PTE_STAGED (1ul << 8)
#define PA_MAX (1ull << 56)
#define PT_ENTRIES (PGSIZE / sizeof(pte_t))

#define MEGAPAGE (1ul << VA_SHIFT(1))

// Sv39 leaves no room for a counter inside a page-table page. Index the
// side table by kernel frame; the owner serializes access to its page table.
static struct table_usage {
    uint16 valid_count;
    bool known;
} usage[KERN_PAGES];

static pgtbl_t entry_table(pte_t *entry)
{
    return (pgtbl_t)ALIGN_DOWN((uint64)entry, PGSIZE);
}

static struct table_usage *table_usage(pgtbl_t table)
{
    return &usage[((uint64)table - (uint64)ALLOC_BEGIN) / PGSIZE];
}

static uint16 *valid_count(pgtbl_t table)
{
    struct table_usage *u = table_usage(table);
    // A caller may have populated a table through a writable PTE.
    if (!u->known) {
        u->valid_count = 0;
        for (unsigned i = 0; i < PT_ENTRIES; i++)
            u->valid_count += !!(table[i] & PTE_V);
        u->known = true;
    }
    return &u->valid_count;
}

static pgtbl_t alloc_table(void)
{
    pgtbl_t table = pmem_alloc(true);
    if (table)
        *table_usage(table) = (struct table_usage){ .known = true };
    return table;
}

static void free_table(pgtbl_t table)
{
    table_usage(table)->known = false;
    pmem_free((uint64)table, true);
}

void vm_begin(vm_txn_t *tx, pgtbl_t root, bool own_data)
{
    tx->root = root;
    tx->own_data = own_data;
    tx->first = (vm_log_t){ .runs = tx->local,
                            .capacity = sizeof(tx->local) / sizeof(tx->local[0]) };
    tx->head = &tx->first;
}

// Reserve the undo record before publishing the PTE, including on journal OOM.
static int record(vm_txn_t *tx, pte_t *entry)
{
    vm_log_t *log = tx->head;
    if (log->used) {
        vm_run_t *last = &log->runs[log->used - 1];
        if (entry_table(last->first) == entry_table(entry) &&
            last->first + last->count == entry) {
            last->count++;
            return 0;
        }
    }
    if (log->used == log->capacity) {
        vm_log_t *next = pmem_alloc(true);
        if (!next)
            return -1;
        *next = (vm_log_t){ .prev = log, .runs = (vm_run_t *)(next + 1),
                           .capacity = (PGSIZE - sizeof(*next)) / sizeof(vm_run_t) };
        tx->head = log = next;
    }
    log->runs[log->used++] = (vm_run_t){ .first = entry, .count = 1 };
    return 0;
}

// Only child tables can be pruned; callers may supply their own root.
static void change_count(pgtbl_t root, pgtbl_t table, int delta)
{
    if (table != root)
        *valid_count(table) += delta;
}

static int install(vm_txn_t *tx, pte_t *entry, pte_t value)
{
    if (*entry & PTE_V)
        return -1;
    if (record(tx, entry) < 0)
        return -1;
    change_count(tx->root, entry_table(entry), 1);
    *entry = value | PTE_V | PTE_STAGED;
    return 0;
}

// Stop at the requested level, a larger leaf, or the first missing link.
static pte_t *walk(pgtbl_t table, uint64 va, int *level, vm_txn_t *tx)
{
    if (!table || va >= VA_MAX)
        return NULL;
    for (int depth = 2; depth > *level; depth--) {
        pte_t *entry = &table[VA_TO_VPN(va, depth)];
        if (!(*entry & PTE_V)) {
            if (!tx) {
                *level = depth;
                return entry;
            }
            pgtbl_t child = alloc_table();
            if (!child)
                return NULL;
            if (install(tx, entry, PA_TO_PTE(child)) < 0) {
                free_table(child);
                return NULL;
            }
        } else if (!PTE_CHECK(*entry)) {
            *level = depth;
            return entry;
        }
        table = (pgtbl_t)PTE_TO_PA(*entry);
    }
    return &table[VA_TO_VPN(va, *level)];
}

pte_t *vm_lookup(pgtbl_t root, uint64 va, int *level)
{
    *level = 0;
    return walk(root, va, level, NULL);
}

static bool split_leaf(pte_t *entry, int level, uint64 va, bool to_base)
{
    pgtbl_t child = alloc_table();
    if (!child)
        return false;
    uint64 pa = PTE_TO_PA(*entry);
    uint64 flags = PTE_FLAGS(*entry);
    uint64 step = 1ul << VA_SHIFT(level - 1);
    for (unsigned i = 0; i < PT_ENTRIES; i++)
        child[i] = PA_TO_PTE(pa + i * step) | flags;
    table_usage(child)->valid_count = PT_ENTRIES;
    // Build a multi-level split off-tree. Failure still leaves the original
    // huge leaf intact even when only the second allocation failed.
    if (to_base && level > 1 &&
        !split_leaf(&child[VA_TO_VPN(va, level - 1)], level - 1, va, true)) {
        free_table(child);
        return false;
    }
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

void vm_sync_table(pgtbl_t root)
{
    if (r_satp() == MAKE_SATP(root))
        sfence_vma();
    else
        user_table_changed(root);
}

pte_t *vm_getpte(pgtbl_t root, uint64 va, bool alloc)
{
    if (!root)
        root = kernel_pgtbl;
    int level;
    if (!alloc) {
        pte_t *entry = vm_lookup(root, va, &level);
        return level == 0 ? entry : NULL;
    }
    vm_txn_t tx;
    vm_begin(&tx, root, false);
    level = 0;
    pte_t *entry = walk(root, va, &level, &tx);
    if (entry && level) {
        if (split_leaf(entry, level, va, true)) {
            vm_sync_table(root);
            entry = vm_lookup(root, va, &level);
        } else {
            entry = NULL;
        }
    }
    vm_finish(&tx, entry != NULL);
    if (entry)
        table_usage(entry_table(entry))->known = false; // Writable slot handed to caller.
    return entry;
}

bool vm_valid_perm(int perm)
{
    return !(perm & ~PTE_PERM) && (perm & (PTE_R | PTE_X)) &&
           (!(perm & PTE_W) || (perm & PTE_R));
}

pte_t *vm_stage_table(vm_txn_t *tx, uint64 va)
{
    int level = 0;
    pte_t *entry = walk(tx->root, va, &level, tx);
    return level == 0 ? entry : NULL;
}

int vm_stage_leaf(vm_txn_t *tx, pte_t *entry, uint64 pa, int perm)
{
    return install(tx, entry, PA_TO_PTE(pa) | perm | PTE_MACHINE);
}

void vm_finish(vm_txn_t *tx, bool commit)
{
    if (!tx->first.used)
        return;

    // Keep physical addresses in invalid entries until stale translations
    // have been invalidated. The journal still reaches every detached table.
    for (vm_log_t *log = tx->head; log; log = log->prev) {
        for (unsigned i = log->used; i > 0; i--) {
            vm_run_t run = log->runs[i - 1];
            if (!commit)
                change_count(tx->root, entry_table(run.first), -(int)run.count);
            for (unsigned j = 0; j < run.count; j++)
                run.first[j] &= commit ? ~PTE_STAGED : ~(pte_t)PTE_V;
        }
    }
    vm_sync_table(tx->root);

    // Children were linked before any entries inside them were journaled.
    // Reverse order therefore releases every child after its last entry.
    for (vm_log_t *log = tx->head; log;) {
        vm_log_t *prev = log->prev;
        if (!commit) {
            for (unsigned i = log->used; i > 0; i--) {
                vm_run_t run = log->runs[i - 1];
                for (unsigned j = run.count; j > 0; j--) {
                    pte_t *entry = &run.first[j - 1];
                    pte_t old = *entry;
                    *entry = 0;
                    if (PTE_CHECK(old))
                        free_table((pgtbl_t)PTE_TO_PA(old));
                    else if (tx->own_data)
                        pmem_free(PTE_TO_PA(old), false);
                }
            }
        }
        if (prev)
            pmem_free((uint64)log, true);
        log = prev;
    }
}

int vm_mappages(pgtbl_t root, uint64 va, uint64 pa, uint64 len, int perm)
{
    if (!root || va >= VA_MAX || !len || len > VA_MAX - va ||
        va % PGSIZE || pa % PGSIZE || pa >= PA_MAX || !vm_valid_perm(perm))
        return -1;
    uint64 size = ALIGN_UP(len, PGSIZE);
    if (size > PA_MAX - pa)
        return -1;

    vm_txn_t tx;
    vm_begin(&tx, root, false);
    uint64 end = va + size;
    while (va < end) {
        pte_t *entry = vm_stage_table(&tx, va);
        if (!entry)
            goto fail;
        uint64 limit = MIN(end, ALIGN_DOWN(va, MEGAPAGE) + MEGAPAGE);
        for (; va < limit; va += PGSIZE, pa += PGSIZE, entry++)
            if (vm_stage_leaf(&tx, entry, pa, perm) < 0)
                goto fail;
    }
    vm_finish(&tx, true);
    return 0;

fail:
    vm_finish(&tx, false);
    return -1;
}

static void unmap_range(pgtbl_t root, pgtbl_t table, int level, uint64 va,
                        uint64 end, bool freeit, bool sparse)
{
    unsigned begin = VA_TO_VPN(va, level);
    unsigned last = VA_TO_VPN(end - 1, level);
    uint64 step = 1ul << VA_SHIFT(level);
    bool removed = false;

    for (unsigned i = begin; i <= last; i++) {
        pte_t entry = table[i];
        uint64 limit = MIN(end, ALIGN_DOWN(va, step) + step);
        if (!(entry & PTE_V)) {
            assert(sparse, "vm_unmappages: missing leaf");
        } else {
            if (level && !PTE_CHECK(entry) && limit - va != step) {
                assert(!freeit && split_leaf(&table[i], level, va, false), "vm_unmappages: split leaf");
                entry = table[i];
            }
            if (level && PTE_CHECK(entry)) {
                pgtbl_t child = (pgtbl_t)PTE_TO_PA(entry);
                unmap_range(root, child, level - 1, va, limit, freeit, sparse);
                if (*valid_count(child) != 0) {
                    va = limit;
                    continue;
                }
            } else {
                assert(!freeit || level == 0, "vm_unmappages: huge page ownership");
            }
            // A software marker distinguishes retirements from sparse holes.
            change_count(root, table, -1);
            table[i] = (entry & ~PTE_V) | PTE_STAGED;
            removed = true;
        }
        va = limit;
    }
    if (!removed)
        return;
    vm_sync_table(root);
    for (unsigned i = begin; i <= last; i++) {
        pte_t entry = table[i];
        if (!(entry & PTE_STAGED))
            continue;
        table[i] = 0;
        uint64 pa = PTE_TO_PA(entry);
        if (level && PTE_CHECK(entry))
            free_table((pgtbl_t)pa);
        else if (freeit)
            pmem_free(pa, check_inkernel(pa));
    }
}

void vm_unmappages(pgtbl_t root, uint64 va, uint64 len, bool freeit)
{
    assert(root && va < VA_MAX && len && len <= VA_MAX - va &&
           va % PGSIZE == 0, "vm_unmappages: range");
    unmap_range(root, root, 2, va, va + ALIGN_UP(len, PGSIZE), freeit, false);
}

void vm_unmap_sparse(pgtbl_t root, uint64 va, uint64 len)
{
    unmap_range(root, root, 2, va, va + len, true, true);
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
    free_table(pgtbl);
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
    vm_txn_t tx;
    vm_begin(&tx, root, false);
    for (uint64 pa = PLIC_BASE; pa < PLIC_BASE + PLIC_SIZE; pa += MEGAPAGE) {
        int level = 1;
        pte_t *entry = walk(root, pa, &level, &tx);
        if (!entry || install(&tx, entry, PA_TO_PTE(pa) | PTE_R | PTE_W | PTE_MACHINE) < 0) {
            vm_finish(&tx, false);
            return -1;
        }
    }
    vm_finish(&tx, true);
    return 0;
}

void kvm_init(void)
{
    pgtbl_t root = pmem_alloc(true);
    uint64 data = (uint64)KERNEL_DATA;
    if (!root ||
        vm_mappages(root, UART_BASE, UART_BASE, PGSIZE, PTE_R | PTE_W) ||
        vm_mappages(root, DISK_BASE, DISK_BASE, PGSIZE, PTE_R | PTE_W) ||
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

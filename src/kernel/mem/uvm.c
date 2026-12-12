#include "vm_internal.h"

static int cow_write(pgtbl_t table, pte_t *entry)
{
    pte_t old = *entry;
    if ((old & (PTE_V | PTE_U | PTE_COW)) != (PTE_V | PTE_U | PTE_COW))
        return -1;
    uint64 pa = PTE_TO_PA(old);
    pte_t flags = (PTE_FLAGS(old) & ~PTE_COW) | PTE_W;
    if (pmem_user_exclusive(pa)) {
        *entry = PA_TO_PTE(pa) | flags;
        vm_sync_table(table);
        return 0;
    }
    void *copy = pmem_alloc(false);
    if (!copy)
        return -1;
    memmove(copy, (const void *)pa, PGSIZE);
    *entry = PA_TO_PTE(copy) | flags;
    vm_sync_table(table);
    if (flags & PTE_X)
        asm volatile("fence.i" ::: "memory");
    pmem_free(pa, false);
    return 0;
}

static uint64 user_pa(pgtbl_t pgtbl, uint64 va, int perm)
{
    pte_t *pte = vm_getpte(pgtbl, va, false);
    if (!pte || !(*pte & PTE_V)) {
        proc_t *p = myproc();
        if (!p || p->pgtbl != pgtbl || uvm_lazy_fault(va, perm) < 0)
            return 0;
        pte = vm_getpte(pgtbl, va, false);
    }
    if (pte && perm == PTE_W && (*pte & PTE_COW) && cow_write(pgtbl, pte) < 0)
        return 0;
    int required = PTE_V | PTE_U | perm;
    if (!pte || (*pte & required) != required)
        return 0;
    return PTE_TO_PA(*pte) + va % PGSIZE;
}

static int copy_user(pgtbl_t pgtbl, uint64 user, uint64 kernel,
                     uint32 len, bool to_user)
{
    if (!len)
        return 0;
    if (user >= VA_MAX || len > VA_MAX - user || len > ~kernel)
        return -1;

    while (len)
    {
        uint64 pa = user_pa(pgtbl, user, to_user ? PTE_W : PTE_R);
        if (!pa)
            return -1;
        uint32 count = MIN(len, PGSIZE - user % PGSIZE);
        if (to_user)
            memmove((void *)pa, (const void *)kernel, count);
        else
            memmove((void *)kernel, (const void *)pa, count);
        user += count;
        kernel += count;
        len -= count;
    }
    return 0;
}

int uvm_copyin(pgtbl_t pgtbl, uint64 dst, uint64 src, uint32 len)
{
    return copy_user(pgtbl, src, dst, len, false);
}

int uvm_copyout(pgtbl_t pgtbl, uint64 dst, uint64 src, uint32 len)
{
    return copy_user(pgtbl, dst, src, len, true);
}

int uvm_copyin_str(pgtbl_t pgtbl, uint64 dst, uint64 src, uint32 maxlen)
{
    if (maxlen > ~dst)
        return -1;
    char *out = (char *)dst;
    while (maxlen)
    {
        uint64 pa = user_pa(pgtbl, src, PTE_R);
        if (!pa)
            return -1;
        uint32 count = MIN(maxlen, PGSIZE - src % PGSIZE);
        const char *in = (const char *)pa;
        for (uint32 i = 0; i < count; i++)
        {
            *out++ = in[i];
            if (in[i] == '\0')
                return 0;
        }
        src += count;
        maxlen -= count;
    }
    return -1;
}

// Walk each populated leaf table once. For a sparse source, an absent
// upper-level entry skips its entire subtree without allocating in the copy.
static int stage_range(vm_txn_t *tx, pgtbl_t source, uint64 va, uint64 end,
                       int perm, bool sparse)
{
    while (va < end) {
        pte_t *src = NULL;
        if (source) {
            int level;
            src = vm_lookup(source, va, &level);
            if (!src)
                return -1;
            if (level) {
                if (!sparse || (*src & PTE_V))
                    return -1;
                uint64 span = 1ul << VA_SHIFT(level);
                va = MIN(end, ALIGN_DOWN(va, span) + span);
                continue;
            }
        }
        uint64 span = 1ul << VA_SHIFT(1);
        uint64 limit = MIN(end, ALIGN_DOWN(va, span) + span);
        pte_t *dst = NULL;
        for (; va < limit; va += PGSIZE) {
            pte_t old = src ? *src++ : 0;
            if (source && !(old & PTE_V) && sparse)
                continue;
            if (source) {
                if ((old & (PTE_V | PTE_U)) != (PTE_V | PTE_U) || PTE_CHECK(old))
                    return -1;
                perm = old & (PTE_PERM | PTE_COW);
                if (perm & PTE_W)
                    perm = (perm & ~PTE_W) | PTE_COW;
            }
            unsigned slot = VA_TO_VPN(va, 0);
            if (!dst) {
                pte_t *entry = vm_stage_table(tx, va);
                if (!entry)
                    return -1;
                dst = entry - slot;
            }
            if (dst[slot] & PTE_V)
                return -1;
            uint64 pa;
            if (source) {
                pa = PTE_TO_PA(old);
                pmem_share_user(pa);
            } else {
                pa = (uint64)pmem_alloc(false);
                if (!pa)
                    return -1;
            }
            if (vm_stage_leaf(tx, &dst[slot], pa, perm) < 0) {
                pmem_free(pa, false);
                return -1;
            }
        }
    }
    return 0;
}

static int alloc_range(pgtbl_t root, uint64 begin, uint64 end, int perm)
{
    vm_txn_t tx;
    vm_begin(&tx, root, true);
    int result = stage_range(&tx, NULL, begin, end, perm, false);
    vm_finish(&tx, result == 0);
    return result;
}

static uint64 region_end(const mmap_region_t *node)
{
    return node->begin + (uint64)node->npages * PGSIZE;
}

// Hardware faults and kernel copies use the same reservation permissions.
int uvm_lazy_fault(uint64 va, int access)
{
    proc_t *p = myproc();
    int perm = 0;
    if (va >= USER_HEAP_BASE && va < p->heap_top)
        perm = PTE_U | PTE_R | PTE_W;
    else if (va >= MMAP_BEGIN && va < MMAP_END) {
        for (mmap_region_t *node = p->mmap; node && node->begin <= va; node = node->next)
            if (va < region_end(node)) {
                perm = node->perm;
                break;
            }
    }
    if (!(perm & access))
        return -1;
    uint64 base = ALIGN_DOWN(va, PGSIZE);
    if (alloc_range(p->pgtbl, base, base + PGSIZE, perm) < 0)
        return -1;
    if (perm & PTE_X)
        asm volatile("fence.i" ::: "memory");
    return 0;
}

void uvm_show_mmaplist(mmap_region_t *mmap)
{
    for (; mmap; mmap = mmap->next)
        printf("mmap: %x ~ %x (perm %p)\n",
               mmap->begin, region_end(mmap), (uint32)mmap->perm);
}

static uint64 uvm_mmap_find(mmap_region_t *head, uint64 len,
                            mmap_region_t **prev, mmap_region_t **next)
{
    uint64 begin = MMAP_BEGIN;
    *prev = NULL;
    *next = head;
    while (*next && (*next)->begin - begin < len)
    {
        begin = region_end(*next);
        *prev = *next;
        *next = (*next)->next;
    }
    return len <= MMAP_END - begin ? begin : 0;
}

uint64 uvm_mmap(uint64 begin, uint32 npages, int perm)
{
    uint64 size = (uint64)npages * PGSIZE;
    if (!size || size > MMAP_END - MMAP_BEGIN || begin % PGSIZE ||
        !vm_valid_perm(perm | PTE_U))
        return 0;

    proc_t *p = myproc();
    mmap_region_t *prev = NULL;
    mmap_region_t *next = p->mmap;
    if (!begin)
    {
        begin = uvm_mmap_find(next, size, &prev, &next);
        if (!begin)
            return 0;
    }
    else
    {
        if (begin < MMAP_BEGIN || begin > MMAP_END - size)
            return 0;
        while (next && region_end(next) <= begin)
        {
            prev = next;
            next = next->next;
        }
        if (next && next->begin < begin + size)
            return 0;
    }

    perm |= PTE_U;
    bool join_prev = prev && region_end(prev) == begin && prev->perm == perm;
    bool join_next = next && next->begin == begin + size && next->perm == perm;
    mmap_region_t *node = NULL;
    if (!join_prev && !join_next)
    {
        node = mmap_region_alloc();
        if (!node)
            return 0;
    }
    if (join_prev)
    {
        prev->npages += npages;
        if (join_next)
        {
            prev->npages += next->npages;
            prev->next = next->next;
            mmap_region_free(next);
        }
    }
    else if (join_next)
    {
        next->begin = begin;
        next->npages += npages;
    }
    else
    {
        *node = (mmap_region_t){ .begin = begin, .npages = npages,
                                .perm = perm, .next = next };
        if (prev)
            prev->next = node;
        else
            p->mmap = node;
    }
    return begin;
}

int uvm_munmap(uint64 begin, uint32 npages)
{
    uint64 size = (uint64)npages * PGSIZE;
    if (!size || size > MMAP_END - MMAP_BEGIN || begin % PGSIZE ||
        begin < MMAP_BEGIN || begin > MMAP_END - size)
        return -1;

    uint64 end = begin + size;
    proc_t *p = myproc();
    mmap_region_t **link = &p->mmap;
    while (*link && region_end(*link) <= begin)
        link = &(*link)->next;

    // Verify full coverage before touching any leaf or list link.
    uint64 covered = begin;
    for (mmap_region_t *node = *link; covered < end; node = node->next)
    {
        if (!node || node->begin > covered)
            return -1;
        covered = region_end(node);
    }

    mmap_region_t *first = *link;
    mmap_region_t *right = NULL;
    if (first->begin < begin && region_end(first) > end)
    {
        right = mmap_region_alloc();
        if (!right)
            return -1;
        *right = (mmap_region_t){ .begin = end, .npages = (region_end(first) - end) / PGSIZE,
                                 .perm = first->perm, .next = first->next };
    }

    vm_unmap_sparse(p->pgtbl, begin, size);
    if (right)
    {
        first->npages = (begin - first->begin) / PGSIZE;
        first->next = right;
        return 0;
    }
    if (first->begin < begin)
    {
        first->npages = (begin - first->begin) / PGSIZE;
        link = &first->next;
    }
    while (*link && (*link)->begin < end)
    {
        mmap_region_t *node = *link;
        uint64 old_end = region_end(node);
        if (old_end > end)
        {
            node->begin = end;
            node->npages = (old_end - end) / PGSIZE;
            break;
        }
        *link = node->next;
        mmap_region_free(node);
    }
    return 0;
}

uint64 uvm_heap_grow(pgtbl_t pgtbl, uint64 cur, uint32 len, int flag)
{
    if (!pgtbl || cur < USER_BASE || cur > MMAP_BEGIN || len > MMAP_BEGIN - cur ||
        !vm_valid_perm(flag))
        return -1;
    // brk 继续按需分配。exec 的新页表必须在装入各段前备好物理页。
    proc_t *p = myproc();
    if (p && p->pgtbl == pgtbl && flag == (PTE_R | PTE_W))
        return cur + len;
    uint64 begin = ALIGN_UP(cur, PGSIZE), end = ALIGN_UP(cur + len, PGSIZE);
    if (begin < end && alloc_range(pgtbl, begin, end, flag | PTE_U) < 0)
        return -1;
    return cur + len;
}

uint64 uvm_heap_ungrow(pgtbl_t pgtbl, uint64 cur, uint32 len)
{
    if (!pgtbl || cur < USER_HEAP_BASE || cur > MMAP_BEGIN || len > cur - USER_HEAP_BASE)
        return -1;
    uint64 end = cur - len;
    uint64 from = ALIGN_UP(end, PGSIZE);
    uint64 to = ALIGN_UP(cur, PGSIZE);
    if (from < to)
        vm_unmap_sparse(pgtbl, from, to - from);
    return end;
}

int64 uvm_ustack_grow(pgtbl_t pgtbl, uint64 old_pages, uint64 fault_addr)
{
    if (old_pages > (USER_STACK_TOP - MMAP_END) / PGSIZE)
        return -1;
    uint64 old_base = USER_STACK_TOP - old_pages * PGSIZE;
    if (fault_addr < MMAP_END || fault_addr >= old_base)
        return -1;

    uint64 base = ALIGN_DOWN(fault_addr, PGSIZE);
    if (alloc_range(pgtbl, base, old_base, PTE_R | PTE_W | PTE_U) < 0)
        return -1;
    return (USER_STACK_TOP - base) / PGSIZE;
}

int uvm_user_fault(uint64 va, int access)
{
    proc_t *p = myproc();
    pte_t *entry = vm_getpte(p->pgtbl, va, false);
    if (entry && (*entry & PTE_V))
        return access == PTE_W ? cow_write(p->pgtbl, entry) : -1;
    if (va < MMAP_END)
        return uvm_lazy_fault(va, access);
    if (access == PTE_X)
        return -1;
    int64 pages = uvm_ustack_grow(p->pgtbl, p->ustack_npage, va);
    if (pages < 0)
        return -1;
    printf("stack: %d -> %d pages\n", (int)p->ustack_npage, (int)pages);
    p->ustack_npage = pages;
    return 0;
}

// The source is quiescent in fork and the child is still private. Revoke
// write permissions only after all fallible child mappings have succeeded.
static void protect_shared_pages(pgtbl_t table, int level)
{
    for (unsigned i = 0; i < PGSIZE / sizeof(pte_t); i++) {
        pte_t entry = table[i];
        if (!(entry & PTE_V))
            continue;
        if (level && PTE_CHECK(entry))
            protect_shared_pages((pgtbl_t)PTE_TO_PA(entry), level - 1);
        else if ((entry & (PTE_W | PTE_U)) == (PTE_W | PTE_U))
            table[i] = (entry & ~PTE_W) | PTE_COW;
    }
}

int uvm_copy_pgtbl(pgtbl_t old, pgtbl_t new, uint64 heap_top,
                   uint64 stack_pages, mmap_region_t *mmap)
{
    if (!old || !new || old == new || heap_top < USER_HEAP_BASE ||
        heap_top > MMAP_BEGIN || stack_pages > (USER_STACK_TOP - MMAP_END) / PGSIZE)
        return -1;

    vm_txn_t tx;
    vm_begin(&tx, new, true);
    if (stage_range(&tx, old, USER_BASE, USER_HEAP_BASE, 0, false) < 0 ||
        stage_range(&tx, old, USER_HEAP_BASE, ALIGN_UP(heap_top, PGSIZE), 0, true) < 0)
        goto fail;
    uint64 stack_base = USER_STACK_TOP - stack_pages * PGSIZE;
    if (stage_range(&tx, old, stack_base, USER_STACK_TOP, 0, false) < 0)
        goto fail;
    for (; mmap; mmap = mmap->next) {
        if (stage_range(&tx, old, mmap->begin, region_end(mmap), 0, true) < 0)
            goto fail;
    }

    vm_finish(&tx, true);
    protect_shared_pages(old, 2);
    vm_sync_table(old);
    return 0;

fail:
    vm_finish(&tx, false);
    return -1;
}

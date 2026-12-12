#include "mod.h"

static alloc_region_t kern_region, user_region;

// Each entry is protected by the lock for the physical page's region.
#define MANAGED_PAGES ((128ul << 20) / PGSIZE)
static uint32 refs[MANAGED_PAGES];

static uint32 *page_refs(uint64 page)
{
    return &refs[(page - KERNEL_BASE) / PGSIZE];
}

bool check_inkernel(uint64 page)
{
    return page >= kern_region.begin && page < kern_region.end;
}

static void init_region(alloc_region_t *region, uint64 begin, uint64 end,
                        const char *name, bool in_kernel)
{
    region->begin = begin;
    region->end = end;
    spinlock_init(&region->lk, name);
    for (uint64 page = begin; page < end; page += PGSIZE) {
        *page_refs(page) = 1;
        pmem_free(page, in_kernel);
    }
}

void pmem_init(void)
{
    uint64 begin = ALIGN_UP((uint64)ALLOC_BEGIN, PGSIZE);
    uint64 end = ALIGN_DOWN((uint64)ALLOC_END, PGSIZE);
    uint64 user_begin = begin + KERN_PAGES * PGSIZE;
    assert(begin >= KERNEL_BASE && user_begin < end &&
           end - KERNEL_BASE <= MANAGED_PAGES * PGSIZE, "pmem layout");
    init_region(&kern_region, begin, user_begin, "kernel pages", true);
    init_region(&user_region, user_begin, end, "user pages", false);
}

// Pages are aligned and contain a whole number of eight-word groups.
static void page_zero(void *page)
{
    uint64 *words = page;
    for (unsigned i = 0; i < PGSIZE / sizeof(*words); i += 8)
    {
#pragma GCC unroll 8
        for (unsigned j = 0; j < 8; j++)
            words[i + j] = 0;
    }
}

void *pmem_alloc(bool in_kernel)
{
    alloc_region_t *region = in_kernel ? &kern_region : &user_region;
    spinlock_acquire(&region->lk);
    page_node_t *page = region->list_head.next;
    if (page)
    {
        *page_refs((uint64)page) = 1;
        region->list_head.next = page->next;
        region->allocable--;
    }
    spinlock_release(&region->lk);
    if (page)
        page_zero(page);
    return page;
}

void pmem_share_user(uint64 page)
{
    assert(page >= user_region.begin && page < user_region.end && page % PGSIZE == 0,
           "pmem_share_user: invalid page");
    spinlock_acquire(&user_region.lk);
    uint32 *count = page_refs(page);
    assert(*count && *count != (uint32)-1, "pmem_share_user: refcount");
    ++*count;
    spinlock_release(&user_region.lk);
}

// The caller owns a mapping. If it is the last one, only this address
// space can create another reference, and the process serializes its edits.
bool pmem_user_exclusive(uint64 page)
{
    spinlock_acquire(&user_region.lk);
    bool exclusive = *page_refs(page) == 1;
    spinlock_release(&user_region.lk);
    return exclusive;
}

void pmem_free(uint64 page, bool in_kernel)
{
    alloc_region_t *region = in_kernel ? &kern_region : &user_region;
    assert(page >= region->begin && page < region->end &&
           page % PGSIZE == 0, "pmem_free: invalid page");
    spinlock_acquire(&region->lk);
    uint32 *count = page_refs(page);
    assert(*count, "pmem_free: double free");
    if (--*count) {
        spinlock_release(&region->lk);
        return;
    }
    page_node_t *node = (page_node_t *)page;
    memset(node, 1, PGSIZE);
    node->next = region->list_head.next;
    region->list_head.next = node;
    region->allocable++;
    spinlock_release(&region->lk);
}

void pmem_stat(uint32 *kernel, uint32 *user)
{
    spinlock_acquire(&kern_region.lk);
    *kernel = kern_region.allocable;
    spinlock_release(&kern_region.lk);
    spinlock_acquire(&user_region.lk);
    *user = user_region.allocable;
    spinlock_release(&user_region.lk);
}

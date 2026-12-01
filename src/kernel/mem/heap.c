#include "mod.h"

#define HEAP_CLASS_COUNT 8
#define HEAP_DEFAULT_ALIGN 16

typedef struct heap_class heap_class_t;

typedef struct heap_page {
    uint64 pa;
    heap_class_t *owner; // 原子读写，NULL 表示此页已归还 Buddy
    uint32 free_count;
    uint64 used[2];      // 每位对应一个对象，1 表示不可分配
    struct heap_page *prev;
    struct heap_page *next;
} heap_page_t;

typedef struct heap_stats {
    uint32 pages;
    uint32 live;
} heap_stats_t;

struct heap_class {
    uint32 size;
    spinlock_t lock;
    heap_page_t *partial; // 有活对象且仍有空位的页
    heap_page_t *spare;   // 最多保留一张全空页
    heap_stats_t stats;
};

static heap_class_t classes[HEAP_CLASS_COUNT] = {
    {.size = 32},  {.size = 64},   {.size = 128},  {.size = 256},
    {.size = 512}, {.size = 1024}, {.size = 2048}, {.size = 4096}
};
static heap_page_t heap_pages[KERN_PAGES];

// 返回同时满足大小和对齐要求的最小档位。
static heap_class_t *heap_class_for(uint64 size, uint64 align) {
    if (size == 0 || align == 0 || (align & (align - 1)) != 0)
        return NULL;
    uint64 need = size > align ? size : align;
    for (int i = 0; i < HEAP_CLASS_COUNT; i++)
        if (classes[i].size >= need)
            return &classes[i];
    return NULL;
}

static int heap_page_index(uint64 pa) {
    uint64 begin = (uint64)ALLOC_BEGIN;
    uint64 end = begin + (uint64)KERN_PAGES * PGSIZE;
    if (pa < begin || pa >= end || pa % PGSIZE != 0)
        return -1;
    return (int)((pa - begin) / PGSIZE);
}

// 把堆页插入该档位的空闲链表。
static void partial_add(heap_class_t *c, heap_page_t *p) {
    p->prev = NULL;
    p->next = c->partial;
    if (p->next != NULL)
        p->next->prev = p;
    c->partial = p;
}

// 从空闲链表中移除一页。
static void partial_remove(heap_class_t *c, heap_page_t *p) {
    if (p->prev != NULL)
        p->prev->next = p->next;
    else
        c->partial = p->next;
    if (p->next != NULL)
        p->next->prev = p->prev;
    p->prev = NULL;
    p->next = NULL;
}

static heap_page_t *heap_grow_locked(heap_class_t *c) {
    uint64 pa = (uint64)pmem_try_alloc(true);
    if (pa == 0)
        return NULL;
    int index = heap_page_index(pa);
    assert(index >= 0, "heap: buddy returned an invalid page");
    heap_page_t *p = &heap_pages[index];
    assert(__atomic_load_n(&p->owner, __ATOMIC_ACQUIRE) == NULL,
           "heap: buddy returned an active page");

    uint32 count = PGSIZE / c->size;
    p->pa = pa;
    p->free_count = count;
    // 将没有对应对象的高位置 1，取反后只会看到可用空位。
    p->used[0] = count < 64 ? (~0ull << count) : 0;
    p->used[1] = count == 128 ? 0 : ~0ull;
    __atomic_store_n(&p->owner, c, __ATOMIC_RELEASE);
    c->stats.pages++;
    return p;
}

// 由启动核调用一次。各档的链表、缓存和计数初值均为零。
void kheap_init(void) {
    for (int i = 0; i < HEAP_CLASS_COUNT; i++)
        spinlock_init(&classes[i].lock, "heap");
}

void *kmalloc(uint64 size)
{
    return kmalloc_aligned(size, HEAP_DEFAULT_ALIGN);
}

// RV64IMAC 没有 ctz 指令。每次排除一半候选位，六步定位最低的 1。
static unsigned first_set_bit(uint64 bits)
{
    unsigned bit = 0;
    for (unsigned step = 32; step > 0; step >>= 1) {
        if ((bits & ((1ull << step) - 1)) == 0) {
            bits >>= step;
            bit += step;
        }
    }
    return bit;
}

void *kmalloc_aligned(uint64 size, uint64 align)
{
    heap_class_t *c = heap_class_for(size, align);
    if (c == NULL)
        return NULL;

    spinlock_acquire(&c->lock);
    heap_page_t *p = c->partial;
    if (p == NULL) {
        p = c->spare;
        if (p != NULL)
            c->spare = NULL;
        else
            p = heap_grow_locked(c);
        if (p == NULL) {
            spinlock_release(&c->lock);
            return NULL;
        }
        partial_add(c, p);
    }

    unsigned word = p->used[0] == ~0ull ? 1 : 0;
    uint64 available = ~p->used[word];
    assert(available != 0, "heap: free count disagrees with bitmap");
    unsigned bit = first_set_bit(available);
    p->used[word] |= 1ull << bit;
    p->free_count--;
    c->stats.live++;
    if (p->free_count == 0)
        partial_remove(c, p);
    void *result = (void *)(p->pa + (word * 64 + bit) * c->size);
    spinlock_release(&c->lock);
    return result;
}

void kfree(void *ptr) {
    if (ptr == NULL)
        return;
    uint64 address = (uint64)ptr;
    uint64 pa = address & ~((uint64)PGSIZE - 1);
    int index = heap_page_index(pa);
    assert(index >= 0, "heap free: address outside kernel page pool");

    // 先找到归属档，再持锁复核。归还 Buddy 的页可能被另一档重新申请。
    heap_page_t *p = &heap_pages[index];
    heap_class_t *c = __atomic_load_n(&p->owner, __ATOMIC_ACQUIRE);
    assert(c != NULL, "heap free: page does not belong to heap");
    spinlock_acquire(&c->lock);
    assert(__atomic_load_n(&p->owner, __ATOMIC_ACQUIRE) == c,
           "heap free: page does not belong to heap");

    uint64 offset = address - pa;
    assert(offset % c->size == 0, "heap free: address is not a block start");
    uint32 block = offset / c->size;
    uint64 bit = 1ull << (block % 64);
    assert((p->used[block / 64] & bit) != 0, "heap free: block already free");
    p->used[block / 64] &= ~bit;
    if (p->free_count == 0)
        partial_add(c, p);
    p->free_count++;
    c->stats.live--;

    if (p->free_count == PGSIZE / c->size) {
        partial_remove(c, p);
        if (c->spare == NULL) {
            c->spare = p;
        } else {
            __atomic_store_n(&p->owner, NULL, __ATOMIC_RELEASE);
            c->stats.pages--;
            pmem_free(pa, true);
        }
    }
    spinlock_release(&c->lock);
}

// 统计时按固定顺序持锁，取得同一时刻的计数，并在打印前释放所有锁。
static uint32 heap_snapshot(heap_stats_t *stats) {
    uint32 total = 0;
    for (int i = 0; i < HEAP_CLASS_COUNT; i++)
        spinlock_acquire(&classes[i].lock);
    for (int i = 0; i < HEAP_CLASS_COUNT; i++) {
        total += classes[i].stats.pages;
        if (stats != NULL)
            stats[i] = classes[i].stats;
        spinlock_release(&classes[i].lock);
    }
    return total;
}

uint32 kheap_pages(void) {
    return heap_snapshot(NULL);
}

void kheap_print(void)
{
    heap_stats_t stats[HEAP_CLASS_COUNT];
    uint32 total = heap_snapshot(stats);
    printf("heap: %d pages\n", (int)total);
    printf("block bytes | pages | live blocks\n");
    for (int i = 0; i < HEAP_CLASS_COUNT; i++)
        printf("%d | %d | %d\n", (int)classes[i].size,
               (int)stats[i].pages, (int)stats[i].live);
}

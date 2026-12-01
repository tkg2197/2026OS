# lab2

下面是我写的内存管理系统的一些个人优化。



## 将buddy分配器的单向链表改成双向链表

先来简单介绍一下我的buddy分配器的实现：

维护两个buddy_region结构体，分别代表内核区和用户区

```c
typedef struct buddy_region {
    // 保存地址所以用64位
    uint64 begin, end;
    uint32 npages, allocable;
    spinlock_t lk;
    // 为每个阶数的块首建立链表
    page_node_t *free[BUDDY_MAX_ORDER + 1];
    // 多个buddy区域共用一个state数组,但在初始化的时候指向state数组的不同位置
    int16 *state; // 指向内核区或者用户区的page_state数组
} buddy_region_t;
```

其中，为每个order的空闲块首都建立链表，而指针state指向page_state数组的对应位置

```c
static int16 page_state[BUDDY_PAGE_CAP];
```

对于state中的数值，我们做如下约定：

| state[index] | 含义                    |
| ------------ | ----------------------- |
| 0            | 空闲块首页，order = 0   |
| 1            | 空闲块首页，order = 1   |
| 2            | 空闲块首页，order = 2   |
| k ≥ 0        | 空闲块首页，order = k   |
| -1           | 不是当前内存块的首页    |
| -2           | 已分配块首页，order = 0 |
| -3           | 已分配块首页，order = 1 |
| -4           | 已分配块首页，order = 2 |
| -2-k         | 已分配块首页，order = k |

这样就不用在链表中查询buddy页是否空闲，可以直接在state数组中用O(1)时间来查询。

这样设计是可行的，但是有一个问题：当我们想要从链表中删去buddy的伙伴时，这个操作是O(n)的：

```c
static void list_remove(buddy_region_t *r, uint32 index, unsigned order){
    page_node_t *target = (page_node_t *)page_address(r, index);
    page_node_t **link = &r->free[order];
    while (*link != NULL && *link != target) {
        link = &(*link)->next;
    }
    if (*link == NULL) {
        spinlock_release(&r->lk);
        panic("buddy: state/list mismatch");
        return;
    }
    *link = target->next;
    r->state[index] = STATE_UNUSED;
}
```

我们自然的能想到把分配器从单向链表改成双向链表就能解决这个问题

![img](pictures/lab2/optimizations/buddy-free-list.svg)

这样，寻找伙伴、删除伙伴、单次合并都成为了O(1)的操作。

```c
static void list_remove(buddy_region_t *r, uint32 index, unsigned order) {
    page_node_t *node = (page_node_t *)page_address(r, index);
    if (node->prev != NULL)
        node->prev->next = node->next;
    else {
        assert(r->free[order] == node, "buddy: state/list mismatch");
        r->free[order] = node->next;
    }
    if (node->next != NULL)
        node->next->prev = node->prev;
    r->state[index] = STATE_UNUSED;
}
```





## 锁外清零物理页

xv6源码中分配页面和清零物理页这两个操作都需要持有锁，但实际上，清零物理页的操作完全可以在临界区外进行，因为页面一旦从空闲链表中移除，就已经归当前申请者独占，其他 CPU 无法通过分配器再次获得该页面。

具体实现：

```c
void *pmem_try_alloc_order(unsigned order, bool in_kernel) {
    assert(order <= BUDDY_MAX_ORDER, "buddy alloc: bad order");
    buddy_region_t *r = region_of(in_kernel);
    spinlock_acquire(&r->lk);
    unsigned found = order;
    while (found <= BUDDY_MAX_ORDER && r->free[found] == NULL)
        found++;
    if (found > BUDDY_MAX_ORDER) {
        spinlock_release(&r->lk);
        return NULL;
    }
    uint32 index = list_pop(r, found);
    while (found > order) {
        found--;
        list_push(r, index + (1u << found), found);
    }
    r->state[index] = (int16)STATE_ALLOC(order);
    r->allocable -= 1u <<order;
    spinlock_release(&r->lk);
    void *block = (void *)page_address(r, index);
    memset(block, 0, (uint64)PGSIZE << order);
    return block;
}
```



## 优化memset()的执行效率

现在每次buddy分配器调用pmem_try_alloc_order时都要使用memset，而现在memset是逐字节写入的，效率较低。

我们想到，RISC-V 64 位处理器支持一次写入 8 字节。由于 Buddy 分配的内存天然满足 4 KiB 对齐，可以专门实现一个快速清零函数：

```c
static void page_zero(void *addr, uint64 size)
{
    uint64 *p = (uint64 *)addr;

    for (uint64 i = 0; i < size / 8; i++)
        p[i] = 0;
}
```

| 清零一张4 KiB物理页    | 写入次数（按标量实现） |
| ---------------------- | ---------------------- |
| 逐字节写入             | 4096                   |
| 64位写入               | 512                    |
| 64位写入 + 8次循环展开 | 512，循环仅64轮        |

这样，就能将写入指令数量减少到原来的1/8。



## 通过位运算来在堆中寻找空闲块

一般在堆中寻找空闲对象的朴素实现时遍历所有块，直到遇到第一个空闲块：

```c
static void *heap_take_locked(heap_page_t *p) {
    uint32 size = heap_sizes[p->class_index];
    uint32 count = PGSIZE / size;
    for (uint32 i = 0; i < count; i++) {
        uint32 word = i / 64;
        uint64 bit = (uint64)1 << (i % 64);
        if ((p->used[word] & bit) == 0) {
            p->used[word] |= bit;
            p->free_count--;
            if (p->free_count == 0)
                partial_remove(p);
            return (void *)(p->pa + (uint64)i * size);
        }
    }
    spinlock_release(&heap_lock);
    panic("heap: free count disagrees with bitmap");
    return NULL;
}
```

但是，对于 32 字节的对象，一张物理页可以容纳 128 个对象，最坏情况下需要检查 128 次。有没有更好的办法呢？

考虑我们已经把位图保存成两个uint64，我们完全可以通过先取反、再定位最低位的1的方式来找到空闲对象

![image-20261201085006910](pictures/lab2/optimizations/heap-bitmap.png)

这样，不仅缩短了搜索的时间，还缩短了持有heap_lock的时间

```c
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
    unsigned bit = __builtin_ctzll(available);
    p->used[word] |= 1ull << bit;
    p->free_count--;
    c->stats.live++;
    if (p->free_count == 0)
        partial_remove(c, p);
    void *result = (void *)(p->pa + (word * 64 + bit) * c->size);
    spinlock_release(&c->lock);
    return result;
}
```





## 优化堆页的释放策略

关于堆页的释放策略，简单的实现是当kfree()把一张堆页中最后一个块也释放时，立即把整张页都归还给buddy分配器。这种策略节约内存，但是会导致一种性能问题。例如，程序不断重复：

```c
for (int i = 0; i < 10000; i++) {
    void *p = kmalloc(64);
    kfree(p);
}
```

每轮都可能触发物理页申请、4 KiB 清零、物理页释放以及伙伴拆分和合并。

优化策略是，**每个大小类别保留至多一张完全空闲的物理页作为缓存**。这样，像这种反复释放申请的操作就不会反复触发物理页申请和物理页释放，通过增加少量的缓存开销降低了分配的延迟。**这个设计本质上是利用内存分配的时间局部性：刚刚被释放的资源，很可能在短时间内再次被需要。**



## 减小内核堆的锁粒度

目前所有大小类别共用一个 `heap_lock`。

这意味着 CPU0 分配32字节对象时，CPU1 即使只是分配512字节对象，也必须等待。

可以为每个大小类别设置独立的锁，并额外设计安全的页面归属管理机制，使不同类别的分配能够并行执行。

```c
struct heap_class {
    uint32 size;
    spinlock_t lock;
    heap_page_t *partial; // 有活对象且仍有空位的页
    heap_page_t *spare;   // 最多保留一张全空页
    heap_stats_t stats;
};
```





## 将PLIC使用大页映射

内核普通内存已经使用大页映射，但是 PLIC 仍使用普通4 KiB页映射。

而你当前`PLIC_SIZE` 为 `0x04000000`，即64 MiB，起始地址也满足2 MiB对齐。

在保持原有 MMIO 范围与权限的前提下，可以尝试直接使用已有的大页映射函数。

```c
void kvm_init(void) {
    uint64 data = (uint64)KERNEL_DATA;
    uint64 begin = (uint64)ALLOC_BEGIN;
    uint64 end = (uint64)ALLOC_END;
    kernel_pgtbl = (pgtbl_t)pmem_alloc(true);
    vm_mappages(kernel_pgtbl, UART_BASE, UART_BASE, PGSIZE, PTE_R | PTE_W);
    vm_mappages_huge(kernel_pgtbl, PLIC_BASE, PLIC_BASE, PLIC_SIZE, PTE_R | PTE_W);
    vm_mappages_huge(kernel_pgtbl, KERNEL_BASE, KERNEL_BASE, data - KERNEL_BASE, PTE_R | PTE_X);
    vm_mappages_huge(kernel_pgtbl, data, data, begin - data, PTE_R | PTE_W);
    vm_mappages_huge(kernel_pgtbl, begin, begin, end - begin, PTE_R | PTE_W);
}
```



## 批量刷新TLB

普通的 `vm_unmappages()` 每解除一个叶子映射，就执行一次 `vm_sync()`。

而 `vm_sync()` 会执行全量的本地地址翻译同步，即 `sfence.vma zero, zero`。

如果需要解除1024个普通页的映射，就需要执行1024次全量同步。

可以针对普通页设计批量解映射流程：

![image-20261201091925225](pictures/lab2/optimizations/tlb-batch.png)

但有一个重要的正确性问题：**必须在旧地址翻译失效之后，才能将对应物理页重新交给分配器。** 因此批量刷新还需要延迟物理页释放。

这里采用的策略是，如果需要free，就把待回收页的物理地址暂时存放在无效的pte中，等vm_sync执行完再归还物理页。

```c
void vm_unmappages(pgtbl_t pgtbl, uint64 va, uint64 len, bool freeit) {
    uint64 start = va;
    uint64 end = va + vm_round_len(va, len);
    while (va < end) {
        int level;
        pte_t *pte = vm_lookup(pgtbl, va, &level);
        assert(pte != NULL, "vm_unmap: not mapped");
        uint64 size = VM_LEVEL_SIZE(level);
        assert(!freeit || level == 0, "vm_unmap: huge backing must be freed by its owner");
        if ((va & (size - 1)) != 0 || size > end - va) {
            vm_split(pte, level);
            continue;
        }
        // V 清零即解除映射。待回收页的物理地址暂存在无效 PTE 中。
        *pte = freeit ? (*pte & ~PTE_V) : 0;
        va += size;
    }
    vm_sync();

    // Lab2 的调用者独占待修改页表。本核旧翻译失效后才归还物理页。
    if (freeit) {
        for (va = start; va < end; va += PGSIZE) {
            pte_t *pte = vm_getpte(pgtbl, va, false);
            uint64 pa = PTE_TO_PA(*pte);
            *pte = 0;
            pmem_free(pa, false);
        }
    }
}
```



## 大页的细粒度拆分

假设已经建立2 MiB大页映射，现在只需要解除中间的一个4 KiB页。现在支持把大页重新拆分成小页，然后只释放需要的小页：

```c
void vm_unmappages(pgtbl_t pgtbl, uint64 va, uint64 len, bool freeit) {
    uint64 end = va + vm_round_len(va, len);
    while (va < end) {
        int level;
        pte_t *pte = vm_lookup(pgtbl, va, &level);
        assert(pte != NULL, "vm_unmap: not mapped");
        uint64 size = VM_LEVEL_SIZE(level);
        assert(!freeit || level == 0, "vm_unmap: huge backing must be freed by its owner");
        if ((va & (size - 1)) != 0 || size > end - va) {
            vm_split(pte, level);
            continue;
        }
        uint64 pa = PTE_TO_PA(*pte);
        *pte = 0;
        vm_sync();
        if (freeit)
            pmem_free(pa, false);
        va += size;
    }
}
```

这种设计兼顾了两种需求：

- 大页减少页表空间占用、降低 TLB 压力。
- 小页提供细粒度的权限控制与内存管理能力。

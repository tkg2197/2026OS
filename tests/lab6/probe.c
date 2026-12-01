#include "../proc/mod.h"
#include "../syscall/mod.h"
#include "../trap/mod.h"

static sleeplock_t test_lock;
static uint32 flags;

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
    default:
        return -1;
    }
}

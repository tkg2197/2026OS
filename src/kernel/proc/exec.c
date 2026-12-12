#include "mod.h"

// 新页表尚未启用，直接向用户段对应的物理页填充文件内容。
static int load_segment(inode_t *ip, pgtbl_t table, const program_header_t *ph)
{
    uint64 copied = 0;
    while (copied < ph->file_size) {
        pte_t *pte = vm_getpte(table, ph->va + copied, false);
        if (!pte || !(*pte & PTE_V) || !(*pte & PTE_U))
            return -1;
        uint32 n = MIN(PGSIZE, ph->file_size - copied);
        if (inode_read_data(ip, ph->off + copied, n, (void *)PTE_TO_PA(*pte), false) != n)
            return -1;
        copied += n;
    }
    return 0;
}

static uint64 prepare_heap(pgtbl_t table, inode_t *ip, elf_header_t *eh)
{
    uint32 size = ip->disk_info.size;
    if (ip->disk_info.type != INODE_TYPE_DATA ||
        inode_read_data(ip, 0, sizeof(*eh), eh, false) != sizeof(*eh) ||
        eh->magic != ELF_MAGIC || eh->elf[0] != 2 || eh->elf[1] != 1 ||
        eh->type != 2 || eh->machine != 243 || eh->ph_ent_size != sizeof(program_header_t) ||
        eh->ph_off > size || eh->ph_ent_num > (size - eh->ph_off) / sizeof(program_header_t))
        return -1;

    bool entry_ok = false;
    uint64 top = USER_BASE;
    for (uint32 i = 0; i < eh->ph_ent_num; i++) {
        program_header_t ph;
        uint32 off = eh->ph_off + i * sizeof(ph);
        if (inode_read_data(ip, off, sizeof(ph), &ph, false) != sizeof(ph))
            return -1;
        if (ph.type != ELF_PROG_LOAD)
            continue;
        if (ph.mem_size < ph.file_size || ph.off > size || ph.file_size > size - ph.off ||
            ph.va % PGSIZE || ph.va < top || ph.va >= MMAP_BEGIN ||
            ph.mem_size > MMAP_BEGIN - ph.va || ph.mem_size > (uint32)-1)
            return -1;
        if (!ph.mem_size)
            continue;
        int perm = 0;
        if (ph.flags & ELF_PROG_FLAG_READ)
            perm |= PTE_R;
        if (ph.flags & ELF_PROG_FLAG_WRITE)
            perm |= PTE_W;
        if (ph.flags & ELF_PROG_FLAG_EXEC) {
            perm |= PTE_X;
            if (eh->entry >= ph.va && eh->entry < ph.va + ph.file_size)
                entry_ok = true;
        }
        // pmem_alloc 已清零，文件数据末尾到 mem_size 的区域就是 BSS。
        top = uvm_heap_grow(table, ph.va, ph.mem_size, perm);
        if (top == (uint64)-1 || load_segment(ip, table, &ph) < 0)
            return -1;
    }
    if (!entry_ok)
        return -1;
    return MAX(top, USER_HEAP_BASE);
}

static uint64 prepare_stack(pgtbl_t table, char **argv, int *argc)
{
    uint64 base = USER_STACK_TOP - PGSIZE;
    if (uvm_ustack_grow(table, 0, base) != 1)
        return -1;
    uint64 sp = USER_STACK_TOP;
    uint64 list[ELF_MAXARGS + 1];
    int n = 0;
    while (argv[n]) {
        if (n == ELF_MAXARGS)
            return -1;
        uint32 len = strlen(argv[n]) + 1;
        sp = ALIGN_DOWN(sp - len, 16);
        if (sp < base || uvm_copyout(table, sp, (uint64)argv[n], len) < 0)
            return -1;
        list[n++] = sp;
    }
    list[n] = 0;
    uint32 bytes = (n + 1) * sizeof(uint64);
    sp = ALIGN_DOWN(sp - bytes, 16);
    if (sp < base || uvm_copyout(table, sp, (uint64)list, bytes) < 0)
        return -1;
    *argc = n;
    return sp;
}

int proc_exec(char *path, char **argv)
{
    proc_t *p = myproc();
    trapframe_t *tf = pmem_alloc(true);
    if (!tf)
        return -1;
    pgtbl_t table = proc_pgtbl_init((uint64)tf);
    if (!table)
        goto fail;
    inode_t *ip = path_to_inode(path);
    if (!ip)
        goto fail;

    elf_header_t eh;
    inode_lock(ip);
    uint64 top = prepare_heap(table, ip, &eh);
    inode_unlock(ip);
    inode_put(ip);
    if (top == (uint64)-1)
        goto fail;

    int argc;
    uint64 sp = prepare_stack(table, argv, &argc);
    if (sp == (uint64)-1)
        goto fail;
    tf->sp = sp;
    tf->a0 = argc;
    tf->a1 = sp;
    tf->user_to_kern_epc = eh.entry;
    tf->user_to_kern_satp = p->tf->user_to_kern_satp;
    tf->user_to_kern_sp = p->tf->user_to_kern_sp;
    tf->user_to_kern_trapvector = p->tf->user_to_kern_trapvector;

    // 所有可能失败的操作均已完成。替换地址空间时保留进程身份、文件和工作目录。
    pgtbl_t old_table = p->pgtbl;
    trapframe_t *old_tf = p->tf;
    push_off();
    tf->user_to_kern_hartid = r_tp();
    p->tf = tf;
    p->pgtbl = table;
    p->tlb_clean_harts = 0;
    p->heap_base = p->heap_top = top;
    p->ustack_npage = 1;
    asm volatile("fence.i" ::: "memory");
    pop_off();

    char *name = path;
    for (char *s = path; *s; s++)
        if (*s == '/')
            name = s + 1;
    uint32 len = MIN(strlen(name), PROC_NAME_LEN - 1);
    memmove(p->name, name, len);
    p->name[len] = 0;
    while (p->mmap) {
        mmap_region_t *node = p->mmap;
        p->mmap = node->next;
        mmap_region_free(node);
    }
    uvm_destroy_pgtbl(old_table);
    pmem_free((uint64)old_tf, true);
    return argc;

fail:
    uvm_destroy_pgtbl(table);
    pmem_free((uint64)tf, true);
    return -1;
}

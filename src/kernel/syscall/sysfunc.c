#include "mod.h"
#include "../proc/mod.h"
#include "../trap/mod.h"

uint64 sys_print_str(void)
{
    char buf[STR_MAXLEN + 1];
    if (arg_str(0, buf, sizeof(buf)) < 0)
        return -1;
    printf("%s", buf);
    return 0;
}

uint64 sys_brk(void)
{
    proc_t *p = myproc();
    uint64 old = p->heap_top;
    uint64 top = arg_raw(0);
    if (!top)
        return old;
    uint64 len = top < old ? old - top : top - old;
    if (len > (uint32)-1)
        return -1;

    uint64 result;
    if (top < old)
        result = uvm_heap_ungrow(p->pgtbl, old, len);
    else
        result = uvm_heap_grow(p->pgtbl, old, len);
    if (result == (uint64)-1)
        return -1;
    p->heap_top = result;
    return result;
}

static bool valid_map_length(uint64 len)
{
    return len && len <= (uint32)-1 && len % PGSIZE == 0;
}

uint64 sys_mmap(void)
{
    uint64 len = arg_raw(1);
    if (!valid_map_length(len))
        return 0;
    return uvm_mmap(arg_raw(0), len / PGSIZE, PTE_R | PTE_W);
}

uint64 sys_munmap(void)
{
    uint64 len = arg_raw(1);
    if (!valid_map_length(len))
        return -1;
    return uvm_munmap(arg_raw(0), len / PGSIZE);
}

uint64 sys_print_int(void)
{
    printf("%d", (int)(uint32)arg_raw(0));
    return 0;
}

uint64 sys_getpid(void)
{
    return myproc()->pid;
}

uint64 sys_fork(void)
{
    return proc_fork();
}

uint64 sys_wait(void)
{
    return proc_wait(arg_raw(0));
}

uint64 sys_exit(void)
{
    proc_exit((int)(uint32)arg_raw(0));
}

uint64 sys_sleep(void)
{
    timer_wait(arg_raw(0));
    return 0;
}

uint64 sys_alloc_block(void)
{
    return bitmap_alloc_block();
}

uint64 sys_free_block(void)
{
    uint64 block = arg_raw(0);
    if (block < sb.data_firstblock || block >= sb.total_blocks)
        return -1;
    bitmap_free_block(block);
    return 0;
}

uint64 sys_alloc_inode(void)
{
    return bitmap_alloc_inode();
}

uint64 sys_free_inode(void)
{
    uint64 ino = arg_raw(0);
    if (ino >= sb.total_inodes)
        return -1;
    bitmap_free_inode(ino);
    return 0;
}

uint64 sys_show_bitmap(void)
{
    if (arg_raw(0) > 1)
        return -1;
    bitmap_print(arg_raw(0) == 0);
    return 0;
}

uint64 sys_get_block(void)
{
    if (arg_raw(0) >= sb.total_blocks)
        return -1;
    buffer_t *buf = buffer_get(arg_raw(0));
    return buf ? (uint64)buf : (uint64)-1;
}

uint64 sys_put_block(void)
{
    buffer_t *buf = buffer_owned(arg_raw(0));
    if (!buf)
        return -1;
    buffer_put(buf);
    return 0;
}

uint64 sys_read_block(void)
{
    buffer_t *buf = buffer_owned(arg_raw(0));
    if (!buf)
        return -1;
    return uvm_copyout(myproc()->pgtbl, arg_raw(1), (uint64)buf->data, BLOCK_SIZE);
}

uint64 sys_write_block(void)
{
    buffer_t *buf = buffer_owned(arg_raw(0));
    if (!buf)
        return -1;
    void *page = pmem_alloc(true);
    if (!page)
        return -1;
    int result = uvm_copyin(myproc()->pgtbl, (uint64)page, arg_raw(1), BLOCK_SIZE);
    if (!result) {
        memmove(buf->data, page, BLOCK_SIZE);
        buffer_write(buf);
    }
    pmem_free((uint64)page, true);
    return result;
}

uint64 sys_show_buffer(void)
{
    buffer_print_info();
    return 0;
}

uint64 sys_flush_buffer(void)
{
    buffer_freemem(arg_raw(0));
    return 0;
}

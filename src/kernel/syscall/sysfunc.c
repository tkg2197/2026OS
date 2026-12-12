#include "mod.h"
#include "../proc/mod.h"
#include "../trap/mod.h"

uint64 sys_brk(void)
{
    proc_t *p = myproc();
    uint64 old = p->heap_top;
    uint64 top = arg_raw(0);
    if (!top)
        return old;
    uint64 len = top < old ? old - top : top - old;
    if (top < p->heap_base || len > (uint32)-1)
        return -1;

    uint64 result;
    if (top < old)
        result = uvm_heap_ungrow(p->pgtbl, old, len);
    else
        result = uvm_heap_grow(p->pgtbl, old, len, PTE_R | PTE_W);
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

uint64 sys_exec(void)
{
    char path[STR_MAXLEN + 1];
    uint64 args = arg_raw(1);
    if (arg_str(0, path, sizeof(path)) < 0 || !args)
        return -1;
    // 参数字符串放在临时页中，避免耗尽一页大小的内核栈。
    char *storage = pmem_alloc(true);
    if (!storage)
        return -1;
    char *argv[ELF_MAXARGS + 1];
    int result = -1;
    pgtbl_t table = myproc()->pgtbl;
    for (int i = 0; i <= ELF_MAXARGS; i++) {
        uint64 addr;
        if (uvm_copyin(table, (uint64)&addr, args + i * sizeof(addr), sizeof(addr)) < 0)
            break;
        if (!addr) {
            argv[i] = NULL;
            result = proc_exec(path, argv);
            break;
        }
        if (i == ELF_MAXARGS)
            break;
        argv[i] = storage + i * ELF_MAXARG_LEN;
        if (uvm_copyin_str(table, (uint64)argv[i], addr, ELF_MAXARG_LEN) < 0)
            break;
    }
    pmem_free((uint64)storage, true);
    return result;
}

static int free_fd(void)
{
    for (int fd = 0; fd < N_OPEN_FILE_PER_PROC; fd++)
        if (!myproc()->open_file[fd])
            return fd;
    return -1;
}

uint64 sys_open(void)
{
    char path[STR_MAXLEN + 1];
    int fd = free_fd();
    if (fd < 0 || arg_str(0, path, sizeof(path)) < 0)
        return -1;
    file_t *f = file_open(path, arg_raw(1));
    if (!f)
        return -1;
    myproc()->open_file[fd] = f;
    return fd;
}

uint64 sys_close(void)
{
    uint32 fd;
    file_t *f;
    if (arg_fd(0, &fd, &f) < 0)
        return -1;
    myproc()->open_file[fd] = NULL;
    file_close(f);
    return 0;
}

uint64 sys_read(void)
{
    file_t *f;
    if (arg_fd(0, NULL, &f) < 0)
        return 0;
    return file_read(f, arg_raw(1), arg_raw(2), true);
}

uint64 sys_write(void)
{
    file_t *f;
    if (arg_fd(0, NULL, &f) < 0)
        return 0;
    return file_write(f, arg_raw(1), arg_raw(2), true);
}

uint64 sys_lseek(void)
{
    file_t *f;
    if (arg_fd(0, NULL, &f) < 0)
        return -1;
    uint32 pos = file_lseek(f, arg_raw(1), arg_raw(2));
    return pos == (uint32)-1 ? (uint64)-1 : pos;
}

uint64 sys_dup(void)
{
    file_t *f;
    int fd = free_fd();
    if (fd < 0 || arg_fd(0, NULL, &f) < 0)
        return -1;
    myproc()->open_file[fd] = file_dup(f);
    return fd;
}

uint64 sys_fstat(void)
{
    file_t *f;
    if (arg_fd(0, NULL, &f) < 0)
        return -1;
    return file_get_stat(f, arg_raw(1)) ? -1 : 0;
}

uint64 sys_get_dentries(void)
{
    file_t *f;
    if (arg_fd(0, NULL, &f) < 0 || !f->readable)
        return -1;
    inode_lock(f->ip);
    uint32 n = dentry_transmit(f->ip, arg_raw(1), arg_raw(2), true);
    inode_unlock(f->ip);
    return n == (uint32)-1 ? (uint64)-1 : n;
}

uint64 sys_mkdir(void)
{
    char path[STR_MAXLEN + 1];
    if (arg_str(0, path, sizeof(path)) < 0)
        return -1;
    inode_t *ip = path_create_inode(path, INODE_TYPE_DIR, INODE_MAJOR_DEFAULT, INODE_MINOR_DEFAULT);
    if (!ip)
        return -1;
    inode_put(ip);
    return 0;
}

uint64 sys_chdir(void)
{
    char path[STR_MAXLEN + 1];
    if (arg_str(0, path, sizeof(path)) < 0)
        return -1;
    inode_t *ip = path_to_inode(path);
    if (!ip)
        return -1;
    inode_lock(ip);
    bool dir = ip->disk_info.type == INODE_TYPE_DIR;
    inode_unlock(ip);
    if (!dir) {
        inode_put(ip);
        return -1;
    }
    inode_put(myproc()->cwd);
    myproc()->cwd = ip;
    return 0;
}

uint64 sys_print_cwd(void)
{
    char path[STR_MAXLEN + 1];
    uint32 offset = inode_to_path(myproc()->cwd, path, sizeof(path));
    if (offset == (uint32)-1)
        return -1;
    printf("current work directory = %s\n", path + offset);
    return 0;
}

uint64 sys_link(void)
{
    char old[STR_MAXLEN + 1], new[STR_MAXLEN + 1];
    if (arg_str(0, old, sizeof(old)) < 0 || arg_str(1, new, sizeof(new)) < 0)
        return -1;
    return path_link(old, new) ? -1 : 0;
}

uint64 sys_unlink(void)
{
    char path[STR_MAXLEN + 1];
    if (arg_str(0, path, sizeof(path)) < 0)
        return -1;
    return path_unlink(path) ? -1 : 0;
}

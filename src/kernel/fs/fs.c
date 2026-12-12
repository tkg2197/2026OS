#include "mod.h"
#include "../proc/mod.h"

super_block_t sb; /* 超级块 */

/* 基于superblock输出磁盘布局信息 (for debug) */
static void sb_print()
{
	printf("\ndisk layout information:\n");
	printf("1. super block:  block[0]\n");
	printf("2. inode bitmap: block[%d - %d]\n", sb.inode_bitmap_firstblock,
		sb.inode_bitmap_firstblock + sb.inode_bitmap_blocks - 1);
	printf("3. inode region: block[%d - %d]\n", sb.inode_firstblock,
		sb.inode_firstblock + sb.inode_blocks - 1);
	printf("4. data bitmap:  block[%d - %d]\n", sb.data_bitmap_firstblock,
		sb.data_bitmap_firstblock + sb.data_bitmap_blocks - 1);
	printf("5. data region:  block[%d - %d]\n", sb.data_firstblock,
		sb.data_firstblock + sb.data_blocks - 1);
	printf("block size = %d Byte, total size = %d MB, total inode = %d\n\n", sb.block_size,
		(int)((unsigned long long)(sb.total_blocks) * sb.block_size / 1024 / 1024), sb.total_inodes);
}

/* 文件系统初始化 */
void fs_init()
{
    buffer_init();
    buffer_t *buf = buffer_get(FS_SB_BLOCK);
    memmove(&sb, buf->data, sizeof(sb));
    buffer_put(buf);
    assert(sb.magic_num == FS_MAGIC && sb.block_size == BLOCK_SIZE, "bad superblock");
    sb_print();
    inode_init();
    file_init();
    device_init();
}

static file_t file_table[N_FILE];
static spinlock_t lk_file_table;

void file_init(void)
{
    spinlock_init(&lk_file_table, "file table");
}

file_t *file_alloc(void)
{
    spinlock_acquire(&lk_file_table);
    for (file_t *f = file_table; f < file_table + N_FILE; f++) {
        if (!f->ref) {
            *f = (file_t){ .ref = 1 };
            spinlock_release(&lk_file_table);
            return f;
        }
    }
    spinlock_release(&lk_file_table);
    return NULL;
}

file_t *file_open(char *path, uint32 mode)
{
    uint32 access = FILE_OPEN_READ | FILE_OPEN_WRITE;
    if (!(mode & access) || (mode & ~(access | FILE_OPEN_CREATE)))
        return NULL;
    file_t *f = file_alloc();
    if (!f)
        return NULL;
    inode_t *ip = path_to_inode(path);
    if (!ip && (mode & FILE_OPEN_CREATE))
        ip = path_create_inode(path, INODE_TYPE_DATA, INODE_MAJOR_DEFAULT, INODE_MINOR_DEFAULT);
    if (!ip) {
        file_close(f);
        return NULL;
    }
    f->ip = ip;
    f->readable = (mode & FILE_OPEN_READ) != 0;
    f->writable = (mode & FILE_OPEN_WRITE) != 0;
    inode_lock(ip);
    uint16 type = ip->disk_info.type;
    bool allowed = type == INODE_TYPE_DATA ||
                   (type == INODE_TYPE_DIR && !f->writable) ||
                   (type == INODE_TYPE_DEVICE && device_open_check(ip->disk_info.major, mode));
    inode_unlock(ip);
    if (!allowed) {
        file_close(f);
        return NULL;
    }
    return f;
}

file_t *file_dup(file_t *f)
{
    spinlock_acquire(&lk_file_table);
    assert(f->ref > 0, "file_dup: closed");
    f->ref++;
    spinlock_release(&lk_file_table);
    return f;
}

void file_close(file_t *f)
{
    inode_t *ip = NULL;
    spinlock_acquire(&lk_file_table);
    assert(f->ref > 0, "file_close: closed");
    if (!--f->ref) {
        ip = f->ip;
        f->ip = NULL;
    }
    spinlock_release(&lk_file_table);
    if (ip)
        inode_put(ip);
}

uint32 file_read(file_t *f, uint32 len, uint64 dst, bool user)
{
    if (!f->readable || !len)
        return 0;
    inode_t *ip = f->ip;
    inode_lock(ip);
    uint32 n = 0;
    switch (ip->disk_info.type) {
    case INODE_TYPE_DATA:
        n = inode_read_data(ip, f->offset, len, (void *)dst, user);
        f->offset += n;
        break;
    case INODE_TYPE_DIR:
        n = dentry_transmit(ip, dst, len, user);
        if (n == (uint32)-1)
            n = 0;
        break;
    case INODE_TYPE_DEVICE: {
        uint16 major = ip->disk_info.major;
        inode_unlock(ip);
        return device_read_data(major, len, dst, user);
    }
    }
    inode_unlock(ip);
    return n;
}

uint32 file_write(file_t *f, uint32 len, uint64 src, bool user)
{
    if (!f->writable || !len)
        return 0;
    inode_t *ip = f->ip;
    inode_lock(ip);
    uint32 n = 0;
    switch (ip->disk_info.type) {
    case INODE_TYPE_DATA:
        n = inode_write_data(ip, f->offset, len, (void *)src, user);
        f->offset += n;
        break;
    case INODE_TYPE_DEVICE: {
        uint16 major = ip->disk_info.major;
        inode_unlock(ip);
        return device_write_data(major, len, src, user);
    }
    }
    inode_unlock(ip);
    return n;
}

uint32 file_lseek(file_t *f, uint32 offset, uint32 flag)
{
    inode_t *ip = f->ip;
    inode_lock(ip);
    if (ip->disk_info.type != INODE_TYPE_DATA || flag > FILE_LSEEK_SUB) {
        inode_unlock(ip);
        return -1;
    }
    uint32 size = ip->disk_info.size;
    if (flag == FILE_LSEEK_SET)
        f->offset = MIN(offset, size);
    else if (flag == FILE_LSEEK_ADD)
        f->offset += MIN(offset, size - f->offset);
    else
        f->offset -= MIN(offset, f->offset);
    uint32 pos = f->offset;
    inode_unlock(ip);
    return pos;
}

uint32 file_get_stat(file_t *f, uint64 dst)
{
    inode_t *ip = f->ip;
    inode_lock(ip);
    file_stat_t stat = {
        .type = ip->disk_info.type, .nlink = ip->disk_info.nlink,
        .size = ip->disk_info.size, .inode_num = ip->inode_num, .offset = f->offset
    };
    inode_unlock(ip);
    return uvm_copyout(myproc()->pgtbl, dst, (uint64)&stat, sizeof(stat));
}

#include "mod.h"
#include "../proc/mod.h"

static inode_t inode_cache[N_INODE];
static spinlock_t lk_inode_cache;
#define PTRS_PER_BLOCK (BLOCK_SIZE / sizeof(uint32))

void inode_init(void)
{
    spinlock_init(&lk_inode_cache, "inode cache");
    for (int i = 0; i < N_INODE; i++)
        sleeplock_init(&inode_cache[i].slk, "inode");
}

// 从叶子向上释放，索引块本身也占用数据区的位图。
static void __free_data_blocks(uint32 block, uint32 level)
{
    if (!block)
        return;
    if (level) {
        buffer_t *buf = buffer_get(block);
        uint32 *entries = (uint32 *)buf->data;
        for (uint32 i = 0; i < PTRS_PER_BLOCK; i++)
            if (entries[i])
                __free_data_blocks(entries[i], level - 1);
        buffer_put(buf);
    }
    bitmap_free_block(block);
}

static void free_data_blocks(uint32 *index)
{
    for (uint32 i = 0; i < INODE_INDEX_3; i++) {
        uint32 level = i < INODE_INDEX_1 ? 0 : (i < INODE_INDEX_2 ? 1 : 2);
        __free_data_blocks(index[i], level);
        index[i] = 0;
    }
}

// 沿索引树下行，子树分配成功后再写回父指针，避免留下半条索引链。
static uint32 walk_index(uint32 *slot, uint32 level, uint32 logical, bool alloc)
{
    uint32 block = *slot;
    if (!block) {
        if (!alloc)
            return BLOCK_NUM_UNUSED;
        block = bitmap_alloc_block();
        if (block == BLOCK_NUM_UNUSED)
            return block;
    }
    if (!level) {
        *slot = block;
        return block;
    }

    buffer_t *buf = buffer_get(block);
    if (!*slot)
        memset(buf->data, 0, BLOCK_SIZE);
    uint32 span = level == 2 ? PTRS_PER_BLOCK : 1;
    uint32 *child = &((uint32 *)buf->data)[logical / span];
    uint32 old = *child;
    uint32 leaf = walk_index(child, level - 1, logical % span, alloc);
    if (leaf != BLOCK_NUM_UNUSED) {
        if (old != *child)
            buffer_write(buf);
        *slot = block;
    }
    buffer_put(buf);
    if (!*slot)
        bitmap_free_block(block);
    return leaf;
}

static uint32 locate_or_add_block(uint32 *index, uint32 logical, bool alloc)
{
    if (logical < INODE_BLOCK_INDEX_1)
        return walk_index(&index[logical], 0, 0, alloc);
    if (logical < INODE_BLOCK_INDEX_2) {
        logical -= INODE_BLOCK_INDEX_1;
        return walk_index(&index[INODE_INDEX_1 + logical / PTRS_PER_BLOCK],
                          1, logical % PTRS_PER_BLOCK, alloc);
    }
    if (logical < INODE_BLOCK_INDEX_3)
        return walk_index(&index[INODE_INDEX_2], 2, logical - INODE_BLOCK_INDEX_2, alloc);
    return BLOCK_NUM_UNUSED;
}

void inode_rw(inode_t *ip, bool write)
{
    assert(sleeplock_holding(&ip->slk), "inode_rw: unlocked");
    buffer_t *buf = buffer_get(sb.inode_firstblock + ip->inode_num / INODE_PER_BLOCK);
    inode_disk_t *slot = &((inode_disk_t *)buf->data)[ip->inode_num % INODE_PER_BLOCK];
    if (write) {
        memmove(slot, &ip->disk_info, sizeof(*slot));
        buffer_write(buf);
    } else {
        memmove(&ip->disk_info, slot, sizeof(*slot));
    }
    ip->valid_info = true;
    buffer_put(buf);
}

inode_t *inode_get(uint32 ino)
{
    if (ino >= sb.total_inodes)
        return NULL;
    spinlock_acquire(&lk_inode_cache);
    inode_t *free_ip = NULL;
    for (inode_t *ip = inode_cache; ip < inode_cache + N_INODE; ip++) {
        if (ip->ref && ip->inode_num == ino) {
            ip->ref++;
            spinlock_release(&lk_inode_cache);
            return ip;
        }
        if (!ip->ref && !free_ip)
            free_ip = ip;
    }
    if (free_ip) {
        free_ip->inode_num = ino;
        free_ip->valid_info = false;
        free_ip->ref = 1;
    }
    spinlock_release(&lk_inode_cache);
    return free_ip;
}

inode_t *inode_create(uint16 type, uint16 major, uint16 minor)
{
    uint32 ino = bitmap_alloc_inode();
    if (ino == INVALID_INODE_NUM)
        return NULL;
    inode_t *ip = inode_get(ino);
    if (!ip) {
        bitmap_free_inode(ino);
        return NULL;
    }
    sleeplock_acquire(&ip->slk);
    ip->disk_info = (inode_disk_t){
        .type = type, .major = major, .minor = minor, .nlink = 1
    };
    inode_rw(ip, true);
    inode_unlock(ip);
    return ip;
}

inode_t *inode_dup(inode_t *ip)
{
    spinlock_acquire(&lk_inode_cache);
    assert(ip->ref > 0, "inode_dup: unreferenced");
    ip->ref++;
    spinlock_release(&lk_inode_cache);
    return ip;
}

void inode_lock(inode_t *ip)
{
    sleeplock_acquire(&ip->slk);
    if (!ip->valid_info)
        inode_rw(ip, false);
}

void inode_unlock(inode_t *ip)
{
    sleeplock_release(&ip->slk);
}

void inode_put(inode_t *ip)
{
    spinlock_acquire(&lk_inode_cache);
    assert(ip->ref > 0, "inode_put: unreferenced");
    if (ip->ref == 1 && ip->valid_info && !ip->disk_info.nlink) {
        // 最后一个引用保证此时没有其他持锁者。磁盘 I/O 前释放缓存锁。
        sleeplock_acquire(&ip->slk);
        spinlock_release(&lk_inode_cache);
        inode_delete(ip);
        inode_unlock(ip);
        spinlock_acquire(&lk_inode_cache);
    }
    ip->ref--;
    spinlock_release(&lk_inode_cache);
}

void inode_delete(inode_t *ip)
{
    assert(sleeplock_holding(&ip->slk), "inode_delete: unlocked");
    free_data_blocks(ip->disk_info.index);
    memset(&ip->disk_info, 0, sizeof(ip->disk_info));
    inode_rw(ip, true);
    ip->valid_info = false;
    bitmap_free_inode(ip->inode_num);
}

uint32 inode_read_data(inode_t *ip, uint32 offset, uint32 len, void *dst, bool user)
{
    assert(sleeplock_holding(&ip->slk), "inode_read: unlocked");
    if (offset >= ip->disk_info.size)
        return 0;
    len = MIN(len, ip->disk_info.size - offset);
    uint32 done = 0;
    while (done < len) {
        uint32 block = locate_or_add_block(ip->disk_info.index, offset / BLOCK_SIZE, false);
        if (block == BLOCK_NUM_UNUSED)
            break;
        buffer_t *buf = buffer_get(block);
        uint32 pos = offset % BLOCK_SIZE;
        uint32 n = MIN(len - done, BLOCK_SIZE - pos);
        uint64 out = (uint64)dst + done;
        if (user) {
            if (uvm_copyout(myproc()->pgtbl, out, (uint64)buf->data + pos, n) < 0) {
                buffer_put(buf);
                break;
            }
        } else {
            memmove((void *)out, buf->data + pos, n);
        }
        buffer_put(buf);
        offset += n;
        done += n;
    }
    return done;
}

uint32 inode_write_data(inode_t *ip, uint32 offset, uint32 len, void *src, bool user)
{
    assert(sleeplock_holding(&ip->slk), "inode_write: unlocked");
    if (offset > ip->disk_info.size || len > INODE_MAX_SIZE - offset)
        return 0;
    // 用户地址可能跨越无效页。先拷贝，确认成功后再扩展索引。
    void *scratch = user ? pmem_alloc(true) : NULL;
    if (user && !scratch)
        return 0;
    uint32 done = 0;
    while (done < len) {
        uint32 pos = offset % BLOCK_SIZE;
        uint32 n = MIN(len - done, BLOCK_SIZE - pos);
        uint64 in = (uint64)src + done;
        if (user && uvm_copyin(myproc()->pgtbl, (uint64)scratch, in, n) < 0)
            break;
        uint32 block = locate_or_add_block(ip->disk_info.index, offset / BLOCK_SIZE, true);
        if (block == BLOCK_NUM_UNUSED)
            break;
        buffer_t *buf = buffer_get(block);
        memmove(buf->data + pos, user ? scratch : (void *)in, n);
        buffer_write(buf);
        buffer_put(buf);
        offset += n;
        done += n;
    }
    if (scratch)
        pmem_free((uint64)scratch, true);
    if (offset > ip->disk_info.size) {
        ip->disk_info.size = offset;
        inode_rw(ip, true);
    }
    return done;
}

static char *inode_type_list[] = {"DATA", "DIR", "DEVICE"};

/* 输出inode信息(for debug) */
void inode_print(inode_t *ip, char* name)
{
	assert(sleeplock_holding(&ip->slk), "inode_print: slk");

	spinlock_acquire(&lk_inode_cache);

	printf("inode %s:\n", name);
	printf("ref = %d, inode_num = %d, valid_info = %d\n", ip->ref, ip->inode_num, ip->valid_info);
	printf("type = %s, major = %d, minor = %d, nlink = %d, size = %d\n", inode_type_list[ip->disk_info.type],
		ip->disk_info.major, ip->disk_info.minor, ip->disk_info.nlink, ip->disk_info.size);

	printf("index_list = [ ");
	for (int i = 0; i < INODE_INDEX_1; i++)
		printf("%d ", ip->disk_info.index[i]);
	printf("] [ ");
	for (int i = INODE_INDEX_1; i < INODE_INDEX_2; i++)
		printf("%d ", ip->disk_info.index[i]);
	printf("] [ ");
	for (int i = INODE_INDEX_2; i < INODE_INDEX_3; i++)
		printf("%d ", ip->disk_info.index[i]);
	printf("]\n\n");

	spinlock_release(&lk_inode_cache);
}

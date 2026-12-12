#include "mod.h"
#include "../proc/mod.h"

static buffer_node_t buf_cache[N_BUFFER];
static buffer_node_t buf_head_active, buf_head_inactive;
static spinlock_t lk_buf_cache;

/*
	将一个节点拿出来并插入
	1. 活跃链表的头部 buf_head_active->next
	2. 活跃链表的尾部 buf_head_active->prev
	3. 不活跃链表的头部 buf_head_inactive->next
	4. 不活跃链表的尾部 buf_head_inactive->prev
*/
static void insert_node(buffer_node_t *node, bool insert_active, bool insert_next)
{
	/* 如果有需要, 让node先离开当前位置 */
	if (node->next != NULL && node->prev != NULL) {
		node->next->prev = node->prev;
		node->prev->next = node->next;
	}

	/* 选择目标双向循环链表 */
	buffer_node_t *head = &buf_head_inactive;
	if (insert_active)
		head = &buf_head_active;

	/* 然后将node插入head->next or head->prev */
	if (insert_next) {
		node->next = head->next;
		node->next->prev = node;
		node->prev = head;
		head->next = node;
	} else {
		node->prev = head->prev;
		node->prev->next = node;
		node->next = head;
		head->prev = node;
	}
}

void buffer_init(void)
{
    spinlock_init(&lk_buf_cache, "buffer cache");
    buf_head_active.next = buf_head_active.prev = &buf_head_active;
    buf_head_inactive.next = buf_head_inactive.prev = &buf_head_inactive;
    for (uint32 i = 0; i < N_BUFFER; i++) {
        buffer_t *buf = &buf_cache[i].buf;
        buf->block_num = BLOCK_NUM_UNUSED;
        sleeplock_init(&buf->slk, "block");
        insert_node(&buf_cache[i], false, false);
    }
}

static void buffer_io(buffer_t *buf, bool write)
{
    assert(sleeplock_holding(&buf->slk), "unlocked buffer");
#ifdef VISIONFIVE2
    sdio_disk_rw(buf, write);
#else
    virtio_disk_rw(buf, write);
#endif
}

void buffer_write(buffer_t *buf)
{
    buffer_io(buf, true);
}

static buffer_node_t *find_block(buffer_node_t *head, uint32 block)
{
    for (buffer_node_t *n = head->next; n != head; n = n->next)
        if (n->buf.block_num == block)
            return n;
    return NULL;
}

buffer_t *buffer_get(uint32 block)
{
    spinlock_acquire(&lk_buf_cache);
    buffer_node_t *node = find_block(&buf_head_active, block);
    if (!node)
        node = find_block(&buf_head_inactive, block);
    bool hit = node != NULL;
    if (!hit) {
        node = buf_head_inactive.prev;
        if (node == &buf_head_inactive) {
            spinlock_release(&lk_buf_cache);
            return NULL;
        }
        node->buf.block_num = block;
        node->buf.valid = false;
    }
    buffer_t *buf = &node->buf;
    if (sleeplock_holding(&buf->slk)) {
        spinlock_release(&lk_buf_cache);
        return NULL;
    }
    buf->ref++;
    insert_node(node, true, hit);
    spinlock_release(&lk_buf_cache);

    // 首个拿到睡眠锁的进程负责装入数据，其他命中者等待装入完成。
    sleeplock_acquire(&buf->slk);
    if (!buf->valid) {
        if (!buf->data)
            buf->data = pmem_alloc(true);
        assert(buf->data != NULL, "buffer memory");
        buffer_io(buf, false);
        buf->valid = true;
    }
    return buf;
}

void buffer_put(buffer_t *buf)
{
    sleeplock_release(&buf->slk);
    spinlock_acquire(&lk_buf_cache);
    if (--buf->ref == 0)
        insert_node((buffer_node_t *)buf, false, true);
    spinlock_release(&lk_buf_cache);
}

uint32 buffer_freemem(uint32 count)
{
    uint32 freed = 0;
    spinlock_acquire(&lk_buf_cache);
    for (buffer_node_t *n = buf_head_inactive.prev;
         n != &buf_head_inactive && freed < count; n = n->prev) {
        buffer_t *buf = &n->buf;
        if (!buf->data)
            continue;
        pmem_free((uint64)buf->data, true);
        buf->data = NULL;
        buf->block_num = BLOCK_NUM_UNUSED;
        buf->valid = false;
        freed++;
    }
    spinlock_release(&lk_buf_cache);
    return freed;
}

// 仅接受当前进程通过 get_block 取得并仍持有的缓冲区。
buffer_t *buffer_owned(uint64 address)
{
    for (uint32 i = 0; i < N_BUFFER; i++) {
        buffer_t *buf = &buf_cache[i].buf;
        if (address == (uint64)buf && sleeplock_holding(&buf->slk))
            return buf;
    }
    return NULL;
}

void buffer_release_owned(void)
{
    for (uint32 i = 0; i < N_BUFFER; i++)
        if (sleeplock_holding(&buf_cache[i].buf.slk))
            buffer_put(&buf_cache[i].buf);
}

/* 输出buffer_cache的信息 (for test) */
void buffer_print_info()
{
	buffer_node_t *node;

	assert(N_BUFFER == N_BUFFER_TEST, "buffer_print_info: invalid N_BUFFER");

	spinlock_acquire(&lk_buf_cache);

	printf("buffer_cache information:\n");

	printf("1.active list:\n");
	for (node = buf_head_active.next; node != &buf_head_active; node = node->next) {
		printf("buffer %d(ref = %d): page(pa = %p) -> block[%d]\n",
			(int)(node - buf_cache), node->buf.ref, (uint64)node->buf.data, node->buf.block_num);
	}
	printf("over!\n");

	printf("2.inactive list:\n");
	for (node = buf_head_inactive.next; node != &buf_head_inactive; node = node->next) {
		printf("buffer %d(ref = %d): page(pa = %p) -> block[%d]\n",
			(int)(node - buf_cache), node->buf.ref, (uint64)node->buf.data, node->buf.block_num);
	}
	printf("over!\n");

	spinlock_release(&lk_buf_cache);
}

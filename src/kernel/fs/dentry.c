#include "mod.h"

static bool valid_name(const char *name)
{
    if (!*name)
        return false;
    for (uint32 i = 0; i < MAXLEN_FILENAME; i++) {
        if (name[i] == '/')
            return false;
        if (!name[i])
            return true;
    }
    return false;
}

static bool special_name(const char *name)
{
    return !strncmp(name, ".", 2) || !strncmp(name, "..", 3);
}

static buffer_t *dir_block(inode_t *ip)
{
    assert(sleeplock_holding(&ip->slk), "directory: unlocked");
    if (ip->disk_info.type != INODE_TYPE_DIR || !ip->disk_info.index[0])
        return NULL;
    return buffer_get(ip->disk_info.index[0]);
}

static dentry_t *find_entry(buffer_t *buf, const char *name)
{
    dentry_t *entries = (dentry_t *)buf->data;
    for (uint32 i = 0; i < DENTRY_PER_BLOCK; i++)
        if (!strncmp(entries[i].name, name, MAXLEN_FILENAME))
            return &entries[i];
    return NULL;
}

uint32 dentry_search(inode_t *ip, char *name)
{
    if (!valid_name(name))
        return INVALID_INODE_NUM;
    buffer_t *buf = dir_block(ip);
    if (!buf)
        return INVALID_INODE_NUM;
    dentry_t *de = find_entry(buf, name);
    uint32 ino = de ? de->inode_num : INVALID_INODE_NUM;
    buffer_put(buf);
    return ino;
}

uint32 dentry_create(inode_t *ip, uint32 ino, char *name)
{
    assert(sleeplock_holding(&ip->slk), "dentry_create: unlocked");
    if (ip->disk_info.type != INODE_TYPE_DIR || ino >= sb.total_inodes ||
        !valid_name(name) || ip->disk_info.size >= BLOCK_SIZE)
        return INVALID_INODE_NUM;
    buffer_t *buf = dir_block(ip);
    if (!ip->disk_info.index[0]) {
        uint32 block = bitmap_alloc_block();
        if (block == BLOCK_NUM_UNUSED)
            return INVALID_INODE_NUM;
        buf = buffer_get(block);
        ip->disk_info.index[0] = block;
        memset(buf->data, 0, BLOCK_SIZE);
    }
    dentry_t *slot = find_entry(buf, "");
    if (!slot || find_entry(buf, name)) {
        buffer_put(buf);
        return INVALID_INODE_NUM;
    }
    uint32 offset = (uint8 *)slot - buf->data;
    *slot = (dentry_t){ .inode_num = ino };
    memmove(slot->name, name, strlen(name) + 1);
    buffer_write(buf);
    buffer_put(buf);
    ip->disk_info.size += sizeof(*slot);
    inode_rw(ip, true);
    return offset;
}

uint32 dentry_delete(inode_t *ip, char *name)
{
    if (!valid_name(name) || special_name(name))
        return INVALID_INODE_NUM;
    buffer_t *buf = dir_block(ip);
    if (!buf)
        return INVALID_INODE_NUM;
    dentry_t *de = find_entry(buf, name);
    if (!de) {
        buffer_put(buf);
        return INVALID_INODE_NUM;
    }
    uint32 ino = de->inode_num;
    memset(de, 0, sizeof(*de));
    buffer_write(buf);
    buffer_put(buf);
    ip->disk_info.size -= sizeof(*de);
    inode_rw(ip, true);
    return ino;
}

/* 输出目录中所有有效目录项的信息 (for debug) */
void dentry_print(inode_t *ip)
{
	assert(sleeplock_holding(&ip->slk), "dentry_print: slk!");
	assert(ip->disk_info.type == INODE_TYPE_DIR, "dentry_print: not dir!");

	dentry_t *de;
	buffer_t *buf;

	if (ip->disk_info.index[0] == 0)
		panic("dentry_print: invalid index[0]!");

	printf("inode_num = %d, dentries:\n", ip->inode_num);

	buf = buffer_get(ip->disk_info.index[0]);
	for (de = (dentry_t*)(buf->data); de < (dentry_t*)(buf->data + BLOCK_SIZE); de++)
	{
		if (de->name[0] != 0) {
			printf("dentry: offset = %d, inode_num = %d, name = %s\n",
				(uint32)((uint8*)de - buf->data), de->inode_num, de->name);
		}
	}
	buffer_put(buf);

	printf("\n");
}

/*------------------从文件名到文件路径-----------------*/

/*
	Examples:
	get_element("a/bb/c", name) = "bb/c" + name = "a"
	get_element("///aa//bb", name) = "bb" + name = "aa"
	get_element("aaa", name) = "" + name = "aaa"
	get_element("", name) = NULL + name = ""
	get_element("//", name) = NULL + name = ""
*/
static char* get_element(char *path, char *name)
{
	/* 跳过前置的'/' */
    while (*path == '/')
		path++;

	/* 如果遇到末尾了则返回 */
    if (*path == 0) {
		name[0] = 0;
		return NULL;
	}

	/* 记录起点位置 */
    char *start = path;

	/* 推进path直到遇到'/'或者到达末尾 */
	while (*path != '/' && *path != 0)
        path++;

	/* 提取到的name的长度 */
    int len = path - start;
	if (len >= MAXLEN_FILENAME)
        return NULL;

	/* 设置name */
	memmove(name, start, len);
	name[len] = 0;

	/* 跳过后置的'/' */
    while (*path == '/') path++;

    return path;
}
/*
	根据文件路径(/A/B/C)查找对应inode(inode_B or inode_C)
	如果find_parent_inode == true, 返回父节点inode, name为下一级子节点的名字
	如果find_parent_inode == false, 返回子节点inode, name无意义
	如果失败返回NULL
*/
static inode_t *__path_to_inode(char *path, char *name, bool parent)
{
    if (!path || *path != '/')
        return NULL;
    inode_t *ip = inode_get(ROOT_INODE);
    while (*path == '/')
        path++;
    while (ip && *path) {
        path = get_element(path, name);
        if (!path)
            break;
        inode_lock(ip);
        if (ip->disk_info.type != INODE_TYPE_DIR) {
            inode_unlock(ip);
            break;
        }
        if (parent && !*path) {
            inode_unlock(ip);
            return ip;
        }
        // 在父目录仍上锁时取得子节点引用，再释放父目录，允许 . 和 .. 。
        uint32 ino = dentry_search(ip, name);
        inode_t *next = inode_get(ino);
        inode_unlock(ip);
        inode_put(ip);
        ip = next;
    }
    if (ip && path && !*path && !parent)
        return ip;
    if (ip)
        inode_put(ip);
    return NULL;
}

inode_t *path_to_inode(char *path)
{
    char name[MAXLEN_FILENAME];
    return __path_to_inode(path, name, false);
}

inode_t *path_to_parent_inode(char *path, char *name)
{
    return __path_to_inode(path, name, true);
}

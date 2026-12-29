#include "mod.h"
#include "../proc/mod.h"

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
static const char *get_element(const char *path, char *name)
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
    const char *start = path;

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
static inode_t *__path_to_inode(const char *path, char *name, bool parent)
{
    if (!path || !*path)
        return NULL;
    inode_t *ip = *path == '/' ? inode_get(ROOT_INODE) : inode_dup(myproc()->cwd);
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

inode_t *path_to_inode(const char *path)
{
    char name[MAXLEN_FILENAME];
    return __path_to_inode(path, name, false);
}

inode_t *path_to_parent_inode(const char *path, char *name)
{
    return __path_to_inode(path, name, true);
}

uint32 dentry_search_2(inode_t *ip, uint32 ino, char *name)
{
    buffer_t *buf = dir_block(ip);
    if (!buf)
        return -1;
    dentry_t *entries = (dentry_t *)buf->data;
    uint32 len = (uint32)-1;
    for (uint32 i = 0; i < DENTRY_PER_BLOCK; i++) {
        dentry_t *de = &entries[i];
        if (de->name[0] && de->inode_num == ino) {
            len = strlen(de->name);
            memmove(name, de->name, len + 1);
            break;
        }
    }
    buffer_put(buf);
    return len;
}

uint32 dentry_transmit(inode_t *ip, uint64 dst, uint32 len, bool user)
{
    buffer_t *buf = dir_block(ip);
    if (!buf)
        return -1;
    uint32 done = 0;
    dentry_t *entries = (dentry_t *)buf->data;
    for (uint32 i = 0; i < DENTRY_PER_BLOCK && len - done >= sizeof(dentry_t); i++) {
        dentry_t *de = &entries[i];
        if (!de->name[0])
            continue;
        if (user) {
            if (uvm_copyout(myproc()->pgtbl, dst + done, (uint64)de, sizeof(*de)) < 0) {
                done = (uint32)-1;
                break;
            }
        } else {
            memmove((void *)(dst + done), de, sizeof(*de));
        }
        done += sizeof(*de);
    }
    buffer_put(buf);
    return done;
}

// 每次只持有一层目录的锁，避免与删除时先父后子的加锁顺序相反。
uint32 inode_to_path(inode_t *ip, char *path, uint32 len)
{
    if (!ip || len < 2)
        return -1;
    uint32 pos = len - 1;
    path[pos] = 0;
    inode_t *cur = inode_dup(ip);
    if (cur->inode_num == ROOT_INODE)
        path[--pos] = '/';
    while (cur->inode_num != ROOT_INODE) {
        uint32 child = cur->inode_num;
        inode_lock(cur);
        inode_t *parent = inode_get(dentry_search(cur, ".."));
        inode_unlock(cur);
        inode_put(cur);
        if (!parent)
            return -1;
        char name[MAXLEN_FILENAME];
        inode_lock(parent);
        uint32 n = dentry_search_2(parent, child, name);
        inode_unlock(parent);
        if (n >= pos) {
            inode_put(parent);
            return -1;
        }
        pos -= n;
        memmove(path + pos, name, n);
        path[--pos] = '/';
        cur = parent;
    }
    inode_put(cur);
    return pos;
}

inode_t *path_create_inode(const char *path, uint16 type, uint16 major, uint16 minor)
{
    char name[MAXLEN_FILENAME];
    inode_t *dp = path_to_parent_inode(path, name);
    if (!dp)
        return NULL;
    inode_t *ip = NULL;
    inode_lock(dp);
    if (special_name(name) || !dp->disk_info.nlink ||
        dentry_search(dp, name) != INVALID_INODE_NUM)
        goto out;
    ip = inode_create(type, major, minor);
    if (!ip)
        goto out;
    inode_lock(ip);
    bool ok = true;
    if (type == INODE_TYPE_DIR)
        ok = dentry_create(ip, ip->inode_num, ".") != INVALID_INODE_NUM &&
             dentry_create(ip, dp->inode_num, "..") != INVALID_INODE_NUM;
    if (!ok || dentry_create(dp, ip->inode_num, name) == INVALID_INODE_NUM) {
        ip->disk_info.nlink = 0;
        inode_unlock(ip);
        inode_put(ip);
        ip = NULL;
    } else {
        // 子目录的 ".." 也持有父目录的一条链接。
        if (type == INODE_TYPE_DIR) {
            dp->disk_info.nlink++;
            inode_rw(dp, true);
        }
        inode_unlock(ip);
    }
out:
    inode_unlock(dp);
    inode_put(dp);
    return ip;
}

uint32 path_link(char *old_path, char *new_path)
{
    inode_t *ip = path_to_inode(old_path);
    if (!ip)
        return -1;
    inode_lock(ip);
    bool is_dir = ip->disk_info.type == INODE_TYPE_DIR;
    inode_unlock(ip);
    uint32 result = (uint32)-1;
    char name[MAXLEN_FILENAME];
    inode_t *dp = is_dir ? NULL : path_to_parent_inode(new_path, name);
    if (dp) {
        inode_lock(dp);
        inode_lock(ip);
        if (dp->disk_info.nlink && ip->disk_info.nlink > 0 &&
            ip->disk_info.nlink < 0x7fff && !special_name(name) &&
            dentry_create(dp, ip->inode_num, name) != INVALID_INODE_NUM) {
            ip->disk_info.nlink++;
            inode_rw(ip, true);
            result = 0;
        }
        inode_unlock(ip);
        inode_unlock(dp);
        inode_put(dp);
    }
    inode_put(ip);
    return result;
}

uint32 path_unlink(char *path)
{
    char name[MAXLEN_FILENAME];
    inode_t *dp = path_to_parent_inode(path, name);
    if (!dp)
        return -1;
    uint32 result = (uint32)-1;
    inode_lock(dp);
    inode_t *ip = special_name(name) ? NULL : inode_get(dentry_search(dp, name));
    if (ip) {
        inode_lock(ip);
        bool nonempty = ip->disk_info.type == INODE_TYPE_DIR &&
                        ip->disk_info.size > 2 * sizeof(dentry_t);
        if (!nonempty && ip->disk_info.nlink && dentry_delete(dp, name) == ip->inode_num) {
            if (ip->disk_info.type == INODE_TYPE_DIR) {
                dp->disk_info.nlink--;
                inode_rw(dp, true);
            }
            ip->disk_info.nlink--;
            inode_rw(ip, true);
            result = 0;
        }
        inode_unlock(ip);
    }
    inode_unlock(dp);
    inode_put(dp);
    if (ip)
        inode_put(ip);
    return result;
}

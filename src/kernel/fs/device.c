#include "mod.h"
#include "../proc/mod.h"

device_t device_table[N_DEVICE];

/* 标准输入设备 */
static uint32 device_stdin_read(uint32 len, uint64 dst, bool is_user_dst)
{
	return cons_read(len, dst, is_user_dst);
}

/* 标准输出设备 */
static uint32 device_stdout_write(uint32 len, uint64 src, bool is_user_src)
{
	return cons_write(len, src, is_user_src);
}

/* 标准错误输出设备 */
static uint32 device_stderr_write(uint32 len, uint64 src, bool is_user_src)
{
	printf("ERROR: ");
	return cons_write(len, src, is_user_src);
}

/* 无限0流 */
static uint32 device_zero_read(uint32 len, uint64 dst, bool is_user_dst)
{
	uint32 write_len = 0, cut_len = 0;

	uint64 src = (uint64)pmem_alloc(true);
	if (!src)
		return 0;
	proc_t *p = myproc();

	while (write_len < len)
	{
		cut_len = MIN(len - write_len, PGSIZE);

		if (is_user_dst) {
			if (uvm_copyout(p->pgtbl, dst, src, cut_len) < 0)
				break;
		} else
			memmove((void*)dst, (void*)src, cut_len);

		dst += cut_len;
		write_len += cut_len;
	}

	pmem_free(src, true);

	return write_len;
}

/* 空设备读取 */
static uint32 device_null_read(uint32 len, uint64 dst, bool is_user_dst)
{
	return 0;
}

/* 空设备写入 */
static uint32 device_null_write(uint32 len, uint64 src, bool is_user_src)
{
	return len;
}

/* 彩蛋: 笨蛋GPT */
static uint32 device_gpt0_write(uint32 len, uint64 src, bool is_user_src)
{
	char tmp[STR_MAXLEN + 1];
	proc_t *p = myproc();

	if (len > STR_MAXLEN)
		return 0;
	tmp[len] = '\0';

	if (is_user_src) {
		if (uvm_copyin(p->pgtbl, (uint64)tmp, src, len) < 0)
			return 0;
	} else
		memmove(tmp, (void*)src, len);

	if (strncmp(tmp, "Hello", len + 1) == 0) {
		printf("Hi, I am gpt0!\n");
	} else if (strncmp(tmp, "Guess who I am", len + 1) == 0) {
		printf("Your procid is %d and name is %s.\n", p->pid, p->name);
	} else if (strncmp(tmp, "How many free memory left", len + 1) == 0) {
		uint32 kernel_free_pages, user_free_pages;
		pmem_stat(&kernel_free_pages, &user_free_pages);
		printf("We have %d free pages in kernel space, %d free pages in user space!\n",
			kernel_free_pages, user_free_pages);
	} else if (strncmp(tmp, "Good job", len + 1) == 0) {
		printf("Thanks for your kind words!\n");
	} else {
		printf("Sorry, I can not understand it.\n");
	}

	return len;
}

/* 注册设备 */
static void device_register(uint32 index, char* name,
	uint32(*read)(uint32, uint64, bool),
	uint32(*write)(uint32, uint64, bool))
{
	memmove(device_table[index].name, name, strlen(name) + 1);
	device_table[index].read = read;
	device_table[index].write = write;
}


static void ensure_node(char *path, uint16 type, uint16 major)
{
    inode_t *ip = path_to_inode(path);
    if (!ip)
        ip = path_create_inode(path, type, major, INODE_MINOR_DEFAULT);
    assert(ip != NULL, "device_init: create");
    inode_lock(ip);
    assert(ip->disk_info.type == type && ip->disk_info.major == major, "device_init: type");
    inode_unlock(ip);
    inode_put(ip);
}

void device_init(void)
{
    device_register(INODE_MAJOR_STDIN, "/dev/stdin", device_stdin_read, NULL);
    device_register(INODE_MAJOR_STDOUT, "/dev/stdout", NULL, device_stdout_write);
    device_register(INODE_MAJOR_STDERR, "/dev/stderr", NULL, device_stderr_write);
    device_register(INODE_MAJOR_ZERO, "/dev/zero", device_zero_read, NULL);
    device_register(INODE_MAJOR_NULL, "/dev/null", device_null_read, device_null_write);
    device_register(INODE_MAJOR_GPT0, "/dev/gpt0", NULL, device_gpt0_write);

    ensure_node("/dev", INODE_TYPE_DIR, INODE_MAJOR_DEFAULT);
    for (uint16 i = 0; i < N_DEVICE; i++)
        if (device_table[i].name[0])
            ensure_node(device_table[i].name, INODE_TYPE_DEVICE, i);
}

bool device_open_check(uint16 major, uint32 mode)
{
    if (major >= N_DEVICE || !device_table[major].name[0])
        return false;
    device_t *d = &device_table[major];
    return (mode & (FILE_OPEN_READ | FILE_OPEN_WRITE)) &&
           (!(mode & FILE_OPEN_READ) || d->read) &&
           (!(mode & FILE_OPEN_WRITE) || d->write);
}

uint32 device_read_data(uint16 major, uint32 len, uint64 dst, bool user)
{
    if (!device_open_check(major, FILE_OPEN_READ))
        return 0;
    return device_table[major].read(len, dst, user);
}

uint32 device_write_data(uint16 major, uint32 len, uint64 src, bool user)
{
    if (!device_open_check(major, FILE_OPEN_WRITE))
        return 0;
    return device_table[major].write(len, src, user);
}

#pragma once

void syscall(void);

uint64 arg_raw(int n);
void arg_uint32(int n, uint32 *ip);
void arg_uint64(int n, uint64 *ip);
int arg_str(int n, char *buf, int maxlen);

typedef struct file file_t;
int arg_fd(int n, uint32 *pfd, file_t **pfile);

uint64 sys_brk(void);
uint64 sys_mmap(void);
uint64 sys_munmap(void);
uint64 sys_fork(void);
uint64 sys_wait(void);
uint64 sys_exit(void);
uint64 sys_sleep(void);
uint64 sys_getpid(void);
uint64 sys_exec(void);
uint64 sys_open(void);
uint64 sys_close(void);
uint64 sys_read(void);
uint64 sys_write(void);
uint64 sys_lseek(void);
uint64 sys_dup(void);
uint64 sys_fstat(void);
uint64 sys_get_dentries(void);
uint64 sys_mkdir(void);
uint64 sys_chdir(void);
uint64 sys_print_cwd(void);
uint64 sys_link(void);
uint64 sys_unlink(void);

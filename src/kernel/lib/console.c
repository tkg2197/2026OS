#include "mod.h"
#include "../proc/mod.h"

#define BACKSPACE 0x100
#define Ctrl(x) ((x)-'@')

static console_t cons;

void cons_init()
{
	spinlock_init(&cons.lk, "console");
	cons.read_idx = 0;
	cons.writ_idx = 0;
	cons.edit_idx = 0;
}

static void cons_putc(int c)
{
    if (c == BACKSPACE)
        console_write("\b \b", 3);
    else {
        char ch = c;
        console_write(&ch, 1);
    }
}

uint32 cons_write(uint32 len, uint64 src, bool user)
{
    char tmp[64];
    uint32 done = 0;
    while (done < len) {
        uint32 n = MIN(len - done, sizeof(tmp));
        if (user) {
            if (uvm_copyin(myproc()->pgtbl, (uint64)tmp, src + done, n) < 0)
                break;
        } else {
            memmove(tmp, (void *)(src + done), n);
        }
        console_write(tmp, n);
        done += n;
    }
    return done;
}

/* 数据读取: cons.buf -> dst */
uint32 cons_read(uint32 len, uint64 dst, bool is_user_dst)
{
	uint32 read_len = 0;
	proc_t *p = myproc();
	char c;

	spinlock_acquire(&cons.lk);
	while (read_len < len)
	{
		while (cons.read_idx == cons.writ_idx)
			proc_sleep(&cons.read_idx, &cons.lk);

		c = cons.buf[cons.read_idx % CONSOLE_INPUT_BUF];

		if (is_user_dst) {
			if (uvm_copyout(p->pgtbl, dst, (uint64)&c, 1) < 0)
				break;
		} else
			memmove((void*)dst, &c, 1);

		cons.read_idx++;
		dst++;
		read_len++;

		if (c == '\n')
			break;
	}
	spinlock_release(&cons.lk);

	return read_len;
}

/* 数据输入: UART -> cons.buf */
void cons_edit(int c)
{
	spinlock_acquire(&cons.lk);

	switch (c)
	{
	case Ctrl('U'): // 删除当前行
		while (cons.edit_idx != cons.writ_idx &&
			cons.buf[(cons.edit_idx - 1) % CONSOLE_INPUT_BUF] != '\n')
		{
			cons.edit_idx--;
			cons_putc(BACKSPACE);
		}
		break;

	case Ctrl('H'): // 处理Backspace
	case '\x7f':
		if (cons.edit_idx != cons.writ_idx) {
			cons.edit_idx--;
			cons_putc(BACKSPACE);
		}
		break;

	default:
		if (c != 0 && cons.edit_idx - cons.read_idx < CONSOLE_INPUT_BUF) {
			if (c == '\r')
				c = '\n';

			cons_putc(c);

			cons.buf[cons.edit_idx++ % CONSOLE_INPUT_BUF] = c;

			// 唤醒读者的情况: 读到行尾 / 缓冲区已满
			if (c == '\n' || cons.edit_idx == cons.read_idx + CONSOLE_INPUT_BUF) {
				cons.writ_idx = cons.edit_idx;
				proc_wakeup(&cons.read_idx);
			}
		}
		break;
	}

	spinlock_release(&cons.lk);
}

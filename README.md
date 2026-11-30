# OS2026 · Lab4：首个用户进程和用户态陷阱

本实验在 `lab3` 基础上加入用户进程和用户态切换框架。前序实验的基础代码、测试和截图继续保留。复现 Lab 1、Lab 2 时，请在各自分支运行对应脚本。

本分支已实现 Lab4 的首个用户进程、用户页表与用户态陷阱往返，函数契约见对应规格。

## Lab4 内容

| 文件 | 用途与当前状态 |
| --- | --- |
| `spec/patches/lab4.yaml` | 首进程、ecall 往返和异常处理的验收目标 |
| `src/kernel/proc/` | 进程结构、上下文切换、页表初始化与首进程创建 |
| `src/kernel/lib/cpu.c`、`type.h` | 当前 CPU 的进程指针和内核上下文 |
| `src/kernel/trap/trampoline.S` | 用户态与内核态之间的汇编切换框架 |
| `src/kernel/trap/trap_user.c` | 用户 trap 处理和返回用户态 |
| `src/user/`、`user.ld` | 用户程序、系统调用封装和用户链接脚本 |
| `Makefile`、`kernel.ld` | 用户程序嵌入内核以及 trampoline 段的构建支持 |

用户与内核地址空间参考图保存在本实验自己的目录中：

![Lab4 用户与内核地址空间](pictures/lab4/address-space.png)

## 构建与验收

```bash
git switch lab4
make clean
make build
make run
```

在 Lab3 所需工具之外，用户代码嵌入还需要 `xxd`。`src/user/initcode.h` 由构建生成，不提交到仓库。

默认启动后，首个用户进程通过两次系统调用输出两行 `proczero: hello world!`，随后在用户态循环。此时可继续输入字符验证 UART 回显，时钟中断继续运行。内核接口契约详见 [Lab4 验收规格](spec/patches/lab4.yaml)。

## 课程测试结果（2026-11-30）

在 `2d181a0` 上使用双核 QEMU 8.2.2 运行默认用户程序，两项测试均通过。[Lab 4 任务说明](https://gitee.com/christinaaa/ecnu-oslab-2026-task/tree/lab4/)

1. **系统调用。** 用户程序在 `0x1008` 和 `0x100c` 各执行一次 `ecall`。中断跟踪分别记录一次 `user_ecall`，串口恰好打印两行 `proczero: hello world!`。
2. **用户态时钟与串口中断。** 两次调用返回后，程序在 `0x1010` 自循环。在约 2.5 秒的采样中，QEMU 记录了 23 次时钟中断和 17 次外部中断，其被中断地址均为 `0x1010`。串口回显包含普通字符、退格和换行，收发字节见图。可用 `make run QEMU="qemu-system-riscv64 -d int -D /tmp/lab4-interrupts.log"` 复现跟踪，启动后在串口输入字符。

![两次系统调用、用户循环反汇编、中断计数和 UART 回显](pictures/lab4/2026-11-30/user-traps.png)

# OS2026 · Lab3：内核陷阱、时钟和外设中断

本实验在已完成的 `lab2` 基础上加入内核 trap、时钟和外设中断。前序实验的基础代码、测试和截图继续保留。复现 Lab 1、Lab 2 时，请在各自分支运行对应脚本。

本分支已实现 Lab3 的内核 trap、时钟和 UART 中断处理，验收要求见对应规格。

## Lab3 内容

| 文件 | 用途与当前状态 |
| --- | --- |
| `spec/patches/lab3.yaml` | 本实验目标和验收场景 |
| `spec/modules/trap.yaml` | 内核陷阱、时钟、PLIC 的目标契约 |
| `src/kernel/trap/trap.S` | 内核 trap 汇编入口 |
| `src/kernel/trap/trap_kernel.c` | 内核 trap、设备和时钟分派 |
| `src/kernel/trap/timer.c` | SBI 定时、共享时钟的创建、更新和读取 |
| `src/kernel/trap/plic.c` | PLIC 初始化、claim 和 complete |
| `src/kernel/arch/sbi.c` | SBI TIME 与 HSM 调用 |

## 构建与验收

```bash
git switch lab3
make clean
make build
make run
```

需要 RISC-V GCC/binutils、GNU make 和 `qemu-system-riscv64`。

运行后，终端显示双核启动信息和递增的 `ticks`，修改 `INTERVAL` 再构建即可比较滴答速度。直接输入字符、退格和回车可观察 UART 回显。

完成目标见 [Lab3 验收规格](spec/patches/lab3.yaml)：时钟 ticks 持续推进，修改 `INTERVAL` 后频率相应变化，UART 正常回显并处理退格与换行。

## 课程测试结果（2026-11-30）

在 `7192e78` 上使用双核 QEMU 8.2.2 对照课程的三个测试点运行。[Lab 3 任务说明](https://gitee.com/christinaaa/ecnu-oslab-2026-task/tree/lab3/)

| 测试 | 实测结果 |
| --- | --- |
| 时钟滴答 | 两个 hart 均完成启动。三档设置下，均连续收到 `ticks = 1` 至 `ticks = 10`。 |
| 调整时钟间隔 | 将 `src/kernel/trap/type.h` 中的 `INTERVAL` 分别设为 500000、1000000、2000000 并重新构建。相邻十次滴答的九个时间差中位数依次为 50.32、100.35、200.53 ms。 |
| UART 回显 | 输入 `abX〈退格〉cY〈DEL〉〈回车〉Z〈换行〉`，屏幕显示两行 `abc` 和 `Z`。两种退格均回显 `08 20 08`，两种换行均回显 `0d 0a`，随后滴答继续。 |

![双核启动、三档时钟间隔，以及 UART 输入与回显字节](pictures/lab3/2026-11-30/timer-uart.png)

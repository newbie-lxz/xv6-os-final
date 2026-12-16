# xv6 期末功能集成

以课程仓库的 util 提交 db9a9d8 为基线，在 final-integration 分支构建一个内核和一份文件系统镜像。小组使用的环境包括原生 Ubuntu 24.04（QEMU 8.2.2、RISC-V GCC 13）和 Ubuntu 26.04 WSL（QEMU 10.2.1、RISC-V GCC 15.2.0、binutils 2.46）。

## 构建和验收

在包含 Makefile 的项目根目录执行。默认启动四核 QEMU，使用多级反馈队列（MLFQ）并启用内核超级页。按 Ctrl+A，松开后按 X 退出 QEMU。

    make qemu
    make grade

`make qemu` 会将现有 fs.img 移至 fs.img.bk 并重建镜像。若要继续使用同一配置下的现有镜像，可执行 `make qemu-fs`。切换编译配置时可能重建镜像，重要数据请先另存。双重间接索引版本的文件系统魔数为 0x10203041，不能直接复用旧实验的磁盘镜像。

`make grade` 依次运行 smoke、paging、sched、locks、fs 和 regression。每组使用独立快照，若 /var/tmp 只读则使用临时磁盘副本。串口日志保存在 test-results/ 下，同名日志会覆盖。锁测试固定四核，大文件测试固定单核，其他组使用 CPUS 指定的核数。

### 分项验收

| 命令 | 检查内容 |
| --- | --- |
| `make grade TEST_GROUPS=smoke` | 用户命令、深层目录、系统调用、定时器和符号链接 |
| `make grade TEST_GROUPS=paging` | 页表地址、读写执行权限、访问位、共享 PID 和 COW |
| `make grade TEST_GROUPS=paging KERNEL_SUPERPAGES=0` | 关闭超级页后检查 2 MiB 映射数为零，此组不重复运行 COW |
| `make grade TEST_GROUPS=sched SCHED=mlfq` | 任务一的三级计时、周期提升、抢占和同级轮转 |
| `make grade TEST_GROUPS=sched SCHED=classes` | 任务三的实时优先级、同级轮转、公平调度和绑核唤醒 |
| `make grade TEST_GROUPS=locks` | 分配器、读写锁参与者不足时的退出和正常四核并发 |
| `make grade TEST_GROUPS="fs regression"` | 大文件读写、重建与截断，以及 usertests -q |

同一工作目录内请顺序切换配置，以免两个构建同时改写内核或磁盘镜像。手动演示任务三时，执行 `make qemu SCHED=classes`，进入 xv6 后运行 `schedclasstest`。重新执行 `make qemu` 可切回默认 MLFQ。

## 启动诊断

原版未指定编译目标指令集。本机工具链的默认目标带有 Zcb。在原内核最早的入口代码中，QEMU 记录到地址 0x80000010 处的 c.mul 触发非法指令，紧随其后的取指故障发生在地址 0x0。该异常早于串口初始化，所以没有内核启动输出。

编译和汇编显式使用 -march=rv64gc，并重新构建内核和用户程序后，现有 WSL 环境的三核和四核 QEMU 都进入 shell。改动与 MIT xv6 上游提交 e90b257 的方向一致。见 [上游修复](https://github.com/mit-pdos/xv6-riscv/commit/e90b2575ae6efd40927fedb2425a1fc54ffa23df)。

## 功能与关键接口

| 实验 | 实现 |
| --- | --- |
| Lab1–2 | copy、sleep、primes、sixfive、find 和 find -exec。ostest 检查定时、进程、管道阻塞与唤醒、目录与文件元数据。 |
| Lab3 | trace 和 sandbox 的约束在 fork 后继承，exec 后继续生效。sysinfo 汇报空闲内存与进程数。沙箱支持系统调用掩码与 open、exec 的指定路径例外。内存隔离的验收检查新页清零。 |
| Lab4 | pgpte 描述页表项，vmprint() 打印内核页表，kpgtbl(KPT_USER) 打印进程页表。kpgtbl(0/1) 保留原有的内核计数和打印功能。pgaccess 读取并清除访问位，ugetpid 读取用户只读的共享页。内核支持可配置的 2 MiB 映射。 |
| Lab5 | bttest 检查内核栈回溯。sigalarm / sigreturn 实现周期定时、保存完整用户现场和防止处理函数重入。 |
| Lab6 | fork 共享已有页并保留惰性分配空洞。写缺页和 copyout 按需拆分 COW，引用计数归零才归还物理页。 |
| Lab7 | 每核空闲页链表优先本地分配，本地链表为空时批量从其他核取得空闲页。读写锁写者优先，ticks 读取与更新分别使用读锁和写锁。 |
| Lab8 | 四核共享三级 FIFO 就绪队列。2/4/8 ticks 的本级预算用完时降级，每 64 ticks 提升优先级。mlfqtest 在各核运行并检查三级计时和提升次数。 |
| Lab9 | 双重间接块使单文件支持 65,803 个 1 KiB 块，删除或截断释放两级索引。symlink 和 ln -s 支持最终路径分量的符号链接、相对目标、循环限制和 O_NOFOLLOW。 |

Lab4 超级页的实现范围为内核直接映射。Lab8 使用共享三级队列，CPU 亲和性用于多核验收。任务一按默认 MLFQ 模式验收。任务三的调度类通过 SCHED=classes 单独启用。

## 测试说明

find 使用堆上的待遍历路径列表，处理完当前目录就关闭文件描述符。smoke 在 tryfind 下再创建 17 层目录，分别检查 find 和 find -exec。分页测试检查高地址 0x3FFFFFF000、跨字节访问掩码和掩码边界。

mlfqtest 将两个进程绑定在 CPU 0，检查 Q2 唤醒的 Q0 读者能否在一个 tick 内运行，以及同级竞争时 Q0、Q1 的 2、4 tick 预算。rwlktest --solo 只让一个参与者报名，约一秒后应返回并允许下一组四核测试继续。

游标式磁盘块搜索避免追加大文件时反复扫描已用块。bigfile 和 usertests 的 writebig 每次批量读写，仍逐块核对全部内容和 EOF。独立的 bigfile 也检查越界写入被拒绝并成功删除文件。

kalloctest 保留实际耗尽物理页的测试。并发耗尽场景为另一个工作进程的 COW 栈和页表分配保留少量页，使测试可以持续验证并发分配和回收。

## 2026-12-10 验收结果

| 测试 | QEMU 核数 | 结果 |
| --- | ---: | --- |
| make qemu | 4 | 进入 xv6 shell，三个次级 hart 均启动 |
| smoke | 4 | 用户命令、系统调用检查、回溯、alarmtest 0–3、并发符号链接及相对符号链接全部通过 |
| pgtbltest 与 cowtest | 4 | 95 个内核 2 MiB 映射，访问位和共享 PID 通过，COW 输出 ALL COW TESTS PASSED |
| pgtbltest，KERNEL_SUPERPAGES=0 | 4 | 0 个 2 MiB 映射，分页检查全部通过 |
| kalloctest 与 rwlktest | 4 | 分配器 4 项通过，常规并发用例记录 0 次失败争抢，读写锁 4/4 核通过 |
| mlfqtest | 4 | 每核均出现三级运行计时和两次优先级提升 |
| bigfile | 1 | 写入并逐块读回 65,803 块，文件大小上限、EOF 和删除通过 |
| usertests -q | 4 | ALL TESTS PASSED |
| mkfs 镜像检查 | 宿主 | 9,000 个不同数据块和两个位图扇区逐一通过 |

首次完整回归在 lazy_copy 暴露了堆缩减语义和 PID 共享页边界的兼容问题。保留原版 xv6 对缩减下溢的无操作语义，并把固定 ABI 页留在系统调用缓冲区范围之外后，针对性测试和完整回归均通过。

本节记录的是组员当时的 WSL 验收结果。

## 2026-12-16 原生 Ubuntu 验收记录

在 Ubuntu 24.04.3、QEMU 8.2.2、RISC-V GCC 13 环境下按组运行。默认内核使用 SCHED=mlfq 和 KERNEL_SUPERPAGES=1。

| 测试 | 本次观察 |
| --- | --- |
| 命令与系统调用 | 17 层子目录中的 find 和 find -exec 均找到目标。trace 记录了 fork 返回的子进程在 exec 后调用 open。沙箱叠加限制、alarmtest 0–3、符号链接测试通过。 |
| 分页与 COW | 用户态和内核态的跳板页虚拟地址一致。10 页访问掩码为 0x09、0x01，再读为零。开启与关闭超级页各有 95、0 个 2 MiB 映射。cowtest 通过。 |
| 锁与内存分配 | kalloctest 四项通过。rwlktest --solo 返回后，四核测试 4/4 通过。 |
| 调度 | 单核、四核 MLFQ 均观察到 Q0 唤醒延迟 1 tick、同级轮转延迟 2 ticks。切换到 classes 后 schedclasstest 通过。 |
| 文件系统 | 单核写满并读回 65,803 块，删除后重建、再次跨过二级索引边界并截断的检查通过。 |
| 用户程序回归 | 四核 usertests -q 输出 ALL TESTS PASSED。 |

页表映射数量和运行计时是本次实测值。以后增大内核、改变映射布局或更换宿主机时，应按映射权限和调度规则判断结果。

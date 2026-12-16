# xv6 期末功能集成

Ubuntu 26.04 WSL、QEMU 10.2.1、RISC-V GCC 15.2.0、binutils 2.46。以课程仓库的 util 提交 db9a9d8 为基线，在 final-integration 分支构建一个内核和一份文件系统镜像。

## 构建和验收

在 WSL 的集成工作区执行。

    cd /home/lxz/oslab-final/xv6-integrated
    make qemu
    make grade

make qemu 默认使用四核并构建新版文件系统镜像。make grade 通过 QEMU 串口检查验收输出，磁盘写入临时快照，日志目录为 test-results/。Ctrl-A 后按 X 可退出 QEMU。

    make qemu CPUS=1
    make qemu KERNEL_SUPERPAGES=0
    python3 tests/integration.py paging --superpages 0 --log test-results/paging-4k.log

内核超级页默认开启。CPUS 可配置，课程读写锁压力用例要求至少四核。新版镜像采用双重间接块布局，使用新的文件系统魔数。原课程镜像可以继续在原分支使用。

## 启动诊断

原版未指定编译目标指令集。本机工具链的默认目标带有 Zcb。在原内核最早的入口代码中，QEMU 记录到地址 0x80000010 处的 c.mul 触发非法指令，紧随其后的取指故障发生在地址 0x0。该异常早于串口初始化，所以没有内核启动输出。

编译和汇编显式使用 -march=rv64gc，并重新构建内核和用户程序后，现有 WSL 环境的三核和四核 QEMU 都进入 shell。改动与 MIT xv6 上游提交 e90b257 的方向一致。见 [上游修复](https://github.com/mit-pdos/xv6-riscv/commit/e90b2575ae6efd40927fedb2425a1fc54ffa23df)。

## 功能与关键接口

| 实验 | 实现 |
| --- | --- |
| Lab1–2 | copy、sleep、primes、sixfive、find 和 find -exec。ostest 检查定时、进程、管道阻塞与唤醒、目录与文件元数据。 |
| Lab3 | trace 和 sandbox 的约束在 fork 后继承，exec 后继续生效。sysinfo 汇报空闲内存与进程数。沙箱支持系统调用掩码与 open、exec 的指定路径例外。内存隔离的验收检查新页清零。 |
| Lab4 | pgpte 描述页表项，vmprint 和 kpgtbl 展示页表，pgaccess 读取并清除访问位，ugetpid 读取用户只读的共享页。内核支持可配置的 2 MiB 映射。 |
| Lab5 | bttest 检查内核栈回溯。sigalarm / sigreturn 实现周期定时、保存完整用户现场和防止处理函数重入。 |
| Lab6 | fork 共享已有页并保留惰性分配空洞。写缺页和 copyout 按需拆分 COW，引用计数归零才归还物理页。 |
| Lab7 | 每核空闲页链表优先本地分配，本地链表为空时批量从其他核取得空闲页。读写锁写者优先，ticks 读取与更新分别使用读锁和写锁。 |
| Lab8 | 四核共享三级 FIFO 就绪队列。2/4/8 ticks 的本级预算用完时降级，每 64 ticks 提升优先级。mlfqtest 在各核运行并检查三级计时和提升次数。 |
| Lab9 | 双重间接块使单文件支持 65,803 个 1 KiB 块，删除或截断释放两级索引。symlink 和 ln -s 支持最终路径分量的符号链接、相对目标、循环限制和 O_NOFOLLOW。 |

Lab4 超级页的实现范围为内核直接映射。Lab8 使用共享三级队列，CPU 亲和性用于多核验收。集成范围为期末 PPT 的任务 1。

## 测试说明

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

原 xv6-labs-2025 工作区仍位于 util 的 db9a9d8，已有 fs.img.bk 保留。原仓库已登记 final-integration 分支，集成工作区位于相邻的 xv6-integrated 目录。

## 任务二　Tulip 与 UDP

网络功能默认关闭，沿用 128 MiB 内存、原有调度器选择与集成测试。将本分支合入其他改动后，在独立副本中依次运行下列命令。切换配置会重建镜像，请保留需要的镜像数据。

    make test-net
    make SCHED=classes test-net
    make NET=0 SCHED=mlfq grade

前两条分别在默认 MLFQ 和调度类配置下启用网络。需要支持 tulip 的 qemu-system-riscv64 及 Python 3。tests/netcheck.py 在本机回环地址与 QEMU 交换以太网帧，来宾输出 nettest: PASS 表示完成。日志和抓包在 net-logs/时间戳/。主机的 --selftest 只验证编解码。交互演示可运行 make NET=1 qemu-fs，在 xv6 中输入 nettest once，通过 Makefile 中 FWDPORT1 对应的本机 UDP 端口发送报文。

驱动使用 PCI 00:01.0 和 IRQ 33。仅 0 号核处理设备中断。系统调用 29 至 32 分别为 bind、unbind、send、recv，保留 27 和 28，未调整调度调用编号。每端口按到达顺序保留最多 16 个包，队满丢新包。解绑、所有者退出或用户拷贝失败时回收相应缓存。内核只处理未分片的 IPv4/UDP 数据报。

自动测试覆盖 ARP、双端口 80 次编号回显、短缓冲、空包、队满丢弃、解绑唤醒、退出清理和空闲页检查。独立实验版的运行记录不能代替本仓库不同调度配置的验收。

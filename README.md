# xv6-riscv 期末实验 · 系统集成与安全增强

本仓库在任务一的集成系统上实现了课件任务五（报告第 2.3.4 节“任务四”）的安全增强。**体验安全功能请用 `make qemu SECURITY=1`**。直接运行 `make qemu` 启动默认版。

## 完整集成版

默认启用多级反馈队列和文件映射。网络、安全和调度类可在同一构建中启用。

    make SCHED=classes SECURITY=1 NET=1 CPUS=4 qemu-test

在 xv6 中分别运行 mmaptest、schedclasstest、ostest 和 audittest。需要主机配合的网络回显测试在退出 QEMU 后运行。以下命令在宿主机的仓库根目录执行。

    make SCHED=classes SECURITY=1 test-net
    make SCHED=classes SECURITY=1 NET=1 grade
    make grade

切换编译选项会重建相应镜像。需要保留的磁盘数据请先备份。

## 1. 启动与退出

在 Ubuntu 或 WSL 的 Linux 终端中进入包含 `Makefile` 的项目根目录。安全增强版已在 Ubuntu 24.04.3、QEMU 8.2.2 和 RISC-V GCC 13.3.0 上验证。Makefile 要求 QEMU 7.2 或更高版本。若缺少工具，可在 Ubuntu 中安装：

```bash
sudo apt update
sudo apt install build-essential git python3 perl bc qemu-system-misc gcc-riscv64-linux-gnu binutils-riscv64-linux-gnu
```

首次启动增强版，在宿主终端执行：

```bash
make qemu SECURITY=1
```

默认使用四核、MLFQ 调度和内核超级页。启动日志中应能看到以下关键行，多个 hart 的启动顺序可能不同。

```text
security: sandbox audit enabled, capacity 128
boot integrity: /init ok
boot integrity: /sh ok
boot integrity: passed 2
init: starting sh
$
```

出现 `$` 后进入 xv6 shell。**退出 QEMU 时按 Ctrl+A，松开后按 X。** 下次启动按需要选择命令。

| 宿主命令 | 作用 |
|---|---|
| `make qemu SECURITY=1` | 重建增强版镜像 `fs-sec.img` 并启动 |
| `make qemu-fs SECURITY=1` | 复用增强版镜像，适合重启后检查文件是否保留 |
| `make qemu` | 重建默认版镜像 `fs.img` 并启动 |
| `make qemu-fs` | 复用默认版镜像 |

**注意数据保留。** `make qemu` 会将所选配置的原镜像移至同名 `.bk` 后重建，下一次重建可能覆盖该备份。重要文件请另行备份。两版磁盘 inode 分别为 64 字节（默认）和 128 字节（增强），镜像不能互换。更新内核、用户程序或可信清单后应重新构建配套镜像。同一目录中请勿并行切换配置。

## 2. 实现了什么

任务一集成了用户命令、系统调用与跟踪、定时器、页表与写时复制、超级页、MLFQ 调度、并发锁、大文件和符号链接等实验。完整说明及分组测试见 [INTEGRATION.md](INTEGRATION.md)。

安全增强版在上述系统上新增以下功能。

| 模块 | 内核行为 | 用户入口与关键源码 |
|---|---|---|
| 可信执行 | 构建时生成 SHA-256 清单。启动前检查 init 和 sh，执行时复验这两项及 cat、ls。校验与程序段读取共用 inode 锁 | `verify` · [清单](conf/trusted.list) · [启动检查](kernel/boot_integrity.c) · [加载检查](kernel/exec.c) |
| 身份和文件权限 | 子进程继承 UID/GID，exec 保留身份。磁盘保存属主、属组及权限位。检查文件读写、执行和目录搜索权限 | `whoami`、`runas`、`chmod`、`chown`、`ls -l` · [权限判定](kernel/fs.c) |
| 进程授权 | 未受沙箱限制时，管理员可对其他身份的进程调用 kill，普通用户只允许同 UID。拒绝后目标继续运行 | `killauthtest` · [进程管理](kernel/proc.c) |
| 沙箱 | 在原有系统调用掩码上增加组合策略，限制只能叠加，跨 fork 和 exec 保留。管理员也受约束 | `srun` · [策略安装](kernel/sysproc.c) · [对象检查](kernel/sysfile.c) |
| 安全审计 | 区分沙箱、执行完整性、文件权限和进程权限拒绝。一次调用最多记一条，保留最近 128 条，并分别统计累计量和保留量 | `auditlog`、`secstat` · [事件发布](kernel/syscall.c) · [审计环](kernel/audit.c) |

沙箱预设中，`nofork` 禁止创建子进程，`readonly` 限制文件系统修改并检查已打开、继承或复制的描述符，同时允许终端和管道通信。`restricted` 组合前两项并禁止 kill。

## 3. 在 xv6 中手动验证

以下各组命令按顺序在**新启动的增强版 xv6** 中逐行输入，不需要输入提示符。已有同名文件时请换用空闲文件名，避免重定向覆盖数据。

### 3.1 可信清单与身份继承

```sh
verify /cat
verify /echo
whoami
runas 1001 100 whoami
whoami
```

预期 `/cat` 返回 `ok`，`/echo` 返回 `unlisted`。后者表示未列入清单，仍可按普通执行规则运行。三次身份输出依次为 `0:0`、`1001:100`、`0:0`。降权发生在子进程，原 shell 仍是管理员。

### 3.2 同一文件，不同身份

```sh
echo hello > sample
chown 1001 100 sample
chmod 640 sample
ls -l sample
runas 1001 100 cat sample
runas 1002 100 cat sample
runas 1003 200 cat sample
```

预期文件权限为 `-rw-r-----`，属主 1001、属组 100。属主和同组用户均能读出 `hello`，异组用户得到 `cat: cannot open sample`。这里的拒绝是预期结果。xv6 的 `chmod` 接受三位八进制参数，请输入 `640`。

### 3.3 只读沙箱与审计

```sh
srun readonly cat sample
srun readonly mkdir demo
auditlog
secstat
runas 1001 100 secstat
```

读取仍输出 `hello`，创建目录应显示 `mkdir: demo failed to create`。若从新启动的系统开始且只运行了上述命令，管理员应看到一条 `open` 的 `file-access` 拒绝和一条 `mkdir` 的 `sandbox` 拒绝。普通用户查询统计应收到 `administrator required` 提示。重复操作会增加拒绝计数。

### 3.4 进程授权与重启持久化

```sh
killauthtest
auditlog
secstat
```

该专项只使用自己创建的临时进程。预期出现 `ALL KILL AUTH TESTS PASSED`。跨 UID 拒绝后目标按测试约定退出 42，证明它仍能继续运行。查看新增的 kill 记录，普通跨 UID 拒绝标为 `process-access`，受 restricted 限制的管理员调用标为 `sandbox`。

退出 QEMU，回到宿主终端运行 `make qemu-fs SECURITY=1`。再次进入 xv6 后执行：

```sh
ls -l sample
cat sample
secstat
```

文件内容和归属应保留。审计环位于内存中，重启后计数清零。

## 4. 在宿主机自动验证

退出 QEMU 后，在 Git 工作树根目录选择以下命令。使用 Python 3.10 或更高版本。脚本复制当前构建源码到临时目录，包括本地未提交的修改。日志按运行批次写入 `test-results/`，具体位置由终端打印。

| 目的 | 宿主命令 | 检查内容 |
|---|---|---|
| 快速检查 | `python3 -B tests/security/run.py` | 审计、文件访问、执行完整性、进程授权和沙箱，共 5 项 |
| 完整回归 | `python3 -B tests/security/run.py --full` | 11 项安全专项、两种配置的 smoke 和完整 usertests、元数据及大文件，共 16 项。通过后自动复测性能 |
| 单独测量性能 | `python3 -B tests/security/benchmark.py` | 单核交替运行两种配置，各预热一次、测量七轮，比较启动、执行、读取和拒绝操作的耗时 |

回归结果见日志目录中的 `summary.log` 和 `results.json`。完整回归的性能数据保存在同一目录的 `benchmark/` 下。完整 usertests 中的 `diskfull` 会写满虚拟磁盘，可能长时间没有新输出。请在测试期间保持构建输入不变。

也可直接运行 `make grade-access`、`make grade-killauth`、`make grade-sandbox`、`make grade-audit` 或 `make grade-exec-integrity`。这些 Make 目标在当前工作树构建，可能重建镜像，请先备份重要数据。

## 5. 验证范围

可信执行依赖可信的构建环境、内核和内置清单，只覆盖指定文件。UID/GID 用于模拟身份，未提供登录认证。一般文件权限变化不会撤销已打开描述符的授权，只读沙箱另行检查实际写入。审计只覆盖已接入的拒绝路径。安全回归不含独立的分页、调度和锁测试组，参见 [系统集成说明](INTEGRATION.md)。原版 xv6 说明及致谢见 [README](README)。

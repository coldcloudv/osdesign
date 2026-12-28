# 第 27 题 · 请求分页系统

当前分支为 Windows 命令行增强版。原版 master 保留。推荐用 MinGW-w64，在 code 目录下打开 PowerShell，执行以下命令。

```powershell
.\build.cmd
chcp 65001
.\build\paging.exe
```

构建脚本自动运行测试。当前中文目录首选相对路径脚本。原版入口是 build/vm.exe，原版 OSVM1 只读展示和增强版 PVM2 续跑互不兼容。

## 目录与阅读顺序

| 文件 | 负责内容 |
|---|---|
| engine/vm.hpp | 配置、页表项、PCB、页框、I/O 请求、TLB 和统计 |
| engine/vm.cpp | 创建、分配、调度、缺页、置换、重试、回收 |
| engine/snapshot.cpp | PVM2 事件记录、现场映像、校验重建 |
| cli.cpp | 交互、算例、CSV 和访存结果 |
| tests/check.cpp | 回归测试、固定随机种子的多进程测试 |
| build.cmd、CMakeLists.txt | 构建入口 |
| core.c、core.h、demo.cpp、storage.cpp、storage.hpp | 队友原版，独立编译成 vm |
| build/ | 本地生成物，不纳入 Git |

## 第 7、8 项联合演示

在 paging.exe 内逐行输入。SAVE 会覆盖同名文件，使用新文件名。

```text
C 144 W 5 77 R 16 R 32 R 48 R 64 R 80 R 96 R 112 R 128 R 5
S 4
SAVE paused.pvm
E
```

重新启动后输入以下命令。

```text
LOAD paused.pvm
P
RUN
COMPARE compare.csv
BELADY belady.csv
E
```

T4 正等待第 1 页，T6 可以完成调入。第一次写入时地址 5 对应 F0 内偏移 5。FIFO 下第 9 个页面淘汰页 0 并写回，最后重新调入 F1，物理地址 21，读到 77。页框号 -1 表示未驻留。切换进程用 PID 区分 TLB 项。P 查询当前状态，S 单时钟，S 10 连走十步，SLOT 0 查看已分配交换槽的字节。RUN 最多推进一百万时钟，E 退出前请主动保存。

## 参数与边界

NEW FIFO 16 8 32 2 2 4 0 依次指定算法、页大小、帧数、交换槽、时间片、延迟、TLB 项数、越界模式。NEW 成功后清空原现场。算法可选 FIFO、LRU、Clock、Clock+、OPT。页大小 16/32/64/128，帧数 1–16，槽数 1–128，时间片 1–100，延迟 1–10，TLB 0–16。越界模式 0 创建时拒绝，1 运行时终止越界进程。每页预留交换槽，物理页按需分配。每个时钟至多完成一次调入并尝试一条指令，重试不重复计数。调入后锁定到重试完成。脏页被淘汰时写回，进程结束直接回收。

COMPARE 在独立实例中把本轮全部脚本放到 T0 对比，要求能同时装入。OPT 仅用于单进程。BELADY 固定经典序列。导出路径可省略。PVM2 使用事件重放后逐字段核对现场，保存上限 32 MiB、一百万个事件。只加载自己的可信快照，恢复耗时随历史增长。临时磁盘文件在退出时关闭。

## Git 协作

在 code 内执行 git log --oneline --graph --all 查看历史，git show 提交号 查看一步。使用 git diff master...HEAD 看最终净变更。界面实验已通过后续提交撤销，历史保留。


# 写入性能基线与瓶颈定位

## 结论状态

已完成固定提交的受限写入基线与瓶颈定位。正式运行在 systemd cgroup v1 下施加 4 CPU 和 512 MiB 总内存硬限制，完整矩阵 180/180 轮、三轮 10M 点持续写入以及数据校验全部通过；无失败批次、OOM 或内存回收压力。另在相同硬限制下运行了一轮 profiling-enabled 10M 诊断，用于阶段耗时与后台维护归因，该轮不混入无插桩基线统计。

基线提交为 `ca20d35a498590baf50e33defcab78199e94c461`，Git tree 为 `eb6b25bdb0dfaca611087cb98b97b4522290a299`。本次只增加默认关闭的写入观测和 benchmark 输出，不改写入确认、WAL 持久化或后台维护策略。

## 固定环境与测量边界

| 项目 | 固定值或观察值 |
|---|---|
| 主机 | Intel Xeon Platinum 8375C，4 核 8 线程；Linux 5.15.0-1120-aws x86_64 |
| 编译 | GNU C++ 9.3.0，CMake 3.16.3，Release |
| CPU | 正式基线由 systemd cgroup 施加 400% CPU quota；诊断 CPU 栈样本使用 4 核亲和性 |
| 数据库内存预算 | 384 MiB |
| cgroup 总内存／CPU | 正式基线 512 MiB／400% 硬限制已生效，宿主机为 cgroup v1 |
| 磁盘 | 146 GiB 总量；正式运行前 28.55 GiB 可用，最低 28.24 GiB，高于 12 GiB 停止线 |
| 计时边界 | `write_seconds` 和批次延迟来自进程内 C++ benchmark；另行采样进程 RSS、CPU ticks、I/O 与文件系统空间 |

用户授权后，非交互式 sudo 与 systemd transient unit 创建成功；运行器在每轮实际读取并验证 cgroup 限额，同时采样 cgroup 总内存（含文件缓存）、进程 RSS、磁盘和 I/O。受限完整结果、环境快照和启动配置见 [正式基线 summary](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-hard-limits/summary.json:1)、[环境指纹](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-hard-limits/environment.json:1) 和 [启动参数](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-hard-limits/launch.json:1)。

## 写入矩阵基线

每个场景写入 10,000 点，旧版来自干净 `ca20d35` 构建；新版为同一提交上加入观测代码、运行时观测关闭的构建。每项三轮，写入后核验全部点。下表列中位数，详细三轮数据见对应 JSON 和 latency CSV。

| API／批大小 | 序列／写者／Group Commit | 原提交吞吐（点/秒） | 观测关闭吞吐（点/秒） | P95（原提交→观测关闭，μs） | 开启观测吞吐变化中位数 |
|---|---:|---:|---:|---:|---:|
| `put`／1 | 100／1／开 | 369 | 369（-0.1%） | 2,819 → 2,834 | -0.02% |
| `write_batch`／1 | 100／4／开 | 874 | 873（-0.2%） | 5,755 → 5,720 | -0.51% |
| `write_batch`／16 | 100／1／开 | 5,673 | 5,688（+0.3%） | 2,985 → 2,979 | -0.05% |
| `write_batch`／16 | 1,000／8／开 | 23,911 | 24,341（+1.8%） | 6,231 → 6,171 | -0.95% |
| `write_batch`／256 | 1,000／4／开 | 153,436 | 152,412（-0.7%） | 6,861 → 6,887 | -0.12% |
| `write_batch`／256 | 1,000／4／关 | 79,937 | 80,153（+0.3%） | 12,691 → 12,836 | +0.13% |
| `write_batch`／2,048 | 1,000／8／开 | 916,967 | 879,914（-4.0%） | 10,620 → 11,066 | +2.03% |

上表是有无观测对照的七项代表场景。两版顺序运行且不受 cgroup 限制；最大批次的约 4% 差异需要在受控环境中重测，不能据此判断代码退化。短场景的进程采样间隔为 250 ms，部分运行短于采样间隔，因此不使用这些场景的 RSS 峰值作比较。

Group Commit 的影响较清楚：在 1,000 序列、4 写者、批大小 256 下，开启时吞吐约 152k 点/秒、20 次 WAL 同步；关闭时约 80k 点/秒、40 次同步。也就是批量同步把同步次数约减半，吞吐接近翻倍。单点 `put` 的 10,000 个事务产生 10,000 次 WAL 同步，吞吐只有约 369 点/秒。

## 原提交完整写入矩阵

随后以完全未修改的 `ca20d35` 二进制跑完 `write-profiling-config.json` 中 formal 写入矩阵：60 种配置、每种三轮，共 180 轮；覆盖 `put` 和 `write_batch`、批大小 1／16／256／2,048、1／4／8 写者、100／1,000 请求序列及 Group Commit 开／关。每轮写入约 10,000 点；100 序列配 8 写者时为均衡分片扩到 104 序列并写入 10,088 点。180 轮均通过点数核验，失败批次为 0。完整逐轮值和派生统计保存在 [aggregate.csv](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/matrix-complete-exact-baseline/aggregate.csv:1) 与 [aggregate.json](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/matrix-complete-exact-baseline/aggregate.json:1)。

完整矩阵再次确认 Group Commit 的收益主要发生在多写者场景：按匹配配置配对后，4 写者吞吐中位提升 2.22 倍（范围 1.73–2.42），P95 延迟约降低 1.96 倍；8 写者吞吐中位提升 4.42 倍（范围 2.61–4.66），P95 约降低 3.82 倍。单写者开启或关闭 Group Commit 的吞吐差异中位约 1%。几个具体配置如下：

| 序列／批大小／写者 | Group Commit 开：吞吐／P95 | 关闭：吞吐／P95 | 吞吐提升 |
|---|---:|---:|---:|
| 100／1／4（`write_batch`） | 875 点/秒／5.74 ms | 364 点/秒／11.24 ms | 2.41 倍 |
| 100／1／8（`write_batch`） | 1,684 点/秒／5.86 ms | 361 点/秒／22.50 ms | 4.66 倍 |
| 1,000／16／8 | 24,000 点/秒／6.16 ms | 5,514 点/秒／23.55 ms | 4.35 倍 |
| 1,000／256／4 | 154,275 点/秒／6.97 ms | 80,342 点/秒／12.65 ms | 1.92 倍 |
| 1,000／2,048／8 | 909,359 点/秒／10.77 ms | 348,338 点/秒／28.08 ms | 2.61 倍 |

这 180 轮没有受限 cgroup，仍属于诊断数据。原始三轮的进程资源采样间隔为 250 ms，其中 72 轮只有一个进程样本。随后对 60 种配置各补跑一次 GNU `time` wait4 资源采样，取得可靠的进程 CPU 时间和峰值 RSS；该补采轮单独保存，没有混入三轮性能中位数。进程峰值 RSS 中位数为 5.14 MiB，范围 4.61–6.27 MiB。`ru_oublock` 记录写出块操作数，不是字节；最终数据库字节数单独记录。10M 持续写入的 0.5 秒采样则用于观察持续资源占用和维护积压。所有这些进程级数据都不包含文件缓存，cgroup 总内存峰值仍不可得。

## 4 CPU／512 MiB 硬限制下的正式基线

固定旧版二进制 SHA-256 为 `b21b2116c644e4bb7f97fa472e35218201d405896f08c487597dba8b53df1c2b`，来源提交为 `ca20d35a498590baf50e33defcab78199e94c461`。完整矩阵覆盖 60 种配置、每种三轮，共 180 轮；并运行三轮 10M 点持续写入，总计 183/183 case 通过，所有轮次均核验成功点数且失败批次为 0。

运行器实测 cgroup CPU quota 为 4.0 核、memory limit 为 536,870,912 字节。完整运行期间 cgroup 总内存峰值 328,560,640 字节（313.2 MiB），进程 RSS 峰值 76.5 MiB；`memory.failcnt=0`、OOM 事件为 0、内存回收压力为 0。最低磁盘余量 28.24 GiB，未接近 12 GiB 停止线。

受限矩阵的 Group Commit 收益与此前四核亲和性诊断结果相近：1 写者中位约 1.00 倍，4 写者 2.18 倍，8 写者 4.18 倍；对应 4／8 写者 P95 延迟分别约降低 1.95／3.80 倍。每个写者档位有 10 组成对场景。与此前无 cgroup 的同提交矩阵逐配置比较，60 组吞吐比值中位为 0.997，范围 0.938–1.027；此前结果仅作环境一致性参考，因为 CPU 调度位置和宿主机负载不构成严格交错 A/B。

| 受限代表配置 | Group Commit 开：吞吐／P95 | 关闭：吞吐／P95 | 吞吐提升 |
|---|---:|---:|---:|
| 1,000 序列／256 点批／4 写者 | 约 153k 点/秒／7.07 ms | 约 80k 点/秒／12.78 ms | 1.91 倍 |
| 1,000 序列／2,048 点批／8 写者 | 约 889k 点/秒／11.0 ms | 约 329k 点/秒／29.8 ms | 2.70 倍 |

正式数据按配置聚合及成对对比见 [hard-limits-aggregate.json](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-hard-limits/hard-limits-aggregate.json:1)、[场景矩阵 CSV](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-hard-limits/hard-limits-matrix.csv:1)、[逐轮原始报告](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-hard-limits/report.json:1)、[资源采样 CSV](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-hard-limits/resources.csv:1)。

## 10M 点持续写入

配置为 10,000 序列、每序列 1,000 个时间戳、4 写者、批大小 4,096、Group Commit 开启；每 131,072 点 checkpoint 一次，buffer 上限 262,144 点，结束时执行最终持久化。原提交与观测关闭／开启各三轮；六轮都核验 10,000,000 点且失败批次为 0。

| 版本 | 吞吐中位数（范围，点/秒） | 批延迟 P50／P95／P99（μs） | 持久化导入时间中位数 | WAL sync 累计时间 | RSS 峰值中位数（最大） |
|---|---:|---:|---:|---:|---:|
| 原提交，观测代码不存在 | 617,641（602,852–621,167） | 9,438／15,922／86,161 | 16.470 秒 | 2.610 秒 | 56.1 MiB（60.7） |
| 观测关闭 | 610,921（602,791–616,076） | 9,647／16,922／85,416 | 16.427 秒 | 2.818 秒 | 57.4 MiB（58.1） |
| 观测开启 | 615,797（612,852–628,780） | 9,637／16,648／84,729 | 16.376 秒 | 2.816 秒 | 61.0 MiB（63.3） |

原提交与观测关闭的吞吐中位数相差约 1.1%，三轮范围明显重叠。观测开启／关闭的吞吐差约 +0.8%，没有观察到显著吞吐开销；观测开启的 RSS 高约 3.6 MiB。开启和关闭两组都使用同一个 500 ms 数据库 metrics 采样器，因此这组数据适合估计新增阶段观测的开销。所有 RSS 都是进程 RSS，不是 cgroup 总内存测量。

正式硬限制下的三轮未插桩 10M 结果：吞吐中位数 580,790 点/秒（573,079–597,713），导入时间中位数 17.263 秒；批延迟 P50/P95/P99 为 10.594/16.631/97.693 ms；每轮约 1,212 次 WAL sync，WAL sync 累计时间中位数 3.707 秒。三轮都写入并核验 10,000,000 点，失败批次为 0。该数据作为正式性能基线，不与单轮 profiling-enabled 数字混算。

观测关闭的持续写入期间完成约 101 次 flush、40 次 compaction，记录约 49 次写入背压；观测开启组分别约 104、39、55 次。开启组待整理字节峰值为 231–238 MiB，冻结代最多 2 个、buffer 最多 262,144 点；每轮结束待整理字节都回到 0。该 10M 负载内没有看到后台积压持续单向增长，但样本只有约 16 秒有效导入时间，不能由此推断数小时长稳行为。

## 阶段指标与热点

写入观测开关默认为关闭。开启后分别统计请求准备、排队及锁等待、校验分组、内存准备、WAL 编码／写入／同步、内存安装、发布和背压等待，并附计数、累计／最大耗时和直方图。持续写入三轮的阶段累计耗时中位数如下：

| 阶段 | 累计耗时中位数 |
|---|---:|
| WAL 同步 | 2.816 秒 |
| 背压等待 | 2.659 秒 |
| 请求准备 | 0.976 秒 |
| 内存安装 | 1.166 秒 |
| 内存准备 | 0.660 秒 |
| WAL 编码 | 0.581 秒 |
| WAL 写入 | 0.141 秒 |
| 校验与分组 | 0.340 秒 |
| 状态锁、WAL 锁、提交后锁等待合计 | 低于 0.1 秒量级 |

这些阶段值不是互斥的墙钟分解。请求排队是所有写者累计，多个写者等待会互相重叠；背压等待属于校验阶段等待的一部分；后台 flush／compaction 与前台写入并行。因此不能把各阶段累计值直接相加后与导入墙钟时间比较。单点写入的证据更直接：10,000 点有约 26.97 秒处于 WAL 同步，写入总时间约 27.08 秒，队列及锁耗时接近零。

CPU 采样对 10M 写入取到 1,212 个 `cpu-clock:u` 样本，丢失 0 个。热点主要落在后台维护路径：

- `SegmentWriter::flush_block` 占样本 32.26%，调用栈约 23.02% 属于 compaction、9.24% 属于 checkpoint／flush。
- `Segment::read_block` 占 11.96%，来自 compaction 读取。
- 128 位整数除法 `__divmodti4` 占 13.04%，主要关联窗口 ID 计算；`window_id` 符号另占 5.61%。
- flush 合并堆操作约 8%；`write` 和 `pread64` 系统调用分别约 2.15% 和 1.32%。

另对 1,000,000 点、4 写者、批大小 256 的 Group Commit 开／关分别采集了 99 Hz CPU 栈，得到 60／55 个样本，丢失 0 个。两种配置的样本都集中在后台 checkpoint／compaction，反复出现 `SegmentWriter::flush_block`、`window_id` 和归并堆；吞吐为 150,757／81,893 点/秒，P95 为 6.82／12.84 ms。这与完整矩阵结论一致。单点 `put` 的 CPU 栈只有 4 个样本，批大小 1 的 4 写者 Group Commit 开启时没有用户态 CPU 样本，不能据此作热点归因；阶段计时仍显示其主要等待发生在 WAL 同步。

`perf stat` 单轮看到约 1.45 个 CPU 平均忙碌核（限定亲和性为 4 核），没有显示 CPU 被打满。`perf report` 能解析主要符号和调用路径，但 addr2line 报 DWARF `.debug_info` 大于文件的警告，需把细分栈比例视为采样定位线索，而不是精确 CPU accounting。

另在 4 CPU／512 MiB cgroup 下，以 profiling-enabled 构建单独运行一轮 10M 点诊断。该轮吞吐 605,769 点/秒、导入 16.593 秒，峰值 cgroup 内存 293.9 MiB、RSS 70.8 MiB；10M 点全部核验成功。阶段累计耗时为：WAL sync 3.070 秒、请求准备 0.950 秒、提交后排队 9.662 秒、内存准备 0.613 秒、内存安装 1.013 秒、校验与分组 0.329 秒、WAL 编码 0.582 秒、WAL 写入 0.145 秒、背压等待 4.100 秒；状态锁等待 14 ms、队列锁等待 2 ms，其他锁等待也很小。请求排队和背压是跨请求累计且存在重叠的阶段值，不可直接相加为墙钟时间。由于 profiling 只运行一轮，且插桩构建与正式未插桩构建不同，不据此判断插桩的性能开销。

该诊断期间完成 104 次 flush 和 38 次 compaction；flush 写出约 339 MB，compaction 读取约 602 MB、写出约 633 MB，发生 86 次背压事件，运行结束待整理积压为 0。阶段和维护原始数据见 [受限 profiling summary](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-profile-cgroup/summary.json:1) 与 [阶段资源采样](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-profile-cgroup/resources.csv:1)。

系统调用直接跟踪未获内核许可：strace 的 `PTRACE_TRACEME` 返回 `Operation not permitted`，`perf trace` 无权读取 `raw_syscalls` tracepoint。错误已保存；因此本报告用 WAL 同步次数／耗时、写入阶段计时和 `perf` CPU 栈作为替代证据，没有声称得到了逐系统调用统计。

## 瓶颈判断

1. **单点／小批量写入首先受 WAL 同步限制，置信度高。** 同步时间几乎覆盖整个 `put` 请求。增加单点插入的数据结构优化无法明显突破这个同步下限。
2. **Group Commit 是已有的关键吞吐杠杆，置信度高。** 4 写者批量写中，关闭 Group Commit 后吞吐近乎减半且 WAL 同步次数翻倍。
3. **持续负载中提交排队和后台背压比锁竞争更突出。** 4 写者持续写入的排队阶段累计约 8.4–11.4 秒，但它跨请求重叠；锁等待低于 0.1 秒量级。背压等待约 2.3–3.0 秒，和 231–238 MiB 的待整理峰值相符。尚未把单条 P99 延迟与阶段样本关联，因此不能将尾延迟归因给某一个阶段。
4. **内存安装不是当前主导项。** 10M 运行中内存准备和安装合计约 1.8 秒；对小批量写入则占比更低。优先级低于 WAL 同步、队列和后台维护。
5. **大批量场景的 CPU 热点在 flush／compaction 序列化和块读取。** 当前 CPU 使用未饱和，优化这类热点可能释放维护能力、减少背压，但还需在持续更久的负载中验证。

本轮没有实施写入性能优化。以上数据建议作为优化前基准；后续先针对 Group Commit／同步组大小、后台整理积压和窗口 ID 的热路径各做独立改动，每次沿用相同矩阵对比，并观察 30 分钟负载下 backlog 是否稳定。

## 验证与复现资料

构建并运行了写入阶段测试及相关并发／WAL／恢复测试：`tsdb_write_profile_test`、`tsdb_group_test`、`tsdb_group_fault_test`、`tsdb_wal_fault_test`、`tsdb_wal_rotate_test`、`tsdb_commit_visibility_test`，共 6/6 通过。`benchmarks/native/run.py` 和本地诊断脚本均通过 Python 编译检查，`git diff --check` 通过。

测试输出已保存：[related-tests.log](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/related-tests.log:1)

- 精确旧提交短矩阵：[matrix-pre-instrumentation/summary.json](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/matrix-pre-instrumentation/summary.json:1)
- 精确旧提交完整矩阵：[summary.json](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/matrix-complete-exact-baseline/summary.json:1)、[aggregate.csv](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/matrix-complete-exact-baseline/aggregate.csv:1)
- 完整矩阵资源补采：[summary.json](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/matrix-resource-supplement/summary.json:1)、[aggregate.csv](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/matrix-resource-supplement/aggregate.csv:1)
- 观测关闭／开启短矩阵：[matrix/summary.json](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/matrix/summary.json:1)
- 观测关闭／开启 10M 负载及采样流：[continuous-controlled/summary.json](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/continuous-controlled/summary.json:1)
- 未修改 `ca20d35` 的 10M 负载：[continuous-pre-instrumentation/summary.json](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/continuous-pre-instrumentation/summary.json:1)
- perf 调用栈：[write-10m-report.txt](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/profiling/write-10m-report.txt:1)；CPU 计数器：[write-10m-perf-stat.txt](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/profiling/write-10m-perf-stat.txt:1)
- 4 写者 Group Commit CPU 栈：[four-writer-group-profiles.json](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/profiling/four-writer-group-profiles.json:1)；[系统调用追踪权限证据](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/profiling/syscall-tracing-status.json:1)
- 环境和构建指纹：[environment.json](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/environment.json:1)
- 诊断运行脚本：[完整矩阵运行器](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/scripts/run_complete_exact_baseline_matrix.py:1)、[矩阵汇总器](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/scripts/summarize_complete_matrix.py:1)、[资源补采器](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/scripts/run_resource_supplement.py:1)、[资源汇总器](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/scripts/summarize_resource_supplement.py:1)、[CPU profiler 运行器](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/scripts/run_write_cpu_profiles.py:1)、[持续写入运行器](/home/ubuntu/LevelDBProject2/results/native-bench/write-profile-smoke/scripts/run_exact_baseline_continuous.py:1)
- 未受限正式启动失败记录：[20261120-write-baseline](/home/ubuntu/LevelDBProject2/results/native-bench/20261120-write-baseline/summary.json:1)

正式受限运行配置、启动参数、环境快照和原始结果均保存在 [20261121-write-hard-limits](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-hard-limits/summary.json:1)。profiling-enabled 受限诊断单独保存在 [20261121-write-profile-cgroup](/home/ubuntu/LevelDBProject2/results/native-bench/20261121-write-profile-cgroup/summary.json:1)。此前无 cgroup 的完整矩阵和 10M 样本继续保留为诊断对照，不再作为硬限制正式验收结果。

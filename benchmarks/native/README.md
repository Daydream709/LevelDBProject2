# C++ 时序数据库专项基准

`run.py` 用公开 `tsdb::DB` API 执行固定种子负载，所有数据放在本次 run 独属的 `scratch/` 中。输出保留源码版本／树哈希、benchmark 驱动和配置指纹、构建参数、硬件信息、原始样本、错误日志及正确性证据。

## 运行档位

```bash
python3 benchmarks/native/run.py --check-protection
python3 benchmarks/native/run.py quick
python3 benchmarks/native/run.py formal
python3 benchmarks/native/run.py formal --write-only \
  --config results/native-bench/write-profiling-config.json
python3 benchmarks/native/run.py long --dataset results/longlong-dataset
python3 benchmarks/native/run.py soak
```

- `quick`：小数据验证写入、Scan、五种聚合、flush／compaction、过期、4 写 16 查、恢复和故障测试。
- `formal`：代表性矩阵，每个配置重复三轮；包含 4 写 16 查混合负载。
- `formal --write-only`：只运行配置中的写入矩阵和可选的持续导入场景，适合写入基线迭代。
- `long`：复用 `longlong` 的预生成数据和初始导入流程，从 `initial.bin` 顺序读取前 2 亿点，执行导入和最终 checkpoint；每轮创建新库，不运行混合负载。
- `longlong`：TSBS cpu-only 三阶段实验。默认生成 1,000 主机、每主机 10 个指标、每序列 200,000 个点，先导入 14 亿点，再以 2 小时为目标追加 6 亿点，最后查询 100 个序列。每次创建新库并保留结果。
- `soak`：可选 6 小时长稳配置。长稳正式运行单独启动，不作为短时联调的替代。

默认配置在 `config.json`。报告记录整轮和每个 case 的参数摘要；scan 按序列数、跨度、数据起点／末端位置和首次／预热访问分类。每个位置都固定同一查询范围重复执行，预热样本不会切换到未读取过的时间块。aggregate 按操作、序列数、窗口和访问轮次分类。文件系统缓存不可被可靠清理或验证，因此首次访问标为 `first_access_not_verified_as_cold`，不称为冷缓存。混合负载把写和读统计拆成各自延迟、吞吐及错误样本。原始 latency 文件保留完整观测，分位数使用 nearest-rank。

`longlong` 先一次性生成可复用的本地数据集，测试每次只读取已生成文件：

```bash
cmake -S . -B build
cmake --build build --target tsdb_tsbs_adapter tsdb_longlong_generate -j4
python3 benchmarks/tsbs/generate_longlong_dataset.py results/longlong-dataset
python3 benchmarks/native/run.py long --dataset results/longlong-dataset --sync false --restricted-helper
python3 benchmarks/native/run.py longlong --dataset results/longlong-dataset --query-set 1 --until query
```

数据是 TSBS cpu-only 限幅正态随机游走的浮点变体，保留 double 状态，并非 TSBS 原始整数输出。文件采用小端 24 字节点格式；清单保存生成器指纹、参数、数据和三份查询集的哈希。生成器默认需要约 48 GB 数据空间及 12 GiB 余量，生成后逐点检查序列、时间和值。正式测试启动前再次检查哈希和逐点结构。`--query-set 1|2|3` 选择固定查询集；`--until import|running|query` 指定结束阶段。每轮从空库开始并保留数据库，输入文件不会删除。需要可用的 systemd cgroup 和无交互授权，沿用 4 CPU、512 MiB 限制；运行前按预估数据库大小（默认 100 GiB，可用 `--estimated-db-bytes` 修改）和 12 GiB 停止阈值检查空间，运行中持续监测。

`long` 直接从同一文件读取前 2 亿条记录，无需复制或重新生成；正式运行前沿用完整数据集校验。输入数据集至少需要 2 亿个初始点，且每次保留数据库、原始样本和汇总。它与 `longlong --until import` 使用相同的线程、批量、同步选项及资源保护；默认 `--sync false`，可显式指定 `--sync true`。旧版 1,000 万点导入加 30 分钟混合测试不再由 `long` 入口执行。

写入默认不等待 WAL 同步，可通过 `--sync true` 开启同步；数据库时间窗口为一小时（时间戳单位为纳秒）。写入吞吐包含读取和解码输入、重试 checkpoint；阶段结束 checkpoint 单独计时。每秒统计按成功批次的完成时间归桶，最高单秒吞吐不是可持续吞吐。限速阶段若超时仍写完 6 亿点并标记目标未达成。查询样本包含扫描和结果指纹计算，首次访问不保证冷缓存。

同步写入默认使用最多 500 微秒的组提交收集窗口；可用 `--group-commit-wait-us 1000` 调整为 1000 微秒，或设为 0 使用自适应策略。结果记录 WAL 同步次数、同步事务数和累计耗时，应同时比较写入延迟和吞吐。

默认启动入口以 root 执行 `systemd-run`，或以普通用户执行 `sudo -n systemd-run`。若本机只授权无参数调用固定的 `tsdb-cgroup-run` 辅助工具，可给 longlong 加 `--restricted-helper`；它通过受限启动器运行普通用户进程，不需要扩大 sudo 权限。该辅助工具固定为 4 CPU、512 MiB，且同一时间只能运行一个受限任务。

`longlong` 在 cgroup v1 上保留原始峰值并标记峰值超限量，但不单凭峰值超限终止：Linux 5.15 的 page counter 文档和实现说明并发计数及水位存在竞态。采样到当前用量超过上限、出现 OOM 或无法读取内存统计时仍会停止，内核硬限制不变；结果不应据此宣称瞬时用量从未超过上限。其他档位沿用原有保护策略。

写入矩阵由 `write_matrix.<profile>` 控制；`single_point_apis` 只应用于批大小 1，其余批大小统一调用 `write_batch`。设置配置根字段 `write_profiling: true` 会开启数据库阶段指标；默认关闭。启用后每个写入 case 输出请求准备、队列锁／排队、状态锁、校验分组、内存准备、WAL 编码／写入／同步、内存安装、提交发布和背压等待的计数、累计／最大耗时与微秒直方图。队列等待是请求级；其余阶段以提交组或锁请求为单位。请求准备包含队列接纳工作，校验阶段包含预算检查和可能的等待，背压阶段是校验阶段等待的子集；这些计时会有意重叠，不能直接相加。持续写入 case 另保存 500 ms 间隔的维护积压和 WAL 指标流。profile 结果只用于诊断；先以关闭 profiling 的版本记录正式吞吐和延迟，再用同一场景交错运行开启版本，量化观测开销。

## 执行保护

运行器要求 4 CPU 配额、512 MiB cgroup 总内存硬限制（含文件缓存），数据库估算预算为 384 MiB。限制无法生效、观测到用量越过硬上限、发生 OOM、内存采样不可用、开始可用空间少于 20 GiB，或运行中低于 12 GiB 时，轮次失败并留下日志。cgroup v1 `memory.failcnt` 和 v2 `memory.events:max` 单独记录为限额回收压力：它们表示内核曾为满足硬上限执行回收，不等同于超限或 OOM，不会单独中止运行。10 GiB 空间作为停止后的安全余量。成功时只清理由本次运行创建且具有归属标记的 scratch 数据。

默认结果目录是 `results/native-bench/<run-id>/`。基线源码必须是独立的旧提交工作树，不能从当前源码目录切换宏模拟；两边安装相同驱动、配置、编译器和 Release 构建参数。示例中旧源码目录由操作者提供，旧结果完成后复制到当前 workspace 再比较：

```bash
cd /path/to/old-commit-source
python3 benchmarks/native/run.py quick --comparison-only \
  --build-dir /tmp/tsdb-old-build \
  --output results/native-bench/old-quick

cp -a results/native-bench/old-quick /path/to/current-source/results/native-bench/
cd /path/to/current-source
python3 benchmarks/native/run.py quick --comparison-only \
  --build-dir /tmp/tsdb-new-build \
  --output results/native-bench/new-quick

python3 benchmarks/native/compare.py \
  results/native-bench/old-quick results/native-bench/new-quick \
  --output results/native-bench/quick-comparison.md
```

`--comparison-only` 只跳过当前后端专有的维护积压与故障套件；两版本执行相同的共有写入、查询、checkpoint／维护、过期和恢复 workload。旧版 checkpoint 会执行旧 API 的整库 checkpoint；新版将 flush 和显式 compaction 分开计时。比较报告必须解释这项接口差异，不能把两者当成完全相同的内部操作。

比较器会校验 run 成功状态、配置 hash、参数 hash、硬件／系统、cgroup 限制、编译器、构建参数和 benchmark 驱动指纹。配置不匹配的 case 标为不可比较，不计算性能变化。比较基准固定为旧提交 `689b68b4589e50235e45d117a6bf739fc5db296`；源码树 hash 用于识别修改状态，不要求新旧源码相同。

## 输出文件

- `summary.json`：case 状态、参数、统计结果、有效 cgroup 限制和资源峰值。
- `report.json`：按精确场景参数归组的重复轮统计和差异。
- `environment.json`、`build-environment.json`、`launch.json`、`build.log`：源码、构建、机器和启动证据。
- `resources.csv`：周期采样的 RSS、cgroup 内存、CPU、I/O 和磁盘空间。
- `raw/`、`cases/`：逐操作样本、资源／engine 指标流、标准输出、错误日志和验证证据。

该套件测量进程内 C++ 调用。旧版与新版的 API 一致，但 checkpoint 含义已变化；它不代表远程数据库客户端／网络协议开销。设备缓存状态若无法验证，会如实标记而不推断冷缓存。性能报告按场景分别给出吞吐、p50/p95/p99、失败数、资源峰值和重复轮差异，不预设后端必须全面提升。

高水位索引可用独立进程测试写入和恢复：

```bash
cmake --build build --target tsdb_watermark_scale_bench
build/tsdb_watermark_scale_bench load /tmp/tsdb-watermark-example 100000 1048576
build/tsdb_watermark_scale_bench reopen /tmp/tsdb-watermark-example 100000 1048576
```

`load` 要求目标路径不存在；`reopen` 测量打开时的 RSS 峰值、引擎记账和 1000 次分散序列写入延迟。文件系统页缓存状态没有清理或验证，不能把这些写入当成冷磁盘读取。程序保留数据库目录，方便检查结果。

原生 `tsdb_native_suite_bench load` 支持环境变量 `TSDB_BENCH_SYNC=1` 使用同步写入；缺省为异步。输出的 `sync` 字段记录写入模式，比较吞吐时须分别说明持久化语义。

`tsdb_compression_shapes_bench` 以固定种子分别生成等间隔常数值和不规则间隔随机位模式两种数据，每种 32 条序列、每条 4096 点。它分别计时写入、四次 checkpoint、实际 compaction 和全量 scan，检查每个点，并输出 segment 大小和 compaction I/O。运行时指定不存在的数据库路径和 `regular` 或 `random`，在相同 cgroup 限制下对两版本重复运行；运行结束后数据库目录会保留，以便核对文件大小。

`long` 默认将数据库放在 `/mnt/nvme0n1p1/tyj/<运行编号>`，日志和样本仍保存在仓库的输出目录；可通过 `--db-root` 指定其他已存在的数据库父目录。数据库目录不能预先存在。预检默认为数据库预留 20 GiB，加上 12 GiB 停止阈值；可用 `--estimated-db-bytes` 调整预估。运行中同时监控日志与数据库所在文件系统，任一低于停止阈值即终止。`resources.csv` 的磁盘字段对应当时剩余空间较少的路径，路径记录在 `disk_path` 列。

`--reuse-install-workers true|false` 控制安装线程复用（默认 true）。线程池 `install_pool_wait` 覆盖提交线程参与自身 shard 安装及等待其他工作线程完成的墙钟时间；它包含实际工作，不能与 shard 累计耗时相加。

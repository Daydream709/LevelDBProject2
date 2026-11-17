# Project2 时序数据库（开发中）

这是一个仍在开发中的 C++17 单机时序数据库。本文记录的性能和长稳结果均来自重组前的不同源码版本，不代表重组后构建的实测结果；各次实验的原始源码哈希保留在对应记录中。重组前最后一个 `src/db.cpp` 的 SHA-256 为
`0fbb0b3a97e9102cf109ecd55c78b188d9f5c8ae64d270101490a04e363f4888`。每流磁盘预读默认值为 64 条。新增的
WAL 错误和 checkpoint 暂停钩子仅编入 `TSDB_FAULT_INJECTION` 测试构建，正常构建不含这些行为。

## 源码与构建

公开接口在 `include/tsdb/db.hpp`。`src/db.cpp` 管理数据库生命周期，`src/recovery.cpp` 负责打开与恢复，`src/wal.cpp` 处理写入及组提交，`src/checkpoint.cpp` 处理检查点，`src/segment.cpp` 管理段与 manifest，`src/query.cpp` 实现扫描与聚合，`src/io.cpp` 负责文件 I/O 和故障钩子；私有头文件保存编码、预算和共享状态。

使用 `cmake -S . -B build && cmake --build build` 构建，使用 `(cd build && ctest --output-on-failure)` 运行 CTest。CMake 分别构建普通库和带故障注入的测试库。直接编译脚本位于 `scripts/`。

## 重组前的实验记录

生产构建路径已通过基础、查询预算、查询模式、慢查询、模型检查、ASan/UBSan 与 TSan 检查；当时的源码完成 100M 点同步导入、最终维护和恢复核验总计 792.2 秒，24 MB WAL 回放用时 0.467 秒。4/8/16 读者探测、两轮 10 分钟宽跨度混合负载和七轮一小时 4 写 16 查混合负载均完成强杀重开与完整数据核验。早先两轮采用 32 条预读；当时 64 条预读源码完成两轮查询 94% 时间跨度和三轮完整 `[1,10000)` 范围。wide-range 两轮的 1,000 序列 Scan/COUNT p99 为 17.536/18.048 与 17.536/18.304 秒；full-range 三轮范围为 18.8–20.4/19.3–21.1 秒，恢复就绪约 10–13 ms。

按用户指示，将用户报告的 3,000 IOPS EBS 作为 SSD 等效环境继续推进；设备实际仍为 Amazon EBS NVMe/ext4，AWS 侧 IOPS/延迟遥测未采集。两轮匹配的 10 ms WAL 同步延迟注入对照显示，写入吞吐中位数从 6,816 降至 1,846 点/秒，写入 p99 中位数从 30.3 升至 99.0 ms；这是软件延迟注入，不是 EBS 降速测试，详见 [results/SLOW_IO.md](results/SLOW_IO.md)。[维护积压报告](results/MAINTENANCE_BACKLOG.md)现包含 32,768 点小数据控制和三轮 100M 规模、4 写 16 查的 240 秒 mixed run：两轮用 131,072/262,144 点 threshold/cap，一轮用 65,536/131,072 点；checkpoint 分别暂停 185.5/130.9/85.2 秒，恢复后核验 100,369,024/100,460,224/100,409,280 点。[混合负载 WAL EIO 探针](results/MIXED_IO_FAILURE.md)新增了两轮 100M 基线上的 4 写 16 查试验：故障后持续观察 60 秒，重开后均核验原有一亿点。这些仍是软件注入，不能代表物理 EBS 降速或设备 I/O 故障。

新增的[全范围查询混合负载报告](results/FULL_RANGE_MIXED.md)记录了两轮 120 秒、4 写 16 查的补充探针；其中一轮注入 checkpoint 暂停并触发写入背压。当前 64 条预读源码已完成两轮 60 分钟、94% 时间跨度试验和三轮完整 `[1,10000)` 跨度试验。三轮中有两轮的 1,000 序列 Scan/COUNT p99 接近 18.8/19.3–19.6 秒，另有一轮约 20.4/21.1 秒；这些重复结果已记录，仍需针对长跨度查询继续调优。

[读前块大小对照](results/READ_AHEAD.md)测试了每流 32/64/128 条记录；64 条在全范围混合负载下将 1,000 序列 Scan/COUNT p99 小幅降低，进程 HWM 仍低于 120 MiB，因此当时的源码已采用 64 条。128 条没有继续提速，且进程 HWM 约 345 MiB。

当时的源码已补做三轮同步写入矩阵：1/4 写者、每批 1/16/64/256/1000 点、单事务同步与组提交；单点另对比 `DB::put` 和 `write_batch`，72 项均完成重开及逐点验证。四写者下组提交平均每次 WAL 同步提交两笔事务，吞吐提升约 1.6–2.0 倍；单写者未形成多事务组。详见[批大小矩阵报告](results/group-batch-matrix-current-source-2026-11-17/README.md)和[组提交汇总](results/GROUP.md)。分片数方面，已有 100K 点、10K 序列的三轮八查询组对照，每组每轮 400 个样本；现在又在 100M 基线上对 16/64/256 分片各做三轮 180 秒全范围 4 写 16 查对照，9 次均完成重开与全量值验证。256 分片写吞吐中位数最高（111.4 tx/s，64 分片为 102.9），但查询尾延迟接近且 1,000 序列组每轮只有 40 个样本，暂不改 64 分片默认。详见[100K 分片数对照](results/shard-count-matrix-cohorts-current-source-2026-11-17/README.md)和[100M 分片数对照](results/shard-count-matrix-100m-fullrange-180s-2026-11-17/README.md)；替代值的 60 分钟验证仍未完成。另有 4 热点序列/10,000 均匀序列写分布和 leveled/full-rewrite 检查点策略的三轮对照，见[写入分布](results/DISTRIBUTION.md)与[检查点策略](results/LEVELS.md)。

以上是工程证据，不是课程验收结果；长合并仍可能造成较大写放大。逐项状态和限制见 [results/ACCEPTANCE.md](results/ACCEPTANCE.md)；最新[当时的源码 100M 导入](results/guarded-scale-100m-current-source-2026-11-17/README.md)、[32 条预读的一小时试验 1](results/guarded-scan-per-stream-block-100m-60m-r16-2026-11-16/README.md)、[32 条预读的一小时试验 2](results/guarded-scan-per-stream-block-100m-60m-r16-repeat2-2026-11-16/README.md)、[当时的源码一小时宽跨度试验 1](results/guarded-soak-100m-wide-range-aggregate-60m-r16-2026-11-17/README.md)、[宽跨度试验 2](results/guarded-soak-100m-wide-range-aggregate-60m-r16-repeat2-2026-11-17/README.md)、[当时的源码一小时完整跨度试验 1](results/guarded-soak-100m-fullrange-aggregate-60m-r16-2026-11-17/README.md)、[完整跨度试验 2](results/guarded-soak-100m-fullrange-aggregate-60m-r16-repeat2-2026-11-17/README.md)、[完整跨度试验 3](results/guarded-soak-100m-fullrange-aggregate-60m-r16-repeat3-2026-11-17/README.md)、[24 MB WAL 恢复](results/guarded-wal-recovery-per-stream-block-100m-2026-11-16/README.md)及[读者和跨度对照](results/READER_SCALING.md)保留了原始证据；[六段 100M 数据上的聚合活动期预算探针](results/aggregate-memory-budget-100m-2026-11-16/README.md)记录了单查询内存，[六段全范围 16 查询 RSS 三轮测量](results/concurrent-aggregate-memory-100m-2026-11-16/README.md)记录了多段并发聚合的真实进程 HWM。

Linux 测试：`./scripts/test.sh`；安装完整 CMake 后也可运行 `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure`。本机 CMake 安装缺少模块，故使用直接编译脚本；`python3 scripts/check-cmake-coverage.py` 可核对所有测试和基准源均已映射到 CMake，审计记录见 [结果报告](results/cmake-target-coverage-2026-11-16/README.md)。WAL 同步期间查询与 checkpoint 的并发回归见 `./scripts/commit-visibility-test.sh`。

接口在 `include/tsdb/db.hpp`；失败通过 `std::runtime_error` 抛出。单次 batch 上限 65536 点；空 batch 不写 WAL、不产生新版本，返回当前版本。过期边界相同时返回当前版本，边界后退报错。成功写入在返回前完成 WAL `fdatasync` 和内存发布。WAL 写入、同步或安装失败后拒绝后续写入，重开恢复；失败事务可能已持久化，不能假定不存在。提交版本达到 `UINT64_MAX` 后，新写入和过期操作明确报错、不回绕；已测满 `int64` 窗口边界和版本耗尽恢复。存储保留 double 位模式，扫描区间左闭右开，`INT64_MAX` 点因接口上界限制无法扫描到。聚合以查询起点对齐；SUM/AVG 按序列内时间顺序使用 IEEE `double` 运算，MIN/MAX 遇 NaN 传播 NaN，零值的 MIN 选择负零、MAX 选择正零；COUNT 取 `count`，其他操作取 `value`。这些边界测试通过 [ASan/UBSan 归档](results/sanitizer-query-current-source-2026-11-16/README.md)。

WAL v2 使用小端字段、独立记录头 CRC32 和逐事务 CRC32；经校验的记录头后若存在不完整尾部，重开时截断，完整记录或记录头的校验错误拒绝打开。兼容读取 v1；v1 的长度字段未受独立保护，因此其完整记录头后的不完整载荷会报错而不自动截断。新库建立并同步 IDENTITY 标识；标识存在而 WAL 缺失时拒绝打开。历史无标识的 WAL 可打开并升级标识；若标识和 WAL 同时丢失，无法区分数据丢失与新库。创建目录时同步父目录。上述协议已做有限进程强杀测试，但真实断电和文件系统故障尚未验证。跨进程共享数据库禁止；进程内写入经 FIFO 协调器排序，WAL 编码与逐序列摘要在 state mutex 外准备，append 和 `fdatasync` 期间查询可读最后已发布版本；WAL 同步后由最多四个 worker 安装不同分片，所有分片完成后才发布全局版本。内存准入与估算口径见 [docs/MEMORY.md](docs/MEMORY.md)。不存在分布式能力。

测试：`./scripts/test.sh`，`./scripts/model-test.sh`（固定种子的随机模型及短时 4 写 16 查），`./scripts/sanitizer-query-tests.sh`（Clang ASan/UBSan），`./scripts/tsan-shard-test.sh`（Clang TSan），以及聚合的 [全阶段故障矩阵](results/FAULT_MATRIX.md)。本轮最新源码 sanitizer 结果见 [results/SANITIZERS.md](results/SANITIZERS.md)。当前故障套件累计 323 次小数据 SIGKILL，并包含跨分片安装、代冻结、检查点发布／恢复、分层合并、过期清理、WAL 轮换、短写、注入 ENOSPC 与 `fdatasync` 错误。三轮[存储错误回归](results/storage-error-repeats-2026-11-16/README.md)均通过。它们不等于真实断电测试；ENOSPC 由测试 wrapper 注入，不是实际填满文件系统，也不代表持续混合负载下的硬件 I/O 故障性能。

Python 原型的报告、测试和原始实验结果已单独审阅并与 C++ 正式实现的证据边界对照，见 [docs/PROTOTYPE_REVIEW.md](docs/PROTOTYPE_REVIEW.md)。原型目录及其结果保持原样。

实验性 `DB::checkpoint()` 的文件格式、发布和恢复协议及已知限制见 [docs/CHECKPOINT.md](docs/CHECKPOINT.md)。冻结后可在 state mutex 外构建和验证段；新检查点等待已同步但尚未发布的提交。WAL 轮换时持有 state mutex 与 WAL mutex，复制冻结点之后的 WAL 后缀；会清理旧段并按检查点数量分层合并，大层合并仍可能重写大量历史。共享内存预算覆盖检查点工作区估算；RSS 仍须实测。检查点测试：`./scripts/checkpoint-test.sh` 和 `./scripts/checkpoint-fault-test.sh`。

自动检查点和点数上限由 `Options` 配置，默认分别为 131072 和 262144 点；`max_memory_bytes` 默认 448 MiB，`metrics()` 也报告当前估算字节用量和上限。达到点数或字节上限时批次在 WAL 写入前明确失败，可在检查点完成或旧游标关闭后重试。检查点在线及预算测试：`./scripts/checkpoint-online-test.sh`、`./scripts/checkpoint-concurrent-crash.sh`、`./scripts/budget-test.sh`、`./scripts/memory-budget-test.sh`。

历史序列数量另受 `Options::max_series` 限制，默认一百万，包含已完全过期的序列；超过限制的批次在写 WAL 前拒绝，打开已有数据库时需配置不小于其历史序列数的上限。详见 [docs/COMMIT.md](docs/COMMIT.md)。

段索引条目预留量另受 `Options::max_segment_index_entries` 限制，包含旧游标持有的段及检查点候选段；配额不足时检查点在创建候选文件前失败，关闭旧游标或提高上限后可重试。恢复和重试要求见 [docs/CHECKPOINT.md](docs/CHECKPOINT.md)，测试见 `./scripts/index-budget-test.sh`。它同时受共享字节预算约束。

WAL 轮换与清理故障测试：`./scripts/wal-rotate-test.sh`。短写、ENOSPC 与 WAL 同步错误回归：`./scripts/storage-error-test.sh`。`recovery_stats()` 提供打开时的 WAL 字节数、重放数量与阶段耗时。小规模独立驱动性能结果见 [results/SMOKE.md](results/SMOKE.md)；分片预算版本的 1/4 写者组提交矩阵和 10K 序列导入见 [results/SHARD_BUDGET_PERF.md](results/SHARD_BUDGET_PERF.md)。

多段与分层合并测试：`./scripts/levels-test.sh`、`./scripts/levels-fault-test.sh`；分片预算版本的分层／全量重写对照见 [results/LEVELS.md](results/LEVELS.md)。4 个热点序列与 10,000 个均匀序列的写入对照见 [results/DISTRIBUTION.md](results/DISTRIBUTION.md)。

过期清理保留完全过期序列的历史最高时间戳；读取支持段格式 v1/v2/v3，新检查点写 v3 索引优先布局。旧格式仍可读取；旧二进制不能读取新写出的 v3 段。格式和协议见 [docs/CHECKPOINT.md](docs/CHECKPOINT.md)。当前每次过期边界推进可能扫描和重写全部历史，旧游标可能延迟磁盘块回收。测试：`./scripts/expiration-test.sh` 和 `./scripts/expiration-fault-test.sh`。

当磁盘过期数据只在较新段中时，检查点可保留无过期数据的旧段前缀；正确性与故障测试为 `./scripts/expiration-suffix-test.sh`、`./scripts/expiration-suffix-matrix-test.sh` 和 `./scripts/expiration-suffix-fault-test.sh`，小规模对照见 [实验报告](results/expiration-suffix-compare-2026-11-15/README.md)。

1 亿点旧视图游标跨过期重写的完整性、HWM 及旧段释放量见 [results/PINNED_CURSOR.md](results/PINNED_CURSOR.md)：四个活跃游标与四个同步写线程和 expiration/checkpoint 同时重叠时，每个游标在维护窗口前进约 4,300 万点，维护期间提交 284,736 个新点；这些新点重开后逐点核验通过。当前精确源码的复测验证了 4 亿个旧视图点和 369,136 个新写点，检查点采样时 2.80 GB 旧段仍被游标固定，游标关闭后释放，HWM 为 251 MiB。

并发写入支持无固定等待的 WAL 组提交，可通过 `Options::group_commit` 与单事务同步对照；多个写者写入同一序列时的时间戳顺序冲突和重试性能见 [results/SHARED_SERIES.md](results/SHARED_SERIES.md)，在同序列读者和维护并行时的三轮 60 秒专项见 [results/SHARED_SERIES_MIXED.md](results/SHARED_SERIES_MIXED.md)、三轮 60 分钟专项及 n=3 对照报告见 [results/SHARED_SERIES_MIXED_60M.md](results/SHARED_SERIES_MIXED_60M.md)，以及 100/1,000 ms 窗口的 [10 分钟宽跨度读查询探针](results/WIDE_SPAN_MIXED_SOAK.md)。队列、错误及指标语义见 [docs/COMMIT.md](docs/COMMIT.md)，测试见 `./scripts/group-test.sh`、`./scripts/group-fault-test.sh` 和 `./scripts/commit-visibility-test.sh`。

基于一亿点数据集的读者数（1/4/8/16）与 10/1,000 ms 范围跨度探测，按热点序列、100 序列和 1,000 序列查询分别报告延迟，见 [results/READER_SCALING.md](results/READER_SCALING.md)。最新源码已补 4/8/16 读者各两轮 60 秒探测、两次 1,000 ms 宽范围复测、两轮 10 分钟混合探测和两轮 60 分钟 4 写 16 查混合测试，均有恢复和数据核验。1,000 序列范围查询仍是需要继续优化和重复测量的延迟边界。

查询捕获视图后，默认在全局锁外读取不可变段，活动内存数据按需短暂获取分片锁；游标数、请求序列数、merge head 和估算工作区字节共同准入。语义和限制见 [docs/QUERY.md](docs/QUERY.md)，小规模 4 写 16 查对照见 [results/MIXED.md](results/MIXED.md)。多分片发布边界测试见 `./scripts/shard-parallel-test.sh`。

段合并和校验支持有界批量读取，逐记录校验仍保留；百万点逐点／批量读取及 1M 点自动检查点阈值对照见 [results/CHECKPOINT_BLOCKS.md](results/CHECKPOINT_BLOCKS.md) 和 [results/CHECKPOINT_INTERVALS.md](results/CHECKPOINT_INTERVALS.md)。阈值基准也保留了缓冲容量不足时的拒绝记录，复测固定了写入余量。

20 万序列检查点的进程 RSS 采样对照与完整逐点重开校验见 [results/index-memory-compare-2026-11-15](results/index-memory-compare-2026-11-15/README.md)；它不是总内存上限或课程规模验收。

不可变段索引使用有序数组；高基数检查点进一步采用紧凑序列 ID 和段格式 v3 索引优先布局。树与数组、检查点内存和时间对照见 [results/flat-index-fresh-process-2026-11-15](results/flat-index-fresh-process-2026-11-15/README.md) 和 [results/packed-index-v3-compare-2026-11-15](results/packed-index-v3-compare-2026-11-15/README.md)。

千万点单写者探测见 [results/SCALE10M.md](results/SCALE10M.md)；带资源保护的规模测试脚本和限制见 [results/GUARDED_SCALE.md](results/GUARDED_SCALE.md)。

一亿点单写者 EBS 探测、异常恢复和逐点核验结果见 [results/SCALE100M.md](results/SCALE100M.md)；尚不是课程验收。

分片并行与共享预算改造之前的 post-unlock 源码一亿点导入及一小时负载报告分别见 [历史规模报告](results/guarded-scale-post-unlock-100m-2026-11-15/README.md) 和 [历史混合负载报告](results/guarded-soak-post-unlock-100m-60m-2026-11-15/README.md)。这些结果保留用于比较。加入最新 Scan 段索引跳过前，分片预算版本的一亿点导入、排空、重开和全量扫描见 [规模报告](results/guarded-scale-shard-budget-100m-2026-11-15/README.md)，一小时混合负载见 [混合负载报告](results/guarded-soak-shard-budget-100m-60m-2026-11-15/README.md)，24 MB 未检查点 WAL 恢复见 [WAL 报告](results/guarded-wal-recovery-shard-budget-100m-2026-11-15/README.md)，100M 基线上的 COUNT/SUM/AVG/MIN/MAX 查询见 [聚合基准](results/aggregate-bench-100m-shard-budget-2026-11-16/README.md)。最新 Scan 优化的 4/8/16 读者对照、当时的源码一小时混合负载、100M 同步导入和 24 MB WAL 恢复见 [读者和跨度报告](results/READER_SCALING.md)、[一小时运行](results/guarded-scan-head-cache-shared-series-100m-60m-r16-repeat2-shard-budget-2026-11-16/README.md)、[规模报告](results/guarded-scale-scan-head-cache-100m-2026-11-16/README.md)及[WAL 报告](results/guarded-wal-recovery-scan-head-cache-100m-2026-11-16/README.md)。

一亿点混合负载测试、首次失败及修复记录见 [results/SOAK.md](results/SOAK.md)。

一亿点基线上带 24 MB 未检查点 WAL 的强杀重放与全量核验见 [results/WAL_RECOVERY.md](results/WAL_RECOVERY.md)；当前 Scan 优化源码的复测结果见[本轮报告](results/guarded-wal-recovery-scan-head-cache-100m-2026-11-16/README.md)。

课程要求逐项状态、证据和未完成项见 [results/ACCEPTANCE.md](results/ACCEPTANCE.md)；单机之外的水平扩展仅有未来设计，见 [docs/HORIZONTAL_SCALE.md](docs/HORIZONTAL_SCALE.md)。

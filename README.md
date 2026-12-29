# Project2 单机时序数据库

这是一个 C++17 单机时序数据库，按自适应或固定时间窗口组织不可变 segment。普通写入先进入全局 WAL 和活动代，由后台 flush 将冻结代刷成按 `(series_id, timestamp)` 排序的列式块。大事务直接生成同格式的压缩段，通过 WAL 引用一次发布。后台 compaction 负责有界整理和过期清理。

## 构建和测试

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j2
cmake -E chdir build ctest --output-on-failure
```

需要故障注入的 CTest 用例链接独立的 `tsdb_fault` 构建。新建自动选窗库使用 `TSDBROOT7`。固定窗口库支持 `TSDBROOT4`、`TSDBROOT5` 和 `TSDBROOT6`，大事务引用帧要求至少 ROOT5，普通事务紧凑帧要求 ROOT6。首次使用相应帧时引擎先原子升级库身份。升级后，降级到只支持较早身份的版本需导出后重新导入。

## 存储和写入语义

- `put`、`write_batch` 默认异步，追加 WAL、安装并发布后返回。同步持久化测试需显式传入 `WriteOptions{true}`，写入会等待 WAL 同步成功。`expire_before` 始终同步。同步和异步请求分别组提交。后续同步和 checkpoint 也可能使此前异步写入持久化。
- `write_batch` 的向量和 `PointSpan` 重载默认从 160,001 点起直接构建段。65,536 点以内的普通批次可以组提交，65,537 至 160,000 点的普通批次独立提交。后一范围内，单批超过配置的缓冲点数、待刷盘字节、水位缓存或内存预算时，整批改走大事务路径。
- `write_batch(PointSource&, WriteOptions)` 始终走大事务路径，每次 `next_chunk()` 提供的内存须有效到下次调用，空块表示结束，抛出异常会中止整笔事务。一个非空流只分配一个版本。后续写入和过期操作按 FIFO 等待，查询可继续读取已提交版本。
- 大事务先同步段文件和目录，再追加 `TDB3` 引用帧。进程强制退出后，恢复按版本回放完整事务，确认日志覆盖 checkpoint 后才截断不完整的末帧。故障模型涵盖进程退出、短写和 I/O 失败，排除介质损坏和断电导致的撕裂写。
- 同一序列时间戳必须严格递增；batch 在验证和发布时保持原子。跨窗口 batch 仍作为一个事务提交，查询只会看见完整事务。
- `Options::time_window_ticks` 默认 `0`。新库按同序列采样间隔、近期活跃序列和落盘块密度自动选窗。显式正值指定固定宽度，单位与时间戳相同。重开时传 `0` 继承库内策略，显式正值必须与原固定宽度一致。用 `db->metrics().window_width_ticks` 查看当前目标宽度。查询的聚合桶由调用方独立指定。
- Segment 使用独立递增文件 ID，可由一个事务版本生成多个文件。TSG7 文件每块最多 256 点，分离时间戳、原始 double 位模式和版本列。时间窗口目录支持按需扫描，密集段的块索引可直接回答完整块的 COUNT、MIN 和 MAX。flush 默认目标 16 MiB。
- MANIFEST 以原子替换发布 checkpoint 版本、cutoff、时间窗口、文件范围和高水位索引计数；对应版本的 `WATERMARK-*` 文件保存各序列历史最高时间戳。WAL 只有在覆盖目标版本的所有窗口数据发布后才旋转。`checkpoint()` 等待该全局持久化屏障，但不等待后台 compaction。
- 查询固定版本、cutoff 和文件视图，按窗口、序列和块裁剪后合并内存代与不可变文件。游标可跨 manifest 替换继续读取旧文件视图。

`Options` 可配置冻结代数量、待 flush 字节、segment 目标大小、每窗口触发文件数、写入背压文件数及 compaction 输入预算。L0 compaction 最多读取 8 个文件，默认目标 64 MiB，逐层翻倍。为保证整理进度，最小一对输入或单个过期清理文件可以超过该目标。详见 [include/tsdb/db.hpp](include/tsdb/db.hpp)。

`metrics()` 暴露 flush／compaction 次数、耗时和字节数、积压段、冻结代、窗口数、写入背压、查询资源、内存预算和后台错误。指标的精确定义见 [docs/CHECKPOINT.md](docs/CHECKPOINT.md)。内存预算是数据库准入估算；操作系统 RSS 和文件缓存仍由外部基准采样。

## 查询语义

Scan 和 Aggregate 使用 `[start,end)` 范围。聚合窗口从请求的 `start` 对齐；Count、Sum、Min、Max 和 Avg 保留已有的浮点执行顺序。double 按 IEEE-754 原始位模式存储。边界、浮点规则、游标限制和资源预算见 [docs/QUERY.md](docs/QUERY.md) 与 [docs/MEMORY.md](docs/MEMORY.md)。

## 专项 benchmark

独立性能套件位于 `benchmarks/native/`，覆盖导入／写入、Scan、五种 Aggregate、4 写 16 查混合负载、flush／compaction、过期、资源采样、恢复和长稳运行。所有运行保留固定种子、配置、版本、原始样本、错误日志和正确性结果。

```bash
python3 benchmarks/native/run.py --check-protection
python3 benchmarks/native/run.py quick
python3 benchmarks/native/run.py formal
python3 benchmarks/native/run.py long --paired-round 1
```

`quick` 联调全部主要场景；`formal` 对代表性矩阵重复三轮；`long` 先导入 1,000 万点，再运行 30 分钟 4 写 16 查。`soak` 是单独的 6 小时配置。需要正式资源限制时，运行器要求 4 CPU、512 MiB cgroup 总内存、开始时至少 20 GiB 可用空间；运行期间低于 12 GiB 即失败并保留证据。它不会在 cgroup 限制无法生效时降级运行。参数和输出格式见 [benchmarks/native/README.md](benchmarks/native/README.md)。

性能结果必须按场景阅读；目前不预设新后端全面快于旧版。基线固定为提交 `689b68b4589e50235e45d117a6bf739fc5db296`，对比报告应明确 flush 与旧 checkpoint 的接口差异。重构前的 `results/` 历史记录仍保留，但不代表新后端的实测结果。

## 文档

- [性能优化记录](docs/PERFORMANCE.md) 收录优化前后的实测结果。后续每次性能优化都在同一份文档中追加记录，并随对应改动一起提交。
- [后端格式、flush、compaction 和恢复协议](docs/CHECKPOINT.md)
- [查询视图和边界语义](docs/QUERY.md)
- [内存预算口径](docs/MEMORY.md)
- [写入、WAL 和组提交](docs/COMMIT.md)
- [历史实现计划](docs/PLAN.md)

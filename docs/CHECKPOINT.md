# 后端格式、flush、compaction 和恢复

当前实现是唯一运行时后端。它按固定时间窗口组织不可变文件；每个窗口内使用分层 compaction 管理 segment。旧格式没有读写兼容路径，打开时明确报错，数据迁移需使用旧版本导出后重新导入。

## 写入与 flush

每个写事务先校验同序列时间戳严格递增、过期边界和内存／积压准入，再追加全局 WAL。同步写入等待 `fdatasync` 成功，异步写入在追加完成后即可安装到活动代并发布全局事务版本。Group commit 可在一次 WAL 同步后安装多个完整事务。跨窗口 batch 只占一个版本，在一次 manifest 发布后整体成为磁盘视图的一部分。

`TDB3` 每帧由 20 字节头和载荷组成。头部依次为 4 字节格式标识、4 字节载荷长度、8 字节版本和 4 字节类型。类型 1 的载荷包含 1 至 65,536 个数据点，每点占 24 字节。类型 2 保存 8 字节过期边界。轮转后首帧为类型 3，载荷重复保存检查点版本，整帧共 28 字节。所有持久化文件都使用小端编码，省去 CRC 字段。

活动代默认在 1,048,576 点冻结，缓冲上限 2,097,152 点，待刷盘预算 192 MiB。若 `flush_points` 等于默认值，引擎按以下顺序适配较小的预算。

- 缓冲上限小于 524,288 点或内存预算低于 128 MiB 时，按 131,072 点冻结。更小的点数上限需显式配置相应的 `flush_points`。
- 缓冲上限小于 2,097,152 点、内存预算低于 384 MiB 或待刷盘预算低于 192 MiB 时，按 262,144 点冻结。

flush 按 `(window_id, series_id, timestamp)` 流式归并冻结代，文件达到约 16 MiB 或 16,384 个序列条目时滚段。各序列可以独立进入历史窗口。

冻结代数和待刷盘字节有上限。请求准入估算活动、冻结和新事务占用；达到代数、字节或目标窗口文件积压阈值时，写入等待维护释放空间。`max_frozen_generations`、`max_pending_flush_bytes`、`compaction_backpressure_files` 和 `max_buffer_points` 可调节这些边界。

## 时间窗口

`Options::time_window_ticks` 默认为 1,000,000，按调用方的时间戳整数单位解释。窗口 ID 为 `floor(timestamp / width)`，使用有符号宽化计算，正确处理负数和 `INT64_MIN`；逻辑区间为 `[start,end)`。

新库的 `IDENTITY` 共 21 字节，依次保存 `TSDBROOT4`、4 字节格式版本 1 和 8 字节时间窗口宽度。每次打开都检查身份文件长度、格式和调用方配置。已建库缺少 WAL、窗口宽度不匹配或发现旧格式时拒绝打开。迁移时请用对应旧版导出后再导入新目录。

## Segment TSG7

文件名为 `SEG7-<file_id>`，临时文件加 `.tmp` 后缀。116 字节头部包含独立文件 ID、窗口 ID、版本和时间范围、点数、索引偏移及时间窗口宽度。偏移 112 的 4 字节字段记录块索引行宽。头部之后依次写入列式数据、序列索引和时间块索引。

每序列按时间递增写入块，每块至多 256 点。4 字节块头记录点数，随后存放独立的时间戳、double 位模式和事务版本列。各列的编码规则见[块压缩格式](segment-compression.md)。

序列索引每行 44 字节，依次保存序列 ID、首末时间、点数、首块序号和块数。块索引每行前 32 字节保存文件偏移、首末时间、点数和含块头的总长度。若文件平均每块至少 64 点，行宽扩至 64 字节，偏移 32、40、48、56 分别存首值、最小值、最大值和最大提交版本。写段时按内存容器扩容所需字节预留工作区，磁盘行宽用于文件布局和滚段估算。

## MANIFEST 与发布顺序

`MNF5` 版本 1 的 MANIFEST 含 60 字节头和每段 60 字节的元数据。头部保存 checkpoint 版本、cutoff、时间窗口宽度、下一文件 ID、段数和水位条数。同一版本的 `WATERMARK-<version>` 使用 `TWM2` 版本 1，24 字节头后是按序列 ID 升序排列的 16 字节记录，每行保存序列 ID 和历史最高时间戳。恢复时检查文件长度、版本、条数、记录顺序和被引用段的水位。

Checkpoint 发布顺序如下：

1. 等待已同步但尚未安装的 WAL 提交完成，捕获版本、cutoff、历史水位、冻结代、现有文件视图及 WAL 截止偏移；切换到新活动代。
2. 在全局状态锁之外生成、同步并重命名全部新段文件，随后同步目录。
3. 将脏水位与旧水位文件流式归并，写入并同步新水位文件，发布后同步目录；再写入并同步新 manifest，原子替换 `MANIFEST` 并同步目录。
4. 发布新的内存文件视图并旋转 WAL：保留捕获偏移之后的 WAL 后缀，在新 WAL 前写入检查点版本标记，完整同步后原子替换并同步目录。
5. 只在 WAL 旋转成功后释放冻结代并回收不再被 manifest 引用的文件。旧游标仍持有的已 unlink 文件会在最后一个文件描述符关闭后释放。

只有 manifest 已覆盖该全局版本的所有跨窗口输出，才允许 WAL 越过它旋转。崩溃发生在 manifest 替换后、WAL 替换前时，旧 WAL 的基准标记可以早于 manifest 版本。恢复先检查完整帧头的格式、类型、载荷长度和版本连续性，读齐载荷后才推进日志版本，只回放 checkpoint 之后的完整事务。末帧头部或载荷短读时，必须先确认完整前缀覆盖 manifest 版本，才可截去该末帧。前缀不足或完整帧结构非法时拒绝恢复。可能已发布的 manifest 操作发生 I/O 错误后，当前进程停止接受写入，需重开恢复。

## Compaction

目录记录每个窗口的文件、字节数和清理需求，优先处理达到触发条件且文件数多的窗口。普通 compaction 在各层按文件大小和 ID 排序，每层选取最多 8 个、总大小满足预算的最小文件。以总输入字节除以预计消除的文件数（输入文件数减一）比较各层，选择单位成本最低的一组。没有可用的同层组合时尝试最低层的两个文件。L0 输入预算默认 64 MiB，每层翻倍。跨 cutoff 的清理从首个需过滤的文件开始。普通归并需要实际减少文件数。

一个窗口达到 `compaction_trigger_files`（默认 8）时安排后台整理，达到 `compaction_backpressure_files`（默认 17）时限制影响该窗口的写入。归并读取和写出在 checkpoint 发布锁外执行。发布时验证输入仍在当前目录中，以最新文件视图构造替换清单，并保留并发 flush 的输出。若 checkpoint 已移除输入，丢弃这次归并输出并重新选择。旧查询通过持有段引用继续访问已 unlink 的文件。

Compaction 有明确的版本和时间可见性：它只重组已发布的文件，不改变 checkpoint 版本，也不旋转 WAL。`checkpoint()` 不等待后台 compaction；`compact()` 则同步排空当前符合阈值的整理和过期任务。

## 过期清理

`expire_before(cutoff)` 只推进 cutoff 和事务版本，不直接删除文件。后续 checkpoint 不再发布 `max_timestamp < cutoff` 的完整文件，并在写入冻结数据时过滤截止前的点；manifest 一并持久化所有序列历史水位。

横跨 cutoff 的边界文件由后台 compaction 过滤截止前的数据，再通过 manifest 替换。旧查询仍可读其固定视图。已完全过期序列的最高时间戳保留在水位文件中，所以重启后仍拒绝倒退时间戳。

## 查询与恢复

查询在创建时捕获全局版本、cutoff、内存代和相交窗口引用。候选数据按窗口、序列索引和块范围裁剪，再与内存代归并。游标可跨 checkpoint 或 compaction 替换读取旧视图。加载段时检查行宽、索引范围、顺序、点数和版本。完整块摘要可直接回答符合条件的聚合，读取块体时还检查点数、解码边界、时间顺序和端点。

## Metrics 和验证

`Metrics` 中 flush 和 compaction 次数、耗时、读写字节只累计成功完成的维护操作；失败尝试不会计入成功计数。`checkpoint_running` 与 `compaction_running` 分别标记两种维护；写事务和查询在两种维护期间也分别计数。`segment_bytes_pending_compaction` 是属于已达到文件数触发阈值窗口的 segment 字节估算，不是设备队列长度。checkpoint 的逻辑读请求／字节包含块访问，不等同于操作系统或设备 I/O。`background_error` 暴露最近维护错误，写入背压数为进程生命周期计数。资源基准另采 CPU、RSS、cgroup 内存／文件缓存、I/O 和磁盘。

正常和故障注入覆盖：

- `tsdb_checkpoint_test`、`tsdb_levels_test`、`tsdb_time_window_backend_test`：跨窗口写、块排序、级联 compaction、窗口负数与极值、配置恢复、过期水位和游标视图。
- `tsdb_checkpoint_fault_test`、`tsdb_checkpoint_compaction_concurrent_test`、`tsdb_levels_fault_test`、`tsdb_expiration_fault_test`、`tsdb_expiration_suffix_fault_test`、`tsdb_wal_rotate_test`：段同步／重命名、manifest 替换、WAL 轮换、并发 compaction/flush、输入文件替换和回收故障。
- `tsdb_storage_error_test` 与 `tsdb_mixed_io_failure_test`：短写、ENOSPC、同步错误及混合负载故障行为。

故障注入只在独立 `tsdb_fault` 测试库启用，覆盖 SIGKILL、短写、同步失败及发布中断。恢复依赖日志追加形成完整前缀。介质损坏或断电撕裂写可能保留合法长度和结构，超出该故障模型。目标规模和持续负载性能见 [native benchmark](../benchmarks/native/README.md)。

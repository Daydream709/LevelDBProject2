# 后端格式、flush、compaction 和恢复

当前实现是唯一运行时后端。它按固定时间窗口组织不可变文件；每个窗口内使用分层 compaction 管理 segment。旧格式没有读写兼容路径，打开时明确报错，数据迁移需使用旧版本导出后重新导入。

## 写入与 flush

每个写事务先校验同序列时间戳严格递增、过期边界和内存／积压准入，再写入带校验的全局 WAL。同步写入等待 `fdatasync` 成功，异步写入不等待同步；随后安装到活动代并发布全局事务版本。Group commit 可在一次 WAL 同步后安装多个完整事务。跨窗口 batch 仍只占一个版本，并且只在一次 manifest 发布后整体成为磁盘视图的一部分。

达到 flush 条件时，活动代冻结并切换到新活动代。冻结代可独立于旧文件 compaction 刷盘。flush 按 `(window_id, series_id, timestamp)` 流式归并冻结代，将数据写入该窗口的一个或多个临时 segment。文件按约 16 MiB 目标大小或 8,192 个序列条目滚动；最后一个 256 点块可能使文件略超目标。多个输出文件使用独立文件 ID，即使它们来自同一个事务版本也不会冲突。

冻结代数和待刷盘字节有上限。请求准入估算活动、冻结和新事务占用；达到代数、字节或目标窗口文件积压阈值时，写入等待维护释放空间。`max_frozen_generations`、`max_pending_flush_bytes`、`compaction_backpressure_files` 和 `max_buffer_points` 可调节这些边界。

## 时间窗口

`Options::time_window_ticks` 默认为 1,000,000，按调用方的时间戳整数单位解释。窗口 ID 为 `floor(timestamp / width)`，使用有符号宽化计算，正确处理负数和 `INT64_MIN`；逻辑区间为 `[start,end)`。

新库创建时，`IDENTITY` 持久化 `TSDBROOT2`、身份格式版本、时间窗口宽度和 CRC32。每次打开都先验证 identity 和调用方配置；即使 WAL 里有未 checkpoint 数据，宽度也不可变。损坏或截断的 identity 拒绝打开。`TSDBROOT1` 和遗留 `SEG-` 文件触发旧格式导出提示。新格式数据库缺少 WAL 时拒绝打开，避免把数据丢失静默解释为空库。

## Segment TSG4

整数均为小端编码。第一版无损、无压缩，double 保留原始 IEEE-754 位模式。文件由 120 字节头部、列式数据、序列索引和时间块索引组成；头部含独立文件 ID、窗口 ID、版本和时间范围、数据与索引偏移、时间窗口宽度及校验和。

每序列按时间递增写入块，每块至多 256 点。块体是独立时间戳列、double 值列和事务版本列，块头记录点数和 CRC32。序列索引记录序列 ID、时间范围、点数和块范围；块索引记录文件偏移、首末时间、点数、数据校验和及块长度。打开时检查头部、索引边界、序列／块顺序、范围和索引校验；数据块在读取时校验。文件名 `SEG4-<file_id>`，临时文件为同名前缀加 `.tmp`。

## MANIFEST 与发布顺序

MNF4 版本 2 的 manifest 包含 checkpoint 版本、cutoff、时间窗口宽度、下一文件 ID、segment 元数据和水位条数。同一版本的 `WATERMARK-<version>` 有序文件保存各序列持久化的历史最高时间戳。manifest 和水位文件均带校验；恢复时检查版本、条数、记录顺序和被引用 segment 的水位。

Checkpoint 发布顺序如下：

1. 等待已同步但尚未安装的 WAL 提交完成，捕获版本、cutoff、历史水位、冻结代、现有文件视图及 WAL 截止偏移；切换到新活动代。
2. 在全局状态锁之外生成、同步并重命名全部新段文件，随后同步目录。
3. 将脏水位与旧水位文件流式归并，写入并同步新水位文件，发布后同步目录；再写入并同步新 manifest，原子替换 `MANIFEST` 并同步目录。
4. 发布新的内存文件视图并旋转 WAL：保留捕获偏移之后的 WAL 后缀，在新 WAL 前写入检查点版本标记，完整同步后原子替换并同步目录。
5. 只在 WAL 旋转成功后释放冻结代并回收不再被 manifest 引用的文件。旧游标仍持有的已 unlink 文件会在最后一个文件描述符关闭后释放。

只有 manifest 已覆盖该全局版本的所有跨窗口输出，才允许 WAL 越过它旋转。崩溃发生在 manifest 替换后、WAL 替换前时，旧 WAL 可早于 manifest 的 base marker，但必须完整覆盖 manifest 版本；恢复后仍能安全重做。已同步的 WAL 前缀不完整或校验错误时拒绝恢复。对可能已发布的 manifest 操作发生 I/O 错误后，当前进程停止接受写入，需重开恢复。

## Compaction

独立的 compaction worker 从同一窗口选择文件数／重叠度较高的候选，完成一次 compaction 后重新检查积压。普通 compaction 每次最多选 8 个文件，L0 输入总字节默认上限 64 MiB。输入和输出上限随 level 每层翻倍：在未压缩数据下，如果所有 level 都只能输出 16 MiB，较高层文件无法继续归并；因此 64 MiB 是 L0 基准，不是所有层的硬上限。输出按 series 和 timestamp 做多路归并并保留版本和值，写成更高 level 的一个或多个 segment。

一个窗口达到 `compaction_trigger_files`（默认 8）时安排后台整理；达到 `compaction_backpressure_files`（默认 16）时限制影响该窗口的写入。`segment_target_bytes` 和 `compaction_max_input_bytes` 可调，配置要求输入预算不小于 flush 文件目标。工作区、段索引和输出数据仍受数据库内存准入及磁盘保护约束。Compaction 在 checkpoint 锁之外完成文件读取和归并；flush 可在这段时间生成并发布新文件。整理发布时短暂取得与 checkpoint 相同的发布锁，验证输入仍属于当前 manifest，并基于最新文件视图构造替换清单，因此并发 flush 输出会保留。若 checkpoint 已移除整理输入，整理输出会被丢弃并重新选择。GC 只移除这次操作确认已被替换的旧文件，不扫描删除其他维护线程正在生成的临时文件；旧查询可以继续读取 pinned 文件。

Compaction 有明确的版本和时间可见性：它只重组已发布的文件，不改变 checkpoint 版本，也不旋转 WAL。`checkpoint()` 不等待后台 compaction；`compact()` 则同步排空当前符合阈值的整理和过期任务。

## 过期清理

`expire_before(cutoff)` 只推进 cutoff 和事务版本，不直接删除文件。后续 checkpoint 不再发布 `max_timestamp < cutoff` 的完整文件，并在写入冻结数据时过滤截止前的点；manifest 一并持久化所有序列历史水位。

横跨 cutoff 的边界文件由后台 compaction 过滤截止前的数据，再通过 manifest 替换。旧查询仍可读其固定视图；旧文件只在查询释放后回收。已完全过期序列的最高时间戳保留在 manifest，所以重启后仍拒绝倒退时间戳。

## 查询与格式升级

查询在创建时捕获全局版本、cutoff、内存代和文件列表。候选数据按窗口、序列索引和块范围裁剪，再与内存代归并；发布后的文件不可变，因此 cursor 可跨 checkpoint 或 compaction 替换读取旧视图。恢复用 manifest 高水位和 WAL 重建内存状态。

当前 segment 为 TSG6，文件名为 `SEG6-<id>`，manifest 为 MNF4 版本 2。打开时检测到 `SEG5-` 文件会拒绝加载，迁移时应先用对应旧版导出并在新目录导入。

120 字节头部的偏移 112 记录块索引行宽，由头部 CRC 保护。每个文件平均每块至少 64 点时写 72 字节行，否则写 40 字节行。前 36 字节存数据位置、首末时间、点数、数据 CRC 和长度，扩展行再存首值、最小值、最大值和最大提交版本，最后 4 字节为整行前缀的 CRC。恢复时验证行宽、索引范围、顺序、点数、版本及校验和。查询命中摘要时只依赖索引，读取数据时再验证块 CRC。

## Metrics 和验证

`Metrics` 中 flush 和 compaction 次数、耗时、读写字节只累计成功完成的维护操作；失败尝试不会计入成功计数。`checkpoint_running` 与 `compaction_running` 分别标记两种维护；写事务和查询在两种维护期间也分别计数。`segment_bytes_pending_compaction` 是属于已达到文件数触发阈值窗口的 segment 字节估算，不是设备队列长度。checkpoint 的逻辑读请求／字节包含块访问，不等同于操作系统或设备 I/O。`background_error` 暴露最近维护错误，写入背压数为进程生命周期计数。资源基准另采 CPU、RSS、cgroup 内存／文件缓存、I/O 和磁盘。

正常和故障注入覆盖：

- `tsdb_checkpoint_test`、`tsdb_levels_test`、`tsdb_time_window_backend_test`：跨窗口写、块排序、级联 compaction、窗口负数与极值、配置恢复、过期水位和游标视图。
- `tsdb_checkpoint_fault_test`、`tsdb_checkpoint_compaction_concurrent_test`、`tsdb_levels_fault_test`、`tsdb_expiration_fault_test`、`tsdb_expiration_suffix_fault_test`、`tsdb_wal_rotate_test`：段同步／重命名、manifest 替换、WAL 轮换、并发 compaction/flush、输入文件替换和回收故障。
- `tsdb_storage_error_test` 与 `tsdb_mixed_io_failure_test`：短写、ENOSPC、同步错误及混合负载故障行为。

故障注入只在独立 `tsdb_fault` 测试库启用，SIGKILL 与注入 I/O 错误不能代替真实断电、文件系统损坏或设备故障。目标规模和持续负载性能需以 [native benchmark](../benchmarks/native/README.md) 实测，不从小数据正确性测试推断。

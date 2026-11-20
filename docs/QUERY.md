# 查询视图和语义

Scan 或 Aggregate 创建时，在状态锁下捕获全局版本、过期边界、segment 文件列表和内存代。新提交版本不会进入该视图。游标持有 immutable segment 引用，所以 manifest 替换或旧文件 unlink 后，已打开的游标仍可读完其原始文件视图。

Segment 的固定窗口范围、序列索引和时间块索引用于裁剪查询。查询先跳过时间范围之外的窗口、序列和数据块，再按 `(timestamp, series_id)` 归并磁盘文件与活动／冻结内存代。每个磁盘块最多包含 256 点，以一次有界读取获得；首次读取时校验块 CRC。数据库使用受内存预算约束的共享 LRU 缓存保留已校验的解码块，默认上限由 `Options::segment_block_cache_bytes` 设置为 16 MiB，设为 0 可关闭；缓存准入失败时退回游标本地块缓冲。缓存中的内容来自校验通过的 immutable segment 数据。`metrics()` 提供缓存字节、命中、未命中和淘汰计数。聚合从同一个有序扫描流计算，窗口相对于请求的 `start` 对齐。

范围语义是 `[start,end)`，包括 start，不包括 end。由于 API 的结束参数本身为 `int64_t`，`INT64_MAX` 可以写入和持久化，但无法通过 Scan 或 Aggregate 查询到。窗口和差值通过有符号 `__int128` 计算，覆盖 int64 时间戳及负数边界。

数值语义：

- double 以原始 IEEE-754 位模式存储；Scan 保留 NaN payload、无穷值和 signed zero。
- SUM 和 AVG 按每个序列的时间顺序执行 `double` 运算，遵循 IEEE 结果。
- MIN 和 MAX 对 NaN 传播 NaN，NaN payload 不作保证；同时出现正负零时，MIN 返回负零，MAX 返回正零。
- COUNT 统计点数，与值本身无关。空窗口不产生结果行。

游标供单个消费线程使用；同一游标上的并发 `next()` 不同步。游标耗尽、显式 `close()`、析构或报错时释放文件引用、查询许可和工作区。

## 查询准入

`Options::max_active_queries`（默认 32）、`max_query_series`（65,536）和 `max_active_query_series`（160,000）分别限制活动游标数、单次输入 ID 数和所有活动查询输入 ID 总数。重复 ID 在准入计数时尚未去重。`max_active_query_heads`（默认 1,048,576）限制所有活动查询的归并堆条目。超过限制时抛出 `std::runtime_error`，关闭游标后可重试。

查询许可还从共享内存预算预留 ID 列表、堆、磁盘流和块缓存。查询头、活动序列、活动查询数可通过 `metrics()` 读取。当前后端没有磁盘读取串行化开关；immutable 文件在全局状态锁之外读取，活动内存点只在访问时短暂持有对应 shard 锁。

内存预算对容器有效载荷采用固定估值，并非自定义分配器或 RSS 硬限制；线程栈、allocator 元数据及库内部空间可能不在估算中。benchmark 会另采样进程 RSS、cgroup 总内存和文件缓存。相关测试：`tsdb_query_mode_test`、`tsdb_query_budget_test`、`tsdb_slow_query_test`、`tsdb_memory_budget_test`。

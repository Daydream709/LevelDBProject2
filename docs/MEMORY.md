# 内存准入预算

`Options::max_memory_bytes` 设置数据库共享内存估算预算，默认 448 MiB。benchmark 在 512 MiB cgroup 总限制内把数据库预算设为 384 MiB，为进程栈、runtime 和估算误差留余量。`metrics().memory_used_bytes` 和 `memory_limit_bytes` 报告当前估算占用和上限。

当前预算主要计入：

- 每个活动／冻结内存代的固定基础开销、每点 64 字节、每个代内序列 128 字节；
- 高水位缓存按条目估算 192 字节，默认限制 16 MiB；checkpoint 快照另行记账。历史高水位保存在磁盘索引中，过期后仍保留以拒绝时间戳倒退；
- segment 索引页按 4 KiB 数据及缓存管理开销计费，固定页的最后一个引用释放后归还预算。写段时按内存中的序列和块索引容器所需容量预留，扩容时先计入新缓冲，再释放旧容量。TSG7 的 44 字节序列索引行和 32／64 字节块索引行仅描述磁盘布局；
- 查询的输入 ID、归并 head、磁盘流及当前块；
- 共享解码块缓存，`Options::segment_block_cache_bytes` 默认 16 MiB，按 LRU 淘汰并计入此预算。设为 0 可关闭；单块无法准入时查询会退回游标本地缓冲；
- 排队请求、WAL／安装缓冲区、recovery 帧、manifest、flush 和 compaction workspace。

这是预留和准入估值，不是自定义 allocator，亦不保证实际 RSS 不超过设置。标准容器的额外容量、allocator 元数据、线程栈和系统库状态可能与估值不同。超限请求会在 WAL 持久化或查询／维护资源分配前失败；释放游标或维护工作区后可重试。窗口级 segment 字节积压还有独立上限，详见 [CHECKPOINT.md](CHECKPOINT.md)。

正式测试在 cgroup 中施加 512 MiB 总内存限制，并独立采样进程 RSS、cgroup 总内存和文件缓存；发生 OOM 或 memory event 的轮次标记失败。短时小数据测试不能证明所有高基数、重叠 segment 和长游标模式都符合该限制。

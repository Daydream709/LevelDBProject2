# 旧版后端 10M + 30 分钟混合负载回收压力诊断

日期：2026-11-19–20。基线源码为 `689b68b4589e50235e45d117a6bf739fc5db296`，使用与正式比较相同的旧版构建。本报告记录第一轮成功完成的继续观测；后续两轮结果见[三轮限额回收诊断比较](backend-refactor-long-reclaim-comparison.md)。

## 受限环境

通过临时 systemd 服务运行，服务属性为 `MemoryMax=536870912`、`CPUQuota=400%`。服务 cgroup 实测 `memory.limit_in_bytes=536870912`、`cpu.cfs_quota_us=400000`、`cpu.cfs_period_us=100000`，即 512 MiB 和 4 CPU。当前 shell 本身不带这些限制，必须通过 systemd 服务运行正式基准。

这次使用独立诊断运行器：它保留 cgroup 硬上限和 20/12 GiB 磁盘保护，采集 cgroup v1 的 `memory.stat`、`memory.failcnt` 与 OOM 状态，但不会仅因 failcnt 增长而终止进程。结果只用于判断负载能否在回收压力下继续运行。

## 结果

- 10M 点导入成功并核验全部点数，耗时 `32.73 s`，吞吐 `305,572 点/s`，失败批次为 0，数据库文件约 `281.4 MB`。
- 4 写 16 查混合负载运行满 `1800.09 s`，进程正常退出。完成 `226,807` 个写事务，写事务失败为 0；查询共 `3,127,250` 次（Scan `1,568,158`、Count `1,559,092`），约 `1,737.3 次/s`。
- 混合期间完成 `232` 次 checkpoint，写入约 `1.09 GB` segment 数据；最大写缓冲达到配置上限 `65,536` 点，之后 checkpoint 继续推进并排空积压。停止负载后 drain 耗时 `0.195 s`。
- 资源峰值正好达到 `536,870,912` 字节，`memory.failcnt` 增至 `90,246`。其中 cgroup cache 峰值约 `503.2 MB`；`under_oom=0`、`oom_kill=0`。磁盘从约 `33.54 GB` 可用降至 `33.10 GB`（约 `30.8 GiB`），未触发 12 GiB 停止线。
- 运行器恢复检查报告就绪耗时约 `14.8 ms`，数据验证另耗 `34.8 s`；未发生 WAL 重放。

## 判定

本轮证明旧版可以在 512 MiB 硬上限和回收压力下跑完 10M 导入及 30 分钟 4 写 16 查，且未 OOM。它触及内存上限并累计大量 failcnt，因此此诊断状态为 `completed_with_reclaim_pressure`、`passed_acceptance=false`。三轮中位数比较与每轮证据见[三轮限额回收诊断比较](backend-refactor-long-reclaim-comparison.md)；此前标准运行器三轮在 failcnt 保护处提前停止的原始结果仍保留。

后续修正了正式运行器的限额判定，并用同一 driver、配置和 512 MiB 硬上限重新完成旧版三轮正式长测；三轮均为 `passed`，回收命中作为压力指标保存，越限/OOM 保护仍有效。该历史诊断仍保留原始状态，不替代[三轮正式配对报告](backend-refactor-long-reclaim-comparison.md)。

## 原始证据

目录：[`20261119-baseline-reclaim-continuation-r2`](20261119-baseline-reclaim-continuation-r2/)

- `summary.json`：最终分类、导入与混合结果、cgroup/OOM 状态。
- `resources.csv`：约 0.5 秒间隔的内存、缓存、dirty/writeback、CPU 与磁盘采样。
- `commands.json`：可复现命令和限额设置。
- `cases/initial_import/stdout.log`、`cases/mixed_4w16r/stdout.log`：原始程序输出。
- `cases/mixed/engine-metrics.jsonl` 与 `latency-*.f64le`：运行期间引擎指标和延迟样本。

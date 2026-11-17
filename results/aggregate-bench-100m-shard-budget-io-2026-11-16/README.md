# Guest I/O sampling during current-source aggregate queries

This is a second run of the 30-query COUNT/SUM/AVG/MIN/MAX workload described
in the [aggregate benchmark report](../aggregate-bench-100m-shard-budget-2026-11-16/README.md).
All results were verified. The page cache was not cleared. While the engine ran,
`iostat -dx -t 1 nvme0n1` sampled the guest-visible NVMe device once per second.
The first since-boot report is excluded below; the remaining 286 interval samples
are retained in `iostat.log`.

| Guest-visible counter | Median | p95 | Maximum | Nonzero samples |
| --- | ---: | ---: | ---: | ---: |
| Read IOPS (`r/s`) | 0 | 0 | 3 | 5 / 286 |
| Write IOPS (`w/s`) | 0 | 10 | 333 | 82 / 286 |
| Read await | 0 ms | 0 ms | 1 ms | 5 / 286 |
| Write await | 0 ms | 1.3 ms | 2.5 ms | 81 / 286 |
| Device utilization | 0% | 0.8% | 3.6% | 110 / 286 |

These guest counters show no visible-device saturation during this warm-cache
aggregate run. Most read work did not reach the block device. Write activity may
include other host processes; the counters are device-wide. They are not
CloudWatch volume metrics and do not establish the service-side EBS IOPS,
throughput, or latency. The user reports 3,000 provisioned IOPS and directs that
the EBS volume be treated as SSD-equivalent for this goal; the device remains
Amazon EBS NVMe on ext4, not a physically local SSD.

Raw query results, the complete `iostat` log, device/environment information,
and source/binary snapshots are preserved in this directory.

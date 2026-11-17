# Repeated storage-error checks

The focused storage-error script passed three sequential runs on 2026-11-16. Each run compiled the fault-injection test binary and completed in 10.45–10.55 seconds; all exit codes were zero. The test covers repeated 7-byte short writes through WAL, segment, manifest, and positional-index output; partial WAL ENOSPC and poisoned-writer recovery; WAL fdatasync EIO after a complete append and reopen recovery; and ENOSPC during checkpoint data and index output.

These are deterministic syscall injections, not physical EBS failures or concurrent performance trials. The current EBS remains accepted as SSD-equivalent per user direction; it is Amazon EBS NVMe on ext4, and 3,000 IOPS is user-reported. See [slow WAL sync probes](../SLOW_IO.md) for tail-latency measurements under an injected sync stall.

Per-run logs, elapsed times, exit codes, exact source/script/binary hashes, and a copy of the test binary remain in this directory. The test creates and removes its temporary databases; it does not touch the 100M-point base.

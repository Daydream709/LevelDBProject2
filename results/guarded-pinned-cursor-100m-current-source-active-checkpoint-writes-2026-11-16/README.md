# Current-source active cursor, writer, and expiration-checkpoint probe

This probe used the exact current database source SHA-256
`a7eefb4d7126a4c83726364a4dbc249f90688ed05cab5f18967c608ab213793e` and a deep
copy of the verified 100M-point, 10,000-series base. Four old-view cursors
scanned concurrently while four synchronous writers committed to separate
series and expiration plus checkpoint maintenance ran. The engine was pinned
to CPUs 0–3 on SSD-equivalent EBS.

## Data correctness and audit outcome

The engine exited 0 and reported full old-view verification: 100M points per
cursor, 400M total. Each cursor read about 99.99M points during the 107.844 s
maintenance interval. The four writers committed 408,752 points total, with
25,541 transactions during maintenance; every new point passed verification
both before and after reopen. The current and reopened expired views each
contained 99,990,000 points. Reopen took 0.178 s.

The guarded run is recorded as **failed**, because its completion audit also
requires observing unlinked old segment files while the snapshots are pinned
and measurable space release after they close. Both retention measurements
were zero. The scans took 107.896 s, only about 52 ms longer than maintenance.
Nearly all points were read during the maintenance interval. This timing makes
it likely that the cursors reached EOF before or during the retention sample,
but the result cannot establish the exact ordering. The audit saw no deleted
segment FDs or space release, so this run did not prove old-file retention
under this current-source overlap.

| Measure | Result |
| --- | ---: |
| Maintenance time | 107.844 s |
| Old-view points verified per cursor / total | 100,000,000 / 400,000,000 |
| Points read per cursor during maintenance | 99,989,696; 99,989,655; 99,989,616; 99,989,817 |
| Writer transactions / points during maintenance | 25,541 / 408,656 |
| New writer points verified current / reopened | 408,752 / 408,752 |
| Recovery open | 178 ms |
| Engine VmHWM / sampled RSS | 249,616 / 247,524 KiB |
| Minimum free disk | 17,638,494,208 bytes |
| Deleted old-segment FDs at pinned sample | 0 |
| Space release after cursor close | 0 bytes |

The harness now holds each cursor open at its final point until the retention
sample is taken. A separate retry is needed to establish that the old segment
files remain pinned through this maintenance path.

## Environment and evidence

The filesystem is ext4 on a 150 GB Amazon Elastic Block Store NVMe device. Per
user direction it is treated as SSD-equivalent for this goal; the 3,000-IOPS
figure is user-reported. AWS-side IOPS and latency telemetry were not sampled.
SIGKILL testing is not a power-loss test. The run's static
`course_acceptance: false` field is not an evaluator result.

The generated database clone was removed after reviewing the completed result;
the source 100M-point base was untouched. Raw samples, results, status, source
and binary provenance, and device evidence remain with `artifacts.sha256`.

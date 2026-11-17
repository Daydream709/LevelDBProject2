# Aborted 4-reader probe: disk reserve guard

This initial latest-source 4-reader invocation began the 60-second mixed phase
from the verified 100M-point base but used a 20 GiB runtime free-space reserve.
The supervisor stopped it after 10.53 seconds when sampled free space reached
21,460,324,352 bytes, 14,512,128 bytes below the binary 20 GiB reserve. The
engine had emitted `ENGINE_READY` and `MIXED_START`; there was no `MIXED_STOP`,
drain, reopen or `VERIFY_DONE`. It is not a completed performance or recovery
trial.

The guard exited -9 with reason `disk free below guard`. Sampled engine HWM was
7,876 KiB. Raw per-thread latency fragments, samples, status, source/binary
provenance and device evidence are retained. The generated unverified database
clone was removed; the 100M-point base is unchanged. The successful repeat
used a 10 GiB runtime reserve after starting above the 20 GiB free-space
requirement; see the adjacent `r4-10g-reserve` report.

The filesystem is ext4 on Amazon EBS NVMe and is treated as SSD-equivalent per
user direction. The 3,000-IOPS figure is user-reported; AWS-side telemetry was
not collected.

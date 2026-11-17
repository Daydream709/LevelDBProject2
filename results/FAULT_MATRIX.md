# Fault-injection coverage matrix

Status as of 2026-11-16. All SIGKILL cases below kill the database process on
the current Amazon EBS-backed ext4 host; they do not simulate a host reset or
physical power loss. Recovery checks read the logical dataset and, where
applicable, perform a later write/checkpoint/reopen cycle.

## Phase coverage

| Required phase | Test points and evidence | Result |
| --- | --- | --- |
| WAL record before, during and after append | `wal_before_write`, `wal_middle_write`, `wal_after_write`; [WAL fault test](../tests/wal_fault_test.cpp), [run log](wal-fault-test-2026-11-16.log) | Covered in repeated process-kill runs. A partial WAL tail is discarded; complete records are recovered according to the sync boundary. |
| WAL sync before, failed sync and after sync | `wal_before_sync`, `TSDB_TEST_FDATASYNC_ERROR` returning `EIO`, `wal_after_sync`; the sync-error case is in [storage error test](../tests/storage_error_test.cpp) | Covered. The direct `fdatasync` error is synthetic; it verifies the returned-error path, not a device that actually loses or misreports writes. |
| Cross-shard preparation and installation | WAL fault points bracket prepared transactions; `install_before_shards` kills after sync but before in-memory install, and `install_after_shard` kills after one install worker finishes a shard. The transaction spans three series. | Covered; recovery must replay the full committed batch even if memory installation had not started or was partial. |
| Successful write return boundary | `after_install` kills before the write call returns; 10 acknowledged-write cases kill only after the caller receives success. | Both sides covered and checked after reopen. |
| Memory generation freeze | `checkpoint_before_freeze` and `checkpoint_after_freeze`; [checkpoint fault test](../tests/checkpoint_fault_test.cpp), [run log](checkpoint-fault-test-2026-11-16.log) | Both sides covered, then recovery and subsequent writes are verified. |
| Segment data, checksums, sync and rename | `checkpoint_segment_data`, before/after segment `fsync`, before/after segment rename; levels and expiration suites also exercise append and merge modes. `storage_error_test` injects ENOSPC after a partial segment data write and during positional index output. | Covered at the named process-kill points and targeted write-error boundaries. The checksum is validated during recovery; no separate kill is placed inside the checksum calculation itself. |
| Manifest write, sync and install | Short successful writes (7 bytes per syscall) traverse Manifest output; checkpoint kills bracket Manifest sync, rename and directory sync. | Covered for short writes and publication boundaries. ENOSPC specifically during Manifest output is not yet a separate case. |
| Compaction replacement and old-file deletion | [Current levels log](levels-fault-test-2026-11-16.log): 44 cases across 11 publication/rotation/GC stages, two merge modes and two repeats. [Current expiration log](expiration-fault-test-2026-11-16.log): 33 cases across the same stages and three repeats. [Current rotation log](wal-rotate-fault-test-2026-11-16.log): 50 cases across rotation and cleanup stages. | Covered with reopen, full point checks, further writes, and another checkpoint. |
| Expiration boundary and WAL deletion | WAL fault test runs the six WAL/sync/install phases against expiration commits; rotation tests stop before/after WAL replacement. | Covered at these boundary points. |
| Recovery interrupted again | Checkpoint recovery is killed and restarted five consecutive times before a final verified open. | Covered. |
| Disk-full / short-write / I/O error | [storage-error run log](storage-error-test-2026-11-16.log): 7-byte short writes across ordinary and positional output; partial WAL ENOSPC; partial checkpoint data ENOSPC; partial checkpoint index ENOSPC; synthetic WAL `fdatasync` EIO. Existing fault suites also inject errors at WAL, checkpoint, rotation and budget boundaries. | Targeted injected coverage is present. ENOSPC is returned by the test syscall wrapper, not caused by filling the EBS volume; this does not exercise filesystem-wide exhaustion or ENOSPC during every metadata operation. |

## Case totals and reproduction

- WAL append/install, acknowledged writes and expiration: 96 SIGKILL cases
  (80 append/install cases, 10 acknowledged writes, 6 expiration cases).
- Checkpoint freeze/publication and interrupted recovery: 70 cases
  (65 publication/freeze cases and 5 repeated recovery interruptions).
- Leveled append/merge: 44 cases.
- Expiration rewrite: 33 cases.
- Grouped WAL: 30 cases.
- WAL rotation and segment cleanup: 50 cases.

The suites above total **323 process-kill cases**, not counting other targeted
concurrency tests or injected I/O errors. All six count-bearing suites were
rerun against the current source on 2026-11-16; logs are linked above and include
[group WAL](group-fault-test-2026-11-16.log), [WAL append/install](wal-fault-test-2026-11-16.log),
[checkpoint](checkpoint-fault-test-2026-11-16.log), and
[storage errors](storage-error-test-2026-11-16.log).

Reproduce current-source suites with:

```sh
bash scripts/fault-test.sh
bash scripts/checkpoint-fault-test.sh
bash scripts/levels-fault-test.sh
bash scripts/expiration-fault-test.sh
bash scripts/group-fault-test.sh
bash scripts/wal-rotate-test.sh
bash scripts/storage-error-test.sh
```

## Remaining limits

- No physical power-loss test has been run. SIGKILL leaves the host kernel and
  its page cache running, so it cannot establish power-failure durability.
- The ENOSPC cases return `ENOSPC` from a test-only wrapper after a chosen byte
  count. They do not fill a filesystem or verify recovery when unrelated
  metadata writes also fail.
- Manifest-output ENOSPC, short writes during every file operation, all
  filesystems, and every combination of concurrent readers, writers and
  maintenance are not covered.
- The EBS volume is the user-approved SSD-equivalent environment for this goal
  (3,000 IOPS as reported by the user). It remains EBS; no AWS service-side IOPS
  or latency telemetry was sampled for these fault tests.

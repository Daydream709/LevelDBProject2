# CMake target coverage audit

This report checks whether every C++ source under `tests/` and `bench/` is
referenced by `CMakeLists.txt`. The host uses the SSD-equivalent EBS setup
requested by the user; the volume was reported as 3,000 IOPS. The device is
still Amazon EBS NVMe on ext4, and no AWS-side IOPS or latency telemetry was
collected.

## Results

- All 34 test sources and all 14 benchmark sources are mapped by CMake.
- The four previously missing targets (`mixed_io_failure_test`,
  `aggregate_bench`, `maintenance_backlog`, and `make_soak_fixture`) plus the
  new `concurrent_aggregate_memory` benchmark were compiled directly with g++
  9.3.0 using the recorded commands in
  `environment.json`. Their resulting binaries and hashes are in `provenance/`
  and `environment.json`.
- The current-source small mixed-load EIO control also ran to completion:
  after the injected WAL sync error, four writers and sixteen readers ran for
  60 seconds. It completed 4,717,765 scan/aggregate queries with zero read
  errors; post-failure query p99 was 0.621 ms. Reopen recovered 212 points from
  a 5,844-byte WAL in 2.4 ms. Detailed counts and raw query latencies are in
  `mixed-io-failure-control-run/result.json` and
  `mixed-io-failure-control-run/query-latency.f64le`. This is a small software
  fault-injection control, not a physical EBS I/O failure test.
- The new 16-query aggregate memory benchmark passed three current-source
  repeats on the retained six-segment 100M-point base. Each query covered 1,000
  series across all six segments; all 160,000 rows per repeat passed
  verification. Process peak RSS was 100,752–100,864 KiB, and query accounting
  returned to baseline. Full details and raw records are in the [concurrent aggregate
  report](../concurrent-aggregate-memory-100m-2026-11-16/README.md).
- `python3 scripts/check-cmake-coverage.py` provides a repeatable source
  inventory check.
- A CMake configure/build/CTest run was not possible: the installed CMake 3.16.3
  executable has no matching `cmake-data` modules. Configure fails before it
  reads this project's `CMakeLists.txt`. Downloading the missing package also
  failed because the Ubuntu package mirror could not be resolved. See
  `configure.log` and `cmake-data-download.log`.

Direct compilation of these five targets does not substitute for a full CMake
configure/build or CTest run. The CMake inventory check is not a course
acceptance result; the goal remains active.

## Reproduction

From the repository root:

```sh
python3 scripts/check-cmake-coverage.py
cmake -S . -B /tmp/cmake-tsdb-configure-2026-11-16
```

The second command succeeds only on a host with the matching CMake modules
installed. The direct compile commands and source/binary SHA-256 values are
preserved in `environment.json`.

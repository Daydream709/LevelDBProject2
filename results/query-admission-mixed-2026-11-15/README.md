# Query admission: small mixed-load comparison

Three runs per version were interleaved in order old/new, new/old, old/new.
`old.jsonl` and `new.jsonl` contain full samples; `sha256.txt` and `provenance/`
preserve inputs. The previous engine is the source snapshot used for the
4M-buffer 100M-point soak; it has no query-admission limits. Both versions use
the same current mixed benchmark, compiled independently against their own
headers. Builds were executed with g++ -std=c++17 -O2 -pthread. Each command was
`env -u TSDB_BENCH_SERIALIZE_DISK BINARY build/admission-MODE-ROUND`.

The benchmark uses 100,000 preloaded points and 10,000 series, four synchronous
writers and sixteen Scan/COUNT readers with background expiration and checkpoint;
it reopens and checks 93,200 surviving points. It uses a separate engine process
pinned to four CPUs, and the driver is separate. Each run has 200 writes, 80
scans and 80 counts. Query latency combines short and long queries. See
[../MIXED.md](../MIXED.md) for detailed workload and environment constraints.

| Metric | Before admission: median (range) | With admission: median (range) |
| --- | ---: | ---: |
| Foreground | 0.519 s (0.489–0.523) | 0.511 s (0.495–0.513) |
| Including drain | 0.644 s (0.614–0.648) | 0.635 s (0.619–0.636) |
| Write p99 | 43.21 ms (37.65–54.29) | 45.04 ms (43.66–45.11) |
| Scan p99 | 78.56 ms (77.80–123.77) | 85.89 ms (68.87–93.14) |
| COUNT p99 | 80.37 ms (67.24–102.63) | 78.95 ms (77.55–82.29) |
| Engine peak RSS | 16,176 KiB (13,764–16,272) | 15,996 KiB (13,880–16,008) |

These short, noisy runs show no clear foreground regression in this workload;
they do not establish absence of overhead or bound worst-case multi-segment
admission, 100M-point performance, or RSS. Results are from EBS, not local SSD.

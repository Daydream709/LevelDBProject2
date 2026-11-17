#!/usr/bin/env python3
"""Summarize completed soak operations and per-thread completion gaps.

Run after the driver closes its latency files. Input records are little-endian
(start seconds, latency milliseconds); the measurement window begins at zero.
Operations ending after the window are excluded from percentiles and counts,
but their absence contributes to the final completion gap.
"""
import argparse
import json
import math
import pathlib
import struct


def analyze(directory, duration):
    if not math.isfinite(duration) or duration <= 0:
        raise ValueError('duration must be finite and positive')
    groups = {name: [] for name in ('write', 'scan_short', 'scan_long', 'count_short', 'count_long')}
    threads = []
    for i in range(20):
        raw = (directory / f'latency-{i}.f64le').read_bytes()
        if len(raw) % 16:
            raise ValueError(f'truncated latency file {i}')
        group = 'write' if i < 4 else ('count' if i % 2 else 'scan') + ('_short' if i % 4 < 2 else '_long')
        previous_start = -1.0
        previous_completion = 0.0
        largest_gap = 0.0
        gap_from = 0.0
        counts = [0] * math.ceil(duration / 60)
        for started, ms in struct.iter_unpack('<dd', raw):
            if not math.isfinite(started) or not math.isfinite(ms) or started < previous_start or started < 0 or ms < 0:
                raise ValueError(f'invalid latency record in file {i}')
            previous_start = started
            completed = started + ms / 1000
            if completed > duration:
                continue
            if completed < previous_completion:
                raise ValueError(f'out-of-order completion in file {i}')
            gap = completed - previous_completion
            if gap > largest_gap:
                largest_gap, gap_from = gap, previous_completion
            previous_completion = completed
            counts[min(int(completed // 60), len(counts) - 1)] += 1
            groups[group].append(ms)
        if duration - previous_completion > largest_gap:
            largest_gap, gap_from = duration - previous_completion, previous_completion
        threads.append({'thread': i, 'group': group, 'completed': sum(counts),
                        'completed_by_minute': counts, 'longest_completion_gap_seconds': largest_gap,
                        'gap_start_seconds': gap_from})
    summaries = {}
    for name, values in groups.items():
        values.sort()
        summary = {'samples': len(values)}
        if values:
            for p in (50, 95, 99, 99.9):
                summary[f'p{p}_ms'] = values[int((len(values) - 1) * p / 100)]
            summary['max_ms'] = values[-1]
        summaries[name] = summary
    return {'window_seconds': duration, 'groups': summaries, 'threads': threads}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=pathlib.Path)
    parser.add_argument('--seconds', type=float, required=True)
    args = parser.parse_args()
    print(json.dumps(analyze(args.directory, args.seconds), indent=2, allow_nan=False))


if __name__ == '__main__':
    main()

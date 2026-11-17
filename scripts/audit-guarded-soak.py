#!/usr/bin/env python3
"""Rebuild a guarded-soak status from preserved result, event, and sample files."""
import argparse
import json
from pathlib import Path


REQUIRED_EVENTS = {
    'ENGINE_READY', 'MIXED_START', 'MIXED_STOP', 'DRAIN_DONE',
    'RECOVERY_READY', 'VERIFY_DONE',
}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('run_dir', type=Path)
    parser.add_argument('--engine-exit-code', type=int, default=0,
                        help='observed exit code of the soak benchmark process')
    parser.add_argument('--supervisor-exit-code', type=int,
                        help='optional exit code of guarded-soak.py itself')
    parser.add_argument('--write', action='store_true', help='write status.json')
    args = parser.parse_args()
    run = args.run_dir.resolve()
    env = json.loads((run / 'environment.json').read_text())
    result = json.loads((run / 'result.jsonl').read_text())
    events = [line.split(' ', 1)[0] for line in (run / 'events.log').read_text().splitlines()]
    observed_events = sorted(REQUIRED_EVENTS.intersection(events))

    sample_count = 0
    peak_rss = peak_hwm = peak_disk = peak_wal = 0
    min_free = env['free_bytes_at_start']
    elapsed = 0.0
    observed_cpus = set()
    with (run / 'samples.jsonl').open() as samples:
        for line in samples:
            row = json.loads(line)
            sample_count += 1
            elapsed = max(elapsed, row.get('elapsed_s', 0.0))
            peak_disk = max(peak_disk, row.get('disk_bytes', 0))
            peak_wal = max(peak_wal, row.get('wal_bytes', 0))
            min_free = min(min_free, row.get('free_bytes', min_free))
            for child in row.get('children', []):
                peak_rss = max(peak_rss, child.get('rss_kib', 0))
                peak_hwm = max(peak_hwm, child.get('hwm_kib', 0))
                if child.get('cpus'):
                    observed_cpus.add(child['cpus'])

    limit_kib = env['rss_guard_mib'] * 1024
    recovery_limit = env.get('recovery_seconds', 60)
    cpu_set = set(env['engine_target_cpus'])
    observed_cpu_match = bool(observed_cpus) and all(
        _parse_cpus(mask) == cpu_set for mask in observed_cpus)
    checks = {
        'mixed_duration': result.get('mixed_seconds', 0) >= env['duration_s'],
        'four_writers': result.get('writers') == 4,
        'reader_count': result.get('readers') == env['readers'],
        'shared_reader_count': result.get('shared_reader_count') == env.get('shared_reader_count', 0),
        'writer_records': len(result.get('writer_successes', [])) == 4 and all(result.get('writer_successes', [])),
        'query_records': len(result.get('query_counts', [])) == env['readers'] and all(result.get('query_counts', [])),
        'checkpoint_overlap': result.get('writes_during_checkpoint', 0) > 0 and result.get('queries_during_checkpoint', 0) > 0,
        'recovery_within_limit': result.get('recovery_wall_seconds', float('inf')) <= recovery_limit,
        'engine_memory_guard': result.get('engine_peak_rss_kib', float('inf')) < limit_kib and result.get('recovery_peak_rss_kib', float('inf')) < limit_kib and peak_hwm < limit_kib,
        'cpu_affinity': observed_cpu_match and result.get('cpus') == ','.join(map(str, sorted(cpu_set))),
        'sampled_disk_reserve': min_free >= env['disk_reserve_gib'] * 1024**3,
        'required_events': set(observed_events) == REQUIRED_EVENTS,
        'shared_series_work': not env.get('shared_series') or (result.get('shared_series') is True and result.get('shared_series_queries', 0) > 0),
        'samples_present': sample_count > 0,
        'engine_exit_code': args.engine_exit_code == 0,
    }
    success = all(checks.values())
    status = {
        'success': success,
        'course_acceptance': False,
        'reason': None if success else 'reconstructed completion audit did not pass; inspect audit_checks',
        'exit_code': args.engine_exit_code,
        'supervisor_exit_code': args.supervisor_exit_code,
        'events_observed': observed_events,
        'event_elapsed_times_available': False,
        'elapsed_wall_s_from_last_sample': elapsed,
        'sample_count': sample_count,
        'sampled_peak_rss_kib': peak_rss,
        'sampled_peak_hwm_kib': peak_hwm,
        'sampled_peak_logical_disk_bytes': peak_disk,
        'sampled_peak_wal_bytes': peak_wal,
        'min_free_bytes': min_free,
        'sampled_cpu_sets': sorted(observed_cpus),
        'audit_checks': checks,
        'audit_method': 'reconstructed from preserved result.jsonl, events.log, and samples.jsonl after the original supervisor was interrupted during latency postprocessing',
        'limits': 'sampled peaks may miss transients; SIGKILL is not power loss; storage type and full course acceptance require independent verification',
    }
    if args.write:
        (run / 'status.json').write_text(json.dumps(status, indent=2, sort_keys=True) + '\n')
    print(json.dumps(status, indent=2, sort_keys=True))
    return 0 if success else 1


def _parse_cpus(mask):
    values = set()
    for part in mask.split(','):
        ends = [int(item) for item in part.split('-')]
        values.update(range(ends[0], ends[-1] + 1))
    return values


if __name__ == '__main__':
    raise SystemExit(main())

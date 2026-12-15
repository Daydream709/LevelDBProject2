#!/usr/bin/env python3
"""Run the mixed WAL EIO probe against a hard-link clone of a retained 100M DB."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import time


def atomic_json(path, value):
    tmp = path.with_suffix(path.suffix + '.tmp')
    tmp.write_text(json.dumps(value, indent=2, sort_keys=True) + '\n')
    os.replace(tmp, path)


def proc_status(pid):
    try:
        values = {}
        for line in Path(f'/proc/{pid}/status').read_text().splitlines():
            if ':' not in line:
                continue
            name, value = line.split(':', 1)
            if name in ('VmRSS', 'VmHWM', 'Cpus_allowed_list'):
                values[name] = value.strip()
        return values
    except FileNotFoundError:
        return None


def logical_size(path):
    total = 0
    for entry in path.iterdir():
        if entry.is_file():
            total += entry.stat().st_size
    return total


def write_artifact_hashes(output, base):
    manifest_path = output / 'artifact-sha256.json'
    hashes, shared_segments = {}, []
    for path in sorted(p for p in output.rglob('*') if p.is_file()):
        rel = path.relative_to(output).as_posix()
        if path == manifest_path:
            continue
        base_segment = base / path.name
        if rel.startswith('database/SEG7-') and base_segment.is_file() and os.path.samefile(path, base_segment):
            shared_segments.append({'path': rel, 'source': str(base_segment), 'bytes': path.stat().st_size})
            continue
        digest = hashlib.sha256()
        with path.open('rb') as stream:
            for block in iter(lambda: stream.read(1024 * 1024), b''):
                digest.update(block)
        hashes[rel] = digest.hexdigest()
    atomic_json(manifest_path, {
        'sha256': hashes,
        'shared_base_segment_hardlinks_not_rehashed': shared_segments,
    })


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--base', required=True)
    ap.add_argument('--output', required=True)
    ap.add_argument('--rss-limit-mib', type=int, default=480)
    ap.add_argument('--min-free-gib', type=int, default=10)
    ap.add_argument('--timeout-seconds', type=int, default=600)
    args = ap.parse_args()
    if sys.byteorder != 'little' or args.timeout_seconds < 120:
        ap.error('little-endian host and timeout of at least 120 seconds required')

    base = Path(args.base).resolve()
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    provenance = output / 'provenance'
    provenance.mkdir()
    allowed = sorted(os.sched_getaffinity(0))
    mem_total = int(next(line.split()[1] for line in Path('/proc/meminfo').read_text().splitlines()
                         if line.startswith('MemTotal:')))
    free_start = shutil.disk_usage(output).free
    env = {
        'base': str(base), 'base_timestamps': 10000, 'profile': 'mixed_wal_eio_100m',
        'duration_after_first_error_s': 60, 'writers': 4, 'readers': 16,
        'reader_series': 1000, 'reader_range': [9900, 10000],
        'fault': 'fdatasync returns EIO from call 12 onward; injection returns before real fdatasync',
        'engine_cpus': allowed[:4], 'driver_and_engine_share_process': True,
        'mem_total_kib': mem_total, 'free_bytes_at_start': free_start,
        'rss_guard_mib': args.rss_limit_mib, 'disk_reserve_gib': args.min_free_gib,
        'disk_type': 'Amazon EBS NVMe on ext4; SSD-equivalent per user direction',
        'user_reported_iops': 3000, 'aws_service_iops_latency_telemetry_collected': False,
        'process_killed': False, 'reopen_after_failed_engine_close': True,
    }
    atomic_json(output / 'environment.json', env)
    if len(allowed) < 4 or mem_total < 8 * 1024 * 1024 or free_start < 20 * 1024**3:
        atomic_json(output / 'status.json', {'success': False, 'course_acceptance': False,
                                              'reason': 'preflight CPU, memory, or 20 GiB free-disk gate failed'})
        return 1

    spec = importlib.util.spec_from_file_location('guarded_soak', 'scripts/guarded-soak.py')
    guarded = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(guarded)
    try:
        env['base_checkpoint_version'] = guarded.validate_base(base, 10000)
        atomic_json(output / 'environment.json', env)
        database = output / 'database'
        guarded.clone_db(base, database)
    except Exception as exc:
        atomic_json(output / 'status.json', {'success': False, 'course_acceptance': False,
                                              'reason': f'base validation or clone failed: {exc}'})
        return 1

    binary = Path('build/mixed_io_failure_100m').resolve()
    test_source = Path('tests/mixed_io_failure_test.cpp')
    compile_command = ['g++', '-std=c++17', '-g', '-O2', '-Wall', '-Wextra', '-pthread',
                       '-DTSDB_FAULT_INJECTION', '-Iinclude', *map(str, sorted(Path('src').glob('*.cpp'))), str(test_source),
                       '-o', str(binary)]
    (output / 'compile.txt').write_text(' '.join(compile_command) + '\n')
    compiled = subprocess.run(compile_command, text=True, capture_output=True)
    (output / 'compile.stdout').write_text(compiled.stdout)
    (output / 'compile.stderr').write_text(compiled.stderr)
    if compiled.returncode:
        atomic_json(output / 'status.json', {'success': False, 'course_acceptance': False,
                                              'phase': 'compile', 'exit_code': compiled.returncode})
        return 1

    copied_sources = [*sorted(Path('src').glob('*.cpp')), *sorted(Path('src').glob('*.hpp')), Path('include/tsdb/db.hpp'), test_source,
                      Path(__file__), Path('scripts/guarded-soak.py'),
                      Path('scripts/injection-test-env.py')]
    shutil.copytree(Path("src"), provenance / "repro" / "src")
    shutil.copytree(Path("include"), provenance / "repro" / "include")
    source_hashes = {}
    for path in copied_sources:
        source_hashes[str(path)] = hashlib.sha256(path.read_bytes()).hexdigest()
        shutil.copyfile(path, provenance / path.name)
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    source_hashes[str(binary)] = binary_hash
    shutil.copyfile(binary, provenance / binary.name)
    atomic_json(provenance / 'sha256.json', source_hashes)
    (provenance / 'compile.txt').write_text((output / 'compile.txt').read_text())
    (output / 'environment.json').write_text(json.dumps(env, indent=2, sort_keys=True) + '\n')

    subprocess.run([sys.executable, 'scripts/injection-test-env.py', str(output),
                    'mixed_wal_sync_eio_100m'], check=True)
    machine_env = json.loads((output / 'environment.json').read_text())
    machine_env.update({'base': str(base), 'base_checkpoint_version': env['base_checkpoint_version'],
                        'duration_after_first_error_s': 60, 'writers': 4, 'readers': 16,
                        'reader_series': 1000, 'reader_range': [9900, 10000],
                        'fault': env['fault'], 'rss_guard_mib': args.rss_limit_mib,
                        'disk_reserve_gib': args.min_free_gib, 'free_bytes_at_start': free_start})
    atomic_json(output / 'environment.json', machine_env)
    cmd = [str(binary), str(output), str(database)]
    started = time.monotonic()
    reason = None
    peak_rss = peak_hwm = peak_disk = peak_wal = 0
    min_free = free_start
    observed_cpus = set()
    with (output / 'run.log').open('w') as run_log, (output / 'samples.jsonl').open('w') as sample_file:
        proc = subprocess.Popen(cmd, stdout=run_log, stderr=subprocess.STDOUT,
                                start_new_session=True,
                                preexec_fn=lambda: os.sched_setaffinity(0, set(allowed[:4])))
        while proc.poll() is None:
            now = time.monotonic()
            stat = proc_status(proc.pid)
            if stat:
                try:
                    rss = int(stat.get('VmRSS', '0').split()[0])
                    hwm = int(stat.get('VmHWM', '0').split()[0])
                except (ValueError, IndexError):
                    reason = 'invalid process RSS sample'
                    break
                peak_rss = max(peak_rss, rss)
                peak_hwm = max(peak_hwm, hwm)
                cpuset = stat.get('Cpus_allowed_list')
                if cpuset:
                    observed_cpus.add(cpuset)
                    if guarded.cpus(cpuset) != set(allowed[:4]):
                        reason = f'CPU affinity mismatch: {cpuset}'
                        break
            try:
                disk = logical_size(database)
                wal = (database / 'WAL').stat().st_size
                free = shutil.disk_usage(output).free
            except OSError as exc:
                reason = f'disk sampling error: {exc}'
                break
            peak_disk = max(peak_disk, disk)
            peak_wal = max(peak_wal, wal)
            min_free = min(min_free, free)
            sample_file.write(json.dumps({'elapsed_s': round(now - started, 3),
                                          'pid': proc.pid, 'rss_kib': rss if stat else None,
                                          'hwm_kib': hwm if stat else None,
                                          'cpus': cpuset if stat else None,
                                          'logical_database_bytes': disk, 'wal_bytes': wal,
                                          'free_bytes': free}) + '\n')
            sample_file.flush()
            if peak_hwm >= args.rss_limit_mib * 1024:
                reason = 'process VmHWM reached guard'
            elif free < args.min_free_gib * 1024**3:
                reason = 'disk free below guard'
            elif now - started > args.timeout_seconds:
                reason = 'probe exceeded wall-time guard'
            if reason:
                break
            time.sleep(0.5)
        if reason:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        exit_code = proc.wait()

    result = None
    try:
        result = json.loads((output / 'result.json').read_text())
    except Exception as exc:
        if reason is None:
            reason = f'result file validation failed: {exc}'
    success = (reason is None and exit_code == 0 and result is not None and
               result.get('writers') == 4 and result.get('readers') == 16 and
               result.get('read_errors') == 0 and result.get('scan_queries', 0) > 0 and
               result.get('aggregate_queries', 0) > 0 and
               result.get('post_failure_query_latency_samples', 0) > 0 and
               result.get('recovery_wal_bytes', 0) > 0 and
               result.get('verified_base_points') == 100000000 and
               result.get('recovery_replayed_points', 0) >= result.get('successful_write_transactions', 0) * 8)
    if not success and reason is None:
        reason = 'completion audit did not pass; inspect result.json and run.log'
    summary = {
        'success': success, 'course_acceptance': False, 'reason': reason,
        'exit_code': exit_code, 'elapsed_wall_s': time.monotonic() - started,
        'sample_count': sum(1 for _ in (output / 'samples.jsonl').open()),
        'sampled_peak_rss_kib': peak_rss, 'sampled_peak_hwm_kib': peak_hwm,
        'sampled_peak_logical_database_bytes': peak_disk, 'sampled_peak_wal_bytes': peak_wal,
        'min_free_bytes': min_free, 'sampled_cpu_sets': sorted(observed_cpus),
        'limits': 'the EIO is injected before real fdatasync; one process hosts engine and clients; the failed engine is closed normally before reopen',
    }
    atomic_json(output / 'status.json', summary)
    write_artifact_hashes(output, base)
    print(json.dumps(summary, sort_keys=True), flush=True)
    return 0 if success else 1


if __name__ == '__main__':
    sys.exit(main())

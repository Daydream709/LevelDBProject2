#!/usr/bin/env python3
"""Measure old-segment retention while a snapshot cursor crosses expiration."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import signal
import shutil
import subprocess
import sys
import time


def atomic_json(path, value):
    temporary = path.with_suffix(path.suffix + '.tmp')
    temporary.write_text(json.dumps(value, indent=2, sort_keys=True) + '\n')
    os.replace(temporary, path)


def sync_directory(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def load_soak_helpers():
    path = Path(__file__).with_name('guarded-soak.py')
    spec = importlib.util.spec_from_file_location('guarded_soak_helpers', path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def clone_database(source, target):
    target.mkdir()
    names = {entry.name for entry in source.iterdir()}
    if not {'IDENTITY', 'MANIFEST', 'WAL'} <= names or not any(n.startswith('SEG6-') for n in names):
        raise RuntimeError('source missing DB files')
    for entry in source.iterdir():
        if entry.name == 'LOCK':
            continue
        if entry.is_symlink() or not entry.is_file():
            raise RuntimeError('unexpected source entry: ' + entry.name)
        destination = target / entry.name
        shutil.copyfile(entry, destination)
        with destination.open('rb') as copied:
            os.fsync(copied.fileno())
    (target / 'LOCK').touch(exist_ok=False)
    sync_directory(target)
    sync_directory(target.parent)


def process_status(pid):
    try:
        fields = {}
        for line in Path(f'/proc/{pid}/status').read_text().splitlines():
            if ':' in line:
                key, value = line.split(':', 1)
                if key in ('VmRSS', 'VmHWM', 'Cpus_allowed_list'):
                    fields[key] = value.strip()
        return fields
    except FileNotFoundError:
        return None


def directory_bytes(path):
    total = 0
    try:
        with os.scandir(path) as entries:
            for entry in entries:
                try:
                    if entry.is_file(follow_symlinks=False):
                        total += entry.stat(follow_symlinks=False).st_size
                except FileNotFoundError:
                    pass
    except FileNotFoundError:
        pass
    return total


def device_evidence(output):
    findmnt = subprocess.run(['findmnt', '-T', str(output), '--output', 'SOURCE,TARGET,FSTYPE,OPTIONS'],
                             check=True, text=True, capture_output=True).stdout
    lsblk = subprocess.run(['lsblk', '-o', 'NAME,TYPE,MODEL,TRAN,SIZE,MOUNTPOINT'],
                           check=True, text=True, capture_output=True).stdout
    model = Path('/sys/block/nvme0n1/device/model').read_text().strip()
    rotational = Path('/sys/block/nvme0n1/queue/rotational').read_text().strip()
    text = (f'findmnt -T {output}:\n{findmnt}\nlsblk:\n{lsblk}\n'
            f'/sys/block/nvme0n1/device/model: {model}\n'
            f'/sys/block/nvme0n1/queue/rotational: {rotational}\n\n'
            'The user reports 3,000 provisioned IOPS. AWS-side IOPS and latency '
            'telemetry were not sampled. Per user direction this EBS is treated '
            'as SSD-equivalent for continued goal work; the device remains EBS.\n')
    (output / 'disk-device.txt').write_text(text)


def main():
    project_root = Path(__file__).resolve().parents[1]
    os.chdir(project_root)
    parser = argparse.ArgumentParser()
    parser.add_argument('--base', required=True)
    parser.add_argument('--output', required=True)
    parser.add_argument('--base-timestamps', type=int, default=10000)
    parser.add_argument('--rss-limit-mib', type=int, default=512)
    parser.add_argument('--min-free-gib', type=int, default=10)
    parser.add_argument('--preflight-free-gib', type=int, default=20)
    parser.add_argument('--timeout-seconds', type=int, default=1800)
    parser.add_argument('--cursor-count', type=int, default=1)
    parser.add_argument('--active-reads-during-maintenance', action='store_true')
    parser.add_argument('--active-writes-during-maintenance', action='store_true')
    args = parser.parse_args()
    source = Path(args.base).resolve()
    output = Path(args.output).resolve()
    if (args.base_timestamps < 2 or args.timeout_seconds < 1 or
            args.cursor_count < 1 or args.cursor_count > 16 or
            (args.active_writes_during_maintenance and
             not args.active_reads_during_maintenance)):
        parser.error('invalid timestamp, timeout, cursor count, or active write/read combination')
    output.mkdir(parents=True, exist_ok=False)
    provenance = output / 'provenance'
    provenance.mkdir()

    helpers = load_soak_helpers()
    allowed = sorted(os.sched_getaffinity(0))
    total_kib = int(next(line.split()[1] for line in Path('/proc/meminfo').read_text().splitlines()
                         if line.startswith('MemTotal:')))
    free_before = shutil.disk_usage(output).free
    environment = {
        'source': str(source), 'base_timestamps': args.base_timestamps,
        'base_points': args.base_timestamps * 10000, 'deep_copy_segments': True,
        'engine_target_cpus': allowed[:4], 'host_cpus': allowed,
        'mem_total_kib': total_kib, 'free_bytes_before_clone': free_before,
        'rss_limit_mib': args.rss_limit_mib,
        'preflight_free_gib': args.preflight_free_gib,
        'disk_reserve_gib': args.min_free_gib,
        'timeout_seconds': args.timeout_seconds,
        'cursor_count': args.cursor_count,
        'active_reads_during_maintenance': args.active_reads_during_maintenance,
        'active_writes_during_maintenance': args.active_writes_during_maintenance,
        'provisioned_iops_user_reported': 3000,
        'storage_treatment': 'SSD-equivalent for continued goal work per user direction; device remains EBS',
        'actual_volume_iops_sampled': False,
        'actual_volume_latency_sampled': False,
        'sigkill_not_power_loss': True
    }
    atomic_json(output / 'environment.json', environment)
    if len(allowed) < 4 or total_kib < 8 * 1024 * 1024 or free_before < args.preflight_free_gib * 1024**3:
        atomic_json(output / 'status.json', {'success': False, 'reason': 'preflight CPU, memory or disk failure'})
        return 1

    helper_path = Path(__file__).with_name('guarded-soak.py')
    sources = [*sorted(Path('src').glob('*.cpp')), *sorted(Path('src').glob('*.hpp')), Path('include/tsdb/db.hpp'),
               Path('bench/pinned_cursor_bench.cpp'), Path(__file__), helper_path]
    for source_file in sources:
        shutil.copyfile(source_file, provenance / source_file.name)
    build = Path('build/pinned_cursor_bench')
    build.parent.mkdir(exist_ok=True)
    compile_command = ['g++', '-std=c++17', '-O2', '-pthread', '-Iinclude',
                       *map(str, sorted(Path('src').glob('*.cpp'))), 'bench/pinned_cursor_bench.cpp', '-o', str(build)]
    compiled = subprocess.run(compile_command, text=True, capture_output=True)
    (output / 'compile.stdout').write_text(compiled.stdout)
    (output / 'compile.stderr').write_text(compiled.stderr)
    if compiled.returncode:
        atomic_json(output / 'status.json', {'success': False, 'reason': 'compile failed',
                                             'compile_exit_code': compiled.returncode})
        return 1
    shutil.copytree(Path("src"), provenance / "repro" / "src")
    shutil.copytree(Path("include"), provenance / "repro" / "include")
    hashes = {}
    for source_file in sources:
        hashes[str(source_file)] = hashlib.sha256(source_file.read_bytes()).hexdigest()
    hashes[str(build)] = hashlib.sha256(build.read_bytes()).hexdigest()
    atomic_json(provenance / 'sha256.json', hashes)

    try:
        environment['base_checkpoint_version'] = helpers.validate_base(source, args.base_timestamps)
        atomic_json(output / 'environment.json', environment)
        clone_start = time.monotonic()
        clone_database(source, output / 'database')
        environment['clone_seconds'] = time.monotonic() - clone_start
        environment['free_bytes_after_clone'] = shutil.disk_usage(output).free
        atomic_json(output / 'environment.json', environment)
    except Exception as error:
        atomic_json(output / 'status.json', {'success': False, 'reason': f'clone failed: {error}'})
        return 1

    command = [str(build.resolve()), str((output / 'database').resolve()),
               str(args.base_timestamps), str(args.cursor_count),
               '1' if args.active_reads_during_maintenance else '0',
               '1' if args.active_writes_during_maintenance else '0']
    start = time.monotonic()
    reason = None
    peak_rss = peak_hwm = peak_directory = peak_wal = 0
    minimum_free = shutil.disk_usage(output).free
    sampled_cpu_sets = set()
    sample_count = 0
    with (output / 'result.jsonl').open('w') as stdout, (output / 'engine.stderr').open('w') as stderr, (output / 'samples.jsonl').open('w') as samples:
        process = subprocess.Popen(command, stdout=stdout, stderr=stderr, start_new_session=True)
        while process.poll() is None:
            now = time.monotonic()
            fields = process_status(process.pid)
            sample = {'elapsed_s': round(now - start, 3), 'process': fields}
            if fields:
                try:
                    rss = int(fields.get('VmRSS', '0').split()[0])
                    hwm = int(fields.get('VmHWM', '0').split()[0])
                except (ValueError, IndexError):
                    reason = 'invalid RSS sample'
                    break
                peak_rss = max(peak_rss, rss)
                peak_hwm = max(peak_hwm, hwm)
                cpus = fields.get('Cpus_allowed_list')
                if cpus:
                    if helpers.cpus(cpus) == set(allowed[:4]):
                        sampled_cpu_sets.add(cpus)
                    elif now - start >= 1.0:
                        reason = f'CPU affinity mismatch: {cpus}'
                wal_path = output / 'database' / 'WAL'
                wal_bytes = wal_path.stat().st_size if wal_path.exists() else 0
                db_bytes = directory_bytes(output / 'database')
                free = shutil.disk_usage(output).free
                peak_wal = max(peak_wal, wal_bytes)
                peak_directory = max(peak_directory, db_bytes)
                minimum_free = min(minimum_free, free)
                sample.update({'directory_bytes': db_bytes, 'wal_bytes': wal_bytes, 'free_bytes': free})
            samples.write(json.dumps(sample, sort_keys=True) + '\n')
            samples.flush()
            sample_count += 1
            if reason:
                break
            if peak_hwm >= args.rss_limit_mib * 1024:
                reason = 'engine VmHWM reached guard'
                break
            if minimum_free < args.min_free_gib * 1024**3:
                reason = 'disk free below guard'
                break
            if now - start > args.timeout_seconds:
                reason = 'benchmark timeout'
                break
            time.sleep(0.2)
        if reason:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        exit_code = process.wait()

    try:
        result = json.loads((output / 'result.jsonl').read_text())
        valid = (result['base_points'] == args.base_timestamps * 10000 and
                 result['cursor_count'] == args.cursor_count and
                 result['active_reads_during_maintenance'] == args.active_reads_during_maintenance and
                 result['active_writes_during_maintenance'] == args.active_writes_during_maintenance and
                 result['old_cursor_points_verified'] == result['base_points'] and
                 result['old_cursor_points_verified_total'] ==
                 result['base_points'] * args.cursor_count and
                 result['current_points_after_expiration'] == result['base_points'] - 10000 and
                 result['reopened_points_after_expiration'] == result['base_points'] - 10000 and
                 result['expired_points_filtered'] >= 10000 and
                 result['deleted_segment_fds_while_pinned'] > 0 and
                 result['deleted_segment_unique_files_while_pinned'] > 0 and
                 result['deleted_segment_fds_after_close'] == 0 and
                 result['deleted_segment_unique_files_after_close'] == 0 and
                 result['free_bytes_released_after_cursor_close'] > 0)
        if args.active_reads_during_maintenance:
            overlap = result['points_read_during_maintenance_per_cursor']
            valid = valid and len(overlap) == args.cursor_count and all(points > 0 for points in overlap)
        else:
            valid = valid and result['points_read_during_maintenance_per_cursor'] == [0] * args.cursor_count
        if args.active_writes_during_maintenance:
            point_overlap = result['writer_points_during_maintenance_per_series']
            tx_overlap = result['writer_transactions_during_maintenance_per_series']
            writer_points = result['writer_points_total_per_series']
            writer_transactions = result['writer_transactions_total_per_series']
            total_writer_points = sum(writer_points)
            valid = (valid and len(point_overlap) == 4 and
                     len(tx_overlap) == 4 and len(writer_points) == 4 and
                     len(writer_transactions) == 4 and
                     all(points > 0 for points in point_overlap) and
                     all(transactions > 0 for transactions in tx_overlap) and
                     all(points > 0 for points in writer_points) and
                     all(transactions > 0 for transactions in writer_transactions) and
                     sum(point_overlap) == result['writer_points_during_maintenance_total'] and
                     sum(tx_overlap) == result['writer_transactions_during_maintenance_total'] and
                     result['writer_transactions_during_maintenance_total'] > 0 and
                     result['write_transactions_during_checkpoint'] > 0 and
                     result['writer_points_total'] == total_writer_points and
                     result['writer_points_verified_current'] == total_writer_points and
                     result['writer_points_verified_reopened'] == total_writer_points)
        else:
            valid = (valid and result['writer_points_during_maintenance_total'] == 0 and
                     result['writer_transactions_during_maintenance_total'] == 0 and
                     result['writer_points_total'] == 0 and
                     result['writer_transactions_total'] == 0 and
                     result['writer_points_verified_current'] == 0 and
                     result['writer_points_verified_reopened'] == 0)
    except Exception as error:
        result = None
        valid = False
        if reason is None:
            reason = f'result audit failed: {error}'
    success = reason is None and exit_code == 0 and valid and bool(sampled_cpu_sets)
    if not success and reason is None:
        reason = 'completion audit did not pass; inspect result and event files'
    device_evidence(output)
    atomic_json(output / 'status.json', {
        'success': success, 'course_acceptance': False, 'reason': reason,
        'exit_code': exit_code, 'elapsed_wall_s': time.monotonic() - start,
        'sample_count': sample_count, 'sampled_peak_rss_kib': peak_rss,
        'sampled_peak_hwm_kib': peak_hwm,
        'sampled_peak_directory_bytes': peak_directory,
        'sampled_peak_wal_bytes': peak_wal,
        'sampled_min_free_bytes': minimum_free,
        'sampled_cpu_sets': sorted(sampled_cpu_sets),
        'limits': 'sampled peaks may miss transients; EBS device telemetry not sampled'
    })
    print(json.dumps(json.loads((output / 'status.json').read_text()), sort_keys=True), flush=True)
    return 0 if success else 1


if __name__ == '__main__':
    sys.exit(main())

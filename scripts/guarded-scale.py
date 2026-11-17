#!/usr/bin/env python3
"""Guard an independent-driver synchronous import; SIGKILL is not power loss."""
import argparse
import json
import os
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path


def save(path, obj):
    tmp = path.with_suffix(path.suffix + '.tmp')
    tmp.write_text(json.dumps(obj, indent=2, sort_keys=True) + '\n')
    os.replace(tmp, path)


def memory_total_kib():
    for line in Path('/proc/meminfo').read_text().splitlines():
        if line.startswith('MemTotal:'):
            return int(line.split()[1])
    raise RuntimeError('cannot read MemTotal')


def children(pid):
    try:
        return [int(x) for x in Path(f'/proc/{pid}/task/{pid}/children').read_text().split()]
    except FileNotFoundError:
        return []


def status(pid):
    try:
        values = {}
        for line in Path(f'/proc/{pid}/status').read_text().splitlines():
            if ':' in line:
                key, value = line.split(':', 1)
                if key in ('VmRSS', 'VmHWM', 'Cpus_allowed_list'):
                    values[key] = value.strip()
        return values
    except FileNotFoundError:
        return None


def expand_cpus(text):
    result = set()
    for piece in text.split(','):
        bounds = piece.split('-')
        start = int(bounds[0])
        end = int(bounds[-1])
        result.update(range(start, end + 1))
    return result


def logical_size(path):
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
        pass  # The successful driver may remove the directory during sampling.
    return total


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', required=True, help='new result directory')
    parser.add_argument('--points', type=int, default=100_000_000)
    parser.add_argument('--rss-limit-mib', type=int, default=480)
    parser.add_argument('--min-free-gib', type=int, default=10)
    parser.add_argument('--import-seconds', type=int, default=3600)
    parser.add_argument('--recovery-seconds', type=int, default=60)
    parser.add_argument('--verify-seconds', type=int, default=3600)
    args = parser.parse_args()
    if args.points <= 0 or args.points % 10000:
        parser.error('points must be a positive multiple of 10,000')
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    allowed = sorted(os.sched_getaffinity(0))
    total_memory = memory_total_kib()
    free = shutil.disk_usage(output).free
    environment = {'driver_affinity': allowed, 'engine_target_cpus': allowed[:4],
                   'mem_total_kib': total_memory, 'free_bytes_at_start': free,
                   'uname': dict(zip(('sysname', 'nodename', 'release', 'version', 'machine'), os.uname())), 'points': args.points,
                   'series': 10000, 'batch': 1000, 'writers': 1,
                   'rss_guard_mib': args.rss_limit_mib,
                   'disk_guard_free_gib': args.min_free_gib,
                   'disk_type': 'Amazon Elastic Block Store NVMe on ext4; SSD-equivalent by user direction',
                   'device_model': 'Amazon Elastic Block Store',
                   'user_reported_iops': 3000,
                   'ebs_service_telemetry_collected': False,
                   'crash_method': 'SIGKILL after completed checkpoint, not power loss'}
    for cgroup in ('/sys/fs/cgroup/memory.max', '/sys/fs/cgroup/memory/memory.limit_in_bytes'):
        try:
            environment['cgroup_memory_limit'] = Path(cgroup).read_text().strip()
            break
        except OSError:
            pass
    save(output / 'environment.json', environment)
    if len(allowed) < 4 or total_memory < 8 * 1024 * 1024 or free < 20 * 1024**3:
        save(output / 'status.json', {'success': False, 'reason': 'preflight CPU, memory or disk requirement not met'})
        return 1
    work = output / 'database'
    env = os.environ.copy()
    for name in ('TSDB_BENCH_FULL_REWRITE', 'TSDB_BENCH_SERIALIZE_DISK'):
        env.pop(name, None)
    env.update(TSDB_BENCH_CHECKPOINT_EVERY='100', TSDB_BENCH_BLOCK_RECORDS='1024',
               TSDB_BENCH_EVENTS='1', TSDB_BENCH_CRASH_AFTER_DRAIN='1')
    command = [str(Path('build/smoke_bench').resolve()), str(work), str(args.points), '10000', '1000']
    start = time.monotonic()
    events = {}
    reason = None
    max_rss = max_hwm = max_disk = max_wal = 0
    observed_cpus = set()
    samples = 0
    event_pos = 0
    event_buffer = ''
    with (output / 'result.jsonl').open('w') as result, (output / 'events.log').open('w') as errors, (output / 'samples.jsonl').open('w') as sample_file:
        proc = subprocess.Popen(command, stdout=result, stderr=errors, env=env, start_new_session=True)
        while proc.poll() is None:
            now = time.monotonic()
            try:
                with (output / 'events.log').open() as reader:
                    reader.seek(event_pos)
                    event_buffer += reader.read()
                    event_pos = reader.tell()
                lines = event_buffer.split('\n')
                event_buffer = lines.pop()
                for line in lines:
                    name = line.split(' ', 1)[0]
                    if name in ('ENGINE_READY', 'FRONT_DONE', 'DRAIN_DONE', 'RECOVERY_READY', 'VERIFY_DONE'):
                        events.setdefault(name, now - start)
            except OSError as exc:
                reason = f'event read error: {exc}'
                break
            active = children(proc.pid)
            child_data = []
            for pid in active:
                st = status(pid)
                if not st:
                    continue
                try:
                    rss = int(st.get('VmRSS', '0').split()[0])
                    hwm = int(st.get('VmHWM', '0').split()[0])
                except (ValueError, IndexError):
                    reason = 'invalid RSS sample'
                    break
                max_rss = max(max_rss, rss)
                max_hwm = max(max_hwm, hwm)
                cpus = st.get('Cpus_allowed_list')
                if cpus and ('ENGINE_READY' in events and 'DRAIN_DONE' not in events or 'RECOVERY_READY' in events):
                    observed_cpus.add(cpus)
                    if expand_cpus(cpus) != set(allowed[:4]):
                        reason = f'engine affinity mismatch: {cpus}'
                child_data.append({'pid': pid, 'rss_kib': rss, 'hwm_kib': hwm, 'cpus': cpus})
            try:
                disk = logical_size(work)
                try:
                    wal = (work / 'WAL').stat().st_size
                except FileNotFoundError:
                    wal = 0
                free = shutil.disk_usage(output).free
            except OSError as exc:
                reason = f'disk sampling error: {exc}'
                break
            max_disk, max_wal = max(max_disk, disk), max(max_wal, wal)
            samples += 1
            sample_file.write(json.dumps({'elapsed_s': round(now-start, 3), 'children': child_data,
                                          'logical_disk_bytes': disk, 'wal_bytes': wal,
                                          'free_bytes': free}) + '\n')
            sample_file.flush()
            if max_hwm >= args.rss_limit_mib * 1024:
                reason = f'engine VmHWM reached guard {args.rss_limit_mib} MiB'
            elif free < args.min_free_gib * 1024**3:
                reason = 'free disk below guard'
            elif 'ENGINE_READY' not in events and now-start > 60:
                reason = 'engine startup deadline exceeded'
            elif 'ENGINE_READY' in events and 'DRAIN_DONE' not in events and now-start-events['ENGINE_READY'] > args.import_seconds:
                reason = 'import and drain deadline exceeded'
            elif 'DRAIN_DONE' in events and 'RECOVERY_READY' not in events and now-start-events['DRAIN_DONE'] > args.recovery_seconds:
                reason = 'recovery readiness deadline exceeded'
            elif 'RECOVERY_READY' in events and 'VERIFY_DONE' not in events and now-start-events['RECOVERY_READY'] > args.verify_seconds:
                reason = 'post-recovery verification deadline exceeded'
            if reason:
                break
            time.sleep(0.1)
        if reason:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        exit_code = proc.wait()
    # Read any events produced between the final poll and child exit.
    for line in (output / 'events.log').read_text().splitlines():
        name = line.split(' ', 1)[0]
        if name in ('ENGINE_READY', 'FRONT_DONE', 'DRAIN_DONE', 'RECOVERY_READY', 'VERIFY_DONE') and name not in events:
            events[name] = None
    result_obj = None
    try:
        result_obj = json.loads((output / 'result.jsonl').read_text())
    except (OSError, ValueError):
        pass
    success = (reason is None and exit_code == 0 and result_obj is not None and
               result_obj.get('points') == args.points and result_obj.get('crash_after_drain') is True and
               result_obj.get('total_s', float('inf')) <= args.import_seconds and
               result_obj.get('recovery_wall_s', float('inf')) <= args.recovery_seconds and
               max_hwm < args.rss_limit_mib * 1024 and
               result_obj.get('front_peak_rss_kib', float('inf')) < args.rss_limit_mib * 1024 and
               result_obj.get('engine_peak_rss_kib', float('inf')) < args.rss_limit_mib * 1024 and
               result_obj.get('recovery_peak_rss_kib', float('inf')) < args.rss_limit_mib * 1024 and
               bool(observed_cpus) and
               all(name in events for name in ('ENGINE_READY', 'FRONT_DONE', 'DRAIN_DONE', 'RECOVERY_READY', 'VERIFY_DONE')))
    summary = {'success': success, 'reason': reason, 'exit_code': exit_code,
               'elapsed_wall_s': time.monotonic()-start, 'events_observed_s': events,
               'sample_count': samples, 'sampled_peak_rss_kib': max_rss,
               'sampled_peak_hwm_kib': max_hwm, 'sampled_peak_logical_disk_bytes': max_disk,
               'sampled_peak_wal_bytes': max_wal, 'sampled_cpu_sets': sorted(observed_cpus),
               'limits': 'periodic samples can miss transient peaks; EBS/local SSD and course mixed workload are not verified',
               'course_acceptance': False}
    save(output / 'status.json', summary)
    print(json.dumps(summary, sort_keys=True), flush=True)
    return 0 if success else 1


if __name__ == '__main__':
    sys.exit(main())

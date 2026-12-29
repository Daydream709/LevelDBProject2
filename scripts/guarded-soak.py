#!/usr/bin/env python3
"""Guard a fixed-duration four-writer mixed query run against a cloned DB."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import select
import signal
import struct
import subprocess
import sys
import time


def atomic_json(path, obj):
    tmp = path.with_suffix(path.suffix + '.tmp')
    tmp.write_text(json.dumps(obj, indent=2, sort_keys=True) + '\n')
    os.replace(tmp, path)


def fsync_dir(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def validate_base(source, base_timestamps):
    manifest=(source/'MANIFEST').read_bytes()
    identity=(source/'IDENTITY').read_bytes()
    adaptive = identity[:9] == b'TSDBROOT7'
    expected_width = 0 if adaptive else 1_000_000
    if (len(identity)!=21 or identity[:9] not in (b'TSDBROOT4', b'TSDBROOT5', b'TSDBROOT6', b'TSDBROOT7') or
            struct.unpack_from('<I',identity,9)[0]!=1 or
            struct.unpack_from('<Q',identity,13)[0]!=expected_width):
        raise RuntimeError('base identity is invalid or uses a different time window')
    manifest_version = 2 if adaptive else 1
    if len(manifest)<60 or manifest[:4]!=b'MNF5' or struct.unpack_from('<I',manifest,4)[0]!=manifest_version:
        raise RuntimeError('base manifest is invalid or unsupported')
    version=struct.unpack_from('<Q',manifest,8)[0]
    cutoff_flag=struct.unpack_from('<I',manifest,16)[0]
    window_ticks=struct.unpack_from('<q',manifest,28)[0]
    next_file_id,segment_count,high_count=struct.unpack_from('<QQQ',manifest,36)
    expected_size=60+segment_count*60
    if adaptive:
        # MNF5 v2 appends the v1 estimator, a count and 24 bytes per occupied window.
        count_offset = expected_size + 3712
        if len(manifest) < count_offset + 8 or struct.unpack_from('<I', manifest, expected_size)[0] != 1:
            raise RuntimeError('invalid base window estimator')
        windows = struct.unpack_from('<Q', manifest, count_offset)[0]
        expected_size = count_offset + 8 + 24 * windows
    if window_ticks!=expected_width or not next_file_id or expected_size!=len(manifest):
        raise RuntimeError('base manifest dimensions or time window are invalid')
    expected=base_timestamps*10000//1000
    if version!=expected or cutoff_flag!=0:
        raise RuntimeError(f'base is not the expected unexpired checkpoint: version={version}, cutoff_flag={cutoff_flag}')
    watermark = source / f'WATERMARK-{version}'
    with watermark.open('rb') as index:
        if (index.read(24) != struct.pack('<4sIQQ', b'TWM2', 1, version, high_count)
                or watermark.stat().st_size != 24 + 16 * high_count):
            raise RuntimeError('base watermark does not match the checkpoint')
    wal=(source/'WAL').read_bytes()
    if wal != struct.pack('<4sIQIQ', b'TDB3', 8, version, 3, version):
        raise RuntimeError('base WAL is not an empty checkpoint suffix')
    return version


def clone_db(source, target):
    target.mkdir()
    names = {p.name for p in source.iterdir()}
    if not {'IDENTITY', 'MANIFEST', 'WAL'} <= names or not any(n.startswith('SEG7-') for n in names):
        raise RuntimeError('source missing DB files')
    for entry in source.iterdir():
        name = entry.name
        if name == 'LOCK':
            continue
        if entry.is_symlink() or not entry.is_file():
            raise RuntimeError('source contains unexpected non-file entry: ' + name)
        if name.startswith('SEG7-') and name[5:].isdigit():
            os.link(entry, target / name)
        elif name in ('IDENTITY', 'MANIFEST', 'WAL') or (name.startswith('WATERMARK-') and name[10:].isdigit()):
            shutil.copyfile(entry, target / name)
            with (target / name).open('rb') as f:
                os.fsync(f.fileno())
        else:
            raise RuntimeError('unexpected source file: ' + name)
    (target / 'LOCK').touch(exist_ok=False)
    fsync_dir(target)
    fsync_dir(target.parent)


def children(pid):
    try:
        return [int(x) for x in Path(f'/proc/{pid}/task/{pid}/children').read_text().split()]
    except FileNotFoundError:
        return []


def status(pid):
    try:
        out = {}
        for line in Path(f'/proc/{pid}/status').read_text().splitlines():
            if ':' in line:
                k, v = line.split(':', 1)
                if k in ('VmRSS', 'VmHWM', 'Cpus_allowed_list'):
                    out[k] = v.strip()
        return out
    except FileNotFoundError:
        return None


def cpus(text):
    out = set()
    for part in text.split(','):
        r = [int(x) for x in part.split('-')]
        out.update(range(r[0], r[-1] + 1))
    return out


def logical_size(path):
    size = 0
    try:
        with os.scandir(path) as entries:
            for e in entries:
                try:
                    if e.is_file(follow_symlinks=False):
                        size += e.stat(follow_symlinks=False).st_size
                except FileNotFoundError:
                    pass
    except FileNotFoundError:
        pass
    return size


def command_output(command):
    try:
        return subprocess.run(command, check=True, text=True,
                              stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None


def latency_summary(output, duration, result):
    groups = {'write': [], 'scan_short': [], 'scan_long': [], 'count_short': [], 'count_long': []}
    if result.get('shared_series'):
        groups['shared_series_scan'] = []
        groups['shared_series_count'] = []
    thread_count = 4 + int(result['readers'])
    shared_reader_start = thread_count - int(result.get('shared_reader_count', 0))
    minute = [[0] * max(1, math.ceil(duration / 60)) for _ in range(thread_count)]
    counts = []
    for i in range(thread_count):
        raw = (output / f'latency-{i}.f64le').read_bytes()
        if len(raw) % 16:
            raise RuntimeError(f'truncated latency file {i}')
        reader = i - 4
        group = 'write' if i < 4 else ('count' if reader % 2 else 'scan') + ('_short' if reader % 4 < 2 else '_long')
        count = 0
        last_start = -1.0
        for started, ms in struct.iter_unpack('<dd', raw):
            if not math.isfinite(started) or not math.isfinite(ms) or started < last_start or ms < 0:
                raise RuntimeError(f'invalid latency record in file {i}')
            last_start = started
            count += 1
            completed = started + ms / 1000.0
            if completed <= duration:
                groups[group].append(ms)
                if result.get('shared_series') and i >= shared_reader_start:
                    groups['shared_series_count' if i % 2 else 'shared_series_scan'].append(ms)
                minute[i][min(int(completed // 60), len(minute[i]) - 1)] += 1
        counts.append(count)
        expected = result['writer_successes'][i] if i < 4 else result['query_counts'][i - 4]
        if count != expected:
            raise RuntimeError(f'latency count mismatch in file {i}: {count} != {expected}')
    summary = {'completed_within_window_by_thread_and_minute': minute, 'records_by_thread': counts}
    for name, values in groups.items():
        values.sort()
        summary[name] = {'samples': len(values)}
        if values:
            for p in (50, 95, 99):
                summary[name][f'p{p}_ms'] = values[int((len(values)-1)*p/100)]
    return summary


def summarize_latencies(output, args, result, hot_readers):
    helper = Path(args.latency_summary_binary)
    if not helper.is_absolute():
        helper = Path.cwd() / helper
    if helper.is_file() and os.access(helper, os.X_OK):
        command = [str(helper), str(output), str(args.seconds), str(args.readers),
                   str(hot_readers if args.shared_series else 0), str(args.query_start),
                   str(args.short_span), str(args.long_span), str(result['mixed_seconds']),
                   ','.join(map(str, result['writer_successes'])),
                   ','.join(map(str, result['query_counts']))]
        subprocess.run(command, check=True)
        return json.loads((output / 'latency-summary.json').read_text())
    raw_bytes = sum(p.stat().st_size for p in output.glob('latency-*.f64le'))
    if raw_bytes > 512 * 1024**2:
        raise RuntimeError('latency files exceed 512 MiB; build scripts/soak-latency-summary.cpp and pass --latency-summary-binary')
    summary = latency_summary(output, args.seconds, result)
    atomic_json(output / 'latency-summary.json', summary)
    return summary


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--base', required=True)
    ap.add_argument('--output', required=True)
    ap.add_argument('--benchmark-binary', default='build/soak_bench')
    ap.add_argument('--db-source', default='src/db.cpp',
                    help='database translation unit used to build the supplied benchmark binary')
    ap.add_argument('--seconds', type=int, default=3600)
    ap.add_argument('--base-timestamps', type=int, default=10000)
    ap.add_argument('--keep-base-capacity', action='store_true')
    ap.add_argument('--disable-expiration', action='store_true',
                    help='leave the cloned base unexpired during the run; useful for fixed full-span query expectations')
    ap.add_argument('--shared-series', action='store_true', help='make all four writers contend on series 10000 and dedicate a reader subset to that series')
    ap.add_argument('--readers', type=int, default=16, help='number of concurrent query threads (1-64)')
    ap.add_argument('--hot-readers', type=int, help='shared-series readers; defaults to half the readers, rounded up to at least one')
    ap.add_argument('--query-start', type=int, default=1000)
    ap.add_argument('--short-span', type=int, default=10)
    ap.add_argument('--long-span', type=int, default=100)
    ap.add_argument('--max-buffer-points', type=int, default=262144)
    ap.add_argument('--flush-points', type=int, default=131072)
    ap.add_argument('--pause-checkpoint-for-backlog', action='store_true',
                    help='pause the first checkpoint and release it after the active buffer reaches its cap; requires a fault-injection benchmark and --keep-base-capacity')
    ap.add_argument('--backlog-hold-seconds', type=float, default=2.0)
    ap.add_argument('--backlog-timeout-seconds', type=float, default=900.0)
    ap.add_argument('--rss-limit-mib', type=int, default=480)
    ap.add_argument('--min-free-gib', type=int, default=10)
    ap.add_argument('--drain-seconds', type=int, default=1800)
    ap.add_argument('--recovery-seconds', type=int, default=60)
    ap.add_argument('--verify-seconds', type=int, default=3600)
    ap.add_argument('--latency-summary-binary', default='build/soak-latency-summary',
                    help='bounded-memory latency summarizer; small runs can use the Python fallback')
    args = ap.parse_args()
    if args.seconds < 1 or sys.byteorder != 'little':
        ap.error('positive duration and little-endian host required')
    if not 1 <= args.readers <= 64:
        ap.error('--readers must be between 1 and 64')
    default_hot_readers = max(1, args.readers // 2) if args.shared_series else 0
    hot_readers = default_hot_readers if args.hot_readers is None else args.hot_readers
    if not 0 <= hot_readers <= args.readers or (args.shared_series and hot_readers == 0):
        ap.error('--hot-readers must be between 1 and --readers for shared-series runs')
    if not 0 < args.flush_points <= args.max_buffer_points <= 2**64 - 1:
        ap.error('buffer limits must satisfy 0 < flush-points <= max-buffer-points <= 2^64-1')
    if args.pause_checkpoint_for_backlog and not args.keep_base_capacity:
        ap.error('--pause-checkpoint-for-backlog requires --keep-base-capacity for the large retained base')
    if args.disable_expiration and args.keep_base_capacity:
        ap.error('--disable-expiration cannot be combined with --keep-base-capacity')
    if args.backlog_hold_seconds < 0 or args.backlog_timeout_seconds <= 0:
        ap.error('backlog hold must be nonnegative and timeout must be positive')
    source, output = Path(args.base).resolve(), Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    provenance = output / 'provenance'
    provenance.mkdir()
    db_source = Path(args.db_source)
    if not db_source.is_absolute():
        db_source = Path.cwd() / db_source
    db_source = db_source.resolve()
    if not db_source.is_file():
        ap.error(f'--db-source does not name a file: {db_source}')
    benchmark_binary = Path(args.benchmark_binary)
    if not benchmark_binary.is_absolute():
        benchmark_binary = Path.cwd() / benchmark_binary
    source_dir = db_source.parent
    shutil.copytree(source_dir, provenance / "repro" / "src")
    shutil.copytree(Path("include"), provenance / "repro" / "include")
    sources = [db_source, *[p for p in sorted(source_dir.glob('*.cpp')) if p.resolve() != db_source], *sorted(source_dir.glob('*.hpp')), Path('include/tsdb/db.hpp'), Path('bench/soak.cpp'), Path(__file__),
               benchmark_binary, Path('scripts/soak-latency-summary.cpp')]
    summary_binary = Path(args.latency_summary_binary)
    if summary_binary.is_file():
        sources.append(summary_binary)
    hashes = {}
    for source_file in sources:
        hashes[str(source_file)] = hashlib.sha256(source_file.read_bytes()).hexdigest()
        if source_file == benchmark_binary:
            shutil.copyfile(source_file, provenance / source_file.name)
        elif source_file.name == 'soak-latency-summary' and source_file.suffix != '.cpp':
            shutil.copyfile(source_file, provenance / 'soak-latency-summary')
        else:
            shutil.copyfile(source_file, provenance / source_file.name)
    atomic_json(provenance / 'sha256.json', hashes)
    (provenance / 'compile.txt').write_text(
        f'g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra -pthread {"-DTSDB_FAULT_INJECTION " if args.pause_checkpoint_for_backlog else ""}-Iinclude {db_source} {" ".join(str(p) for p in sorted(source_dir.glob("*.cpp")) if p.resolve() != db_source)} bench/soak.cpp -o {benchmark_binary}\n'
        'g++ -O3 -DNDEBUG -std=c++17 -Wall -Wextra scripts/soak-latency-summary.cpp -o build/soak-latency-summary\n')
    allowed = sorted(os.sched_getaffinity(0))
    mem = int(next(x.split()[1] for x in Path('/proc/meminfo').read_text().splitlines() if x.startswith('MemTotal:')))
    free = shutil.disk_usage(output).free
    filesystem_mount = command_output(['findmnt', '--target', str(output), '-no',
                                       'SOURCE,FSTYPE,TARGET,OPTIONS'])
    block_devices = command_output(['lsblk', '-ndo', 'NAME,MODEL,SIZE,ROTA,TYPE'])
    env_info = {'source': str(source), 'db_source': str(db_source),
                'db_source_sha256': hashlib.sha256(db_source.read_bytes()).hexdigest(),
                'duration_s': args.seconds, 'base_timestamps': args.base_timestamps,
                'query_start': args.query_start, 'short_span': args.short_span, 'long_span': args.long_span,
                'shared_series': args.shared_series, 'readers': args.readers,
                'shared_reader_count': hot_readers if args.shared_series else 0,
                'keep_base_capacity': args.keep_base_capacity, 'disable_expiration': args.disable_expiration,
                'max_buffer_points': args.max_buffer_points,
                'flush_points': args.flush_points,
                'checkpoint_backlog_pause': args.pause_checkpoint_for_backlog,
                'backlog_hold_seconds': args.backlog_hold_seconds if args.pause_checkpoint_for_backlog else None,
                'backlog_timeout_seconds': args.backlog_timeout_seconds if args.pause_checkpoint_for_backlog else None,
                'test_build_required_for_checkpoint_pause': args.pause_checkpoint_for_backlog,
                'engine_target_cpus': allowed[:4], 'driver_affinity': allowed, 'mem_total_kib': mem,
                'free_bytes_at_start': free, 'rss_guard_mib': args.rss_limit_mib,
                'disk_reserve_gib': args.min_free_gib, 'sigkill_not_power_loss': True,
                'fdatasync_delay_injection_us': int(os.environ.get('TSDB_TEST_FDATASYNC_DELAY_US', '0')),
                'fault_injection_build_required_for_delay': True,
                'disk_type': 'Amazon Elastic Block Store NVMe on ext4; SSD-equivalent by user direction',
                'device_model': 'Amazon Elastic Block Store', 'user_reported_iops': 3000,
                'filesystem_mount': filesystem_mount, 'block_devices': block_devices,
                'ebs_service_telemetry_collected': False}
    atomic_json(output / 'environment.json', env_info)
    if len(allowed) < 4 or mem < 8 * 1024 * 1024 or free < 20 * 1024**3:
        atomic_json(output / 'status.json', {'success': False, 'reason': 'preflight CPU, memory or disk failure'})
        return 1
    work = output / 'database'
    try:
        env_info['base_checkpoint_version']=validate_base(source,args.base_timestamps)
        atomic_json(output / 'environment.json', env_info)
        clone_db(source, work)
    except Exception as e:
        atomic_json(output / 'status.json', {'success': False, 'reason': f'clone failed: {e}'})
        return 1
    cmd = [str(benchmark_binary.resolve()), str(work), str(output), str(args.seconds),
           str(args.base_timestamps), str(args.query_start), str(args.short_span), str(args.long_span)]
    start = time.monotonic();events={};event_pos=0;partial='';reason=None;samples=0
    peak_rss=peak_hwm=peak_disk=peak_wal=0;observed=set();min_free=free
    with (output/'result.jsonl').open('w') as stdout, (output/'events.log').open('w') as stderr, (output/'samples.jsonl').open('w') as sample_file:
        env=os.environ.copy()
        env['TSDB_SOAK_MAX_BUFFER_POINTS']=str(args.max_buffer_points)
        env['TSDB_SOAK_FLUSH_POINTS']=str(args.flush_points)
        env['TSDB_SOAK_READERS']=str(args.readers)
        env['TSDB_SOAK_HOT_READERS']=str(hot_readers if args.shared_series else 0)
        if args.keep_base_capacity:env['TSDB_SOAK_KEEP_BASE_CAPACITY']='1'
        else:env.pop('TSDB_SOAK_KEEP_BASE_CAPACITY',None)
        if args.disable_expiration:env['TSDB_SOAK_DISABLE_EXPIRATION']='1'
        else:env.pop('TSDB_SOAK_DISABLE_EXPIRATION',None)
        if args.shared_series:env['TSDB_SOAK_SHARED_SERIES']='1'
        else:env.pop('TSDB_SOAK_SHARED_SERIES',None)
        notify_r=notify_w=resume_r=resume_w=None
        metrics_path=output/'checkpoint-metrics.jsonl'
        if args.pause_checkpoint_for_backlog:
            notify_r,notify_w=os.pipe()
            resume_r,resume_w=os.pipe()
            metrics_path.touch()
            env['TSDB_TEST_CHECKPOINT_PAUSE_ONCE']='1'
            env['TSDB_TEST_CHECKPOINT_NOTIFY_FD']=str(notify_w)
            env['TSDB_TEST_CHECKPOINT_RESUME_FD']=str(resume_r)
            env['TSDB_SOAK_METRICS_FILE']=str(metrics_path)
        pass_fds=tuple(x for x in (notify_w,resume_r) if x is not None)
        proc=subprocess.Popen(cmd,stdout=stdout,stderr=stderr,start_new_session=True,env=env,pass_fds=pass_fds)
        if notify_w is not None:
            os.close(notify_w);notify_w=None
            os.close(resume_r);resume_r=None
        metrics_reader=metrics_path.open() if args.pause_checkpoint_for_backlog else None
        latest_engine_metrics=None;metric_partial='';backlog_pause_started=None;backlog_target_since=None
        backlog_release_elapsed=None;backlog_buffer_peak=0;backlog_hold_complete=False
        while proc.poll() is None:
            now=time.monotonic()
            with (output/'events.log').open() as f:
                f.seek(event_pos);partial+=f.read();event_pos=f.tell()
            lines=partial.split('\n');partial=lines.pop()
            for line in lines:
                name=line.split(' ',1)[0]
                if name in ('ENGINE_READY','MIXED_START','MIXED_STOP','DRAIN_DONE','RECOVERY_READY','VERIFY_DONE'):
                    events.setdefault(name,now-start)
            if metrics_reader is not None:
                while True:
                    line=metrics_reader.readline()
                    if not line:break
                    metric_partial+=line
                    if not metric_partial.endswith('\n'):continue
                    try:latest_engine_metrics=json.loads(metric_partial)
                    except json.JSONDecodeError:
                        metric_partial=''
                        continue
                    metric_partial=''
                    backlog_buffer_peak=max(backlog_buffer_peak,int(latest_engine_metrics.get('buffered_points',0)))
            if notify_r is not None and backlog_pause_started is None and select.select([notify_r],[],[],0)[0]:
                os.read(notify_r,1)
                backlog_pause_started=now
                events['CHECKPOINT_PAUSED']=now-start
            if backlog_pause_started is not None and backlog_release_elapsed is None:
                if latest_engine_metrics and latest_engine_metrics.get('checkpoint_running') and int(latest_engine_metrics.get('buffered_points',0))>=args.max_buffer_points:
                    if backlog_target_since is None:
                        backlog_target_since=now
                        events['BUFFER_CAP_REACHED']=now-start
                    elif now-backlog_target_since>=args.backlog_hold_seconds:
                        os.write(resume_w,b'x')
                        os.close(resume_w);resume_w=None
                        backlog_release_elapsed=now-start
                        backlog_hold_complete=True
                        events['CHECKPOINT_RELEASED']=backlog_release_elapsed
                if backlog_release_elapsed is None and now-backlog_pause_started>args.backlog_timeout_seconds:
                    reason='checkpoint backlog did not reach the buffer cap before timeout'
            records=[]
            for pid in children(proc.pid):
                st=status(pid)
                if not st:continue
                try:
                    rss=int(st.get('VmRSS','0').split()[0]);hwm=int(st.get('VmHWM','0').split()[0])
                except (ValueError,IndexError):reason='invalid RSS sample';break
                peak_rss=max(peak_rss,rss);peak_hwm=max(peak_hwm,hwm);mask=st.get('Cpus_allowed_list')
                if mask and (('ENGINE_READY' in events and 'DRAIN_DONE' not in events) or 'RECOVERY_READY' in events):
                    observed.add(mask)
                    if cpus(mask)!=set(allowed[:4]):reason=f'CPU affinity mismatch: {mask}'
                records.append({'pid':pid,'rss_kib':rss,'hwm_kib':hwm,'cpus':mask})
            try:
                disk=logical_size(work)
                try:wal=(work/'WAL').stat().st_size
                except FileNotFoundError:wal=0
                free=shutil.disk_usage(output).free
            except OSError as e:reason=f'disk sampling error: {e}';break
            min_free=min(min_free,free);peak_disk=max(peak_disk,disk);peak_wal=max(peak_wal,wal);samples+=1
            progress=[]
            for i in range(4 + args.readers):
                try:progress.append((output/f'latency-{i}.f64le').stat().st_size//16)
                except FileNotFoundError:progress.append(0)
            sample_file.write(json.dumps({'elapsed_s':round(now-start,3),'children':records,'disk_bytes':disk,'wal_bytes':wal,'free_bytes':free,'flushed_latency_records':progress,'engine_metrics':latest_engine_metrics})+'\n');sample_file.flush()
            if peak_hwm>=args.rss_limit_mib*1024:reason='engine VmHWM reached guard'
            elif free<args.min_free_gib*1024**3:reason='disk free below guard'
            elif 'ENGINE_READY' not in events and now-start>120:reason='engine startup timeout'
            elif 'MIXED_START' not in events and 'ENGINE_READY' in events and now-start-events['ENGINE_READY']>120:reason='mixed startup timeout'
            elif 'MIXED_START' in events and 'MIXED_STOP' not in events and now-start-events['MIXED_START']>args.seconds+300:reason='mixed stop timeout'
            elif 'MIXED_STOP' in events and 'DRAIN_DONE' not in events and now-start-events['MIXED_STOP']>args.drain_seconds:reason='drain timeout'
            elif 'DRAIN_DONE' in events and 'RECOVERY_READY' not in events and now-start-events['DRAIN_DONE']>args.recovery_seconds:reason='recovery timeout'
            elif 'RECOVERY_READY' in events and 'VERIFY_DONE' not in events and now-start-events['RECOVERY_READY']>args.verify_seconds:reason='verification timeout'
            if reason:break
            time.sleep(.5)
        if reason:
            try:os.killpg(proc.pid,signal.SIGKILL)
            except ProcessLookupError:pass
        exit_code=proc.wait()
        if metrics_reader is not None:metrics_reader.close()
        for fd_name in ('notify_r','notify_w','resume_r','resume_w'):
            fd=locals()[fd_name]
            if fd is not None:
                try:os.close(fd)
                except OSError:pass
        if exit_code!=0:
            try:os.killpg(proc.pid,signal.SIGKILL)
            except ProcessLookupError:pass
    for line in (output/'events.log').read_text().splitlines():
        name=line.split(' ',1)[0]
        if name in ('ENGINE_READY','MIXED_START','MIXED_STOP','DRAIN_DONE','RECOVERY_READY','VERIFY_DONE') and name not in events:events[name]=time.monotonic()-start
    result=None;latencies=None
    try:
        result=json.loads((output/'result.jsonl').read_text())
        latencies=summarize_latencies(output,args,result,hot_readers)
    except Exception as e:
        if reason is None:reason=f'result validation: {e}'
    success=(reason is None and exit_code==0 and result is not None and result.get('mixed_seconds',0)>=args.seconds and
             result.get('writers')==4 and result.get('readers')==args.readers and result.get('shared_reader_count')==(hot_readers if args.shared_series else 0) and all(result.get('writer_successes',[])) and
             len(result.get('writer_successes',[]))==4 and len(result.get('query_counts',[]))==args.readers and all(result.get('query_counts',[])) and
             result.get('writes_during_checkpoint',0)>0 and result.get('queries_during_checkpoint',0)>0 and
             (not args.disable_expiration or (result.get('last_cutoff')==0 and result.get('expired_points_filtered')==0)) and
             (not args.keep_base_capacity or args.seconds<1200 or (result.get('last_cutoff',0)>=1 and result.get('expired_points_filtered',0)>=10000)) and
             result.get('recovery_wall_seconds',float('inf'))<=args.recovery_seconds and
             result.get('engine_peak_rss_kib',float('inf'))<args.rss_limit_mib*1024 and
             result.get('recovery_peak_rss_kib',float('inf'))<args.rss_limit_mib*1024 and
             (not args.shared_series or (result.get('shared_series') is True and result.get('shared_series_queries',0)>0)) and
             (not args.pause_checkpoint_for_backlog or (backlog_release_elapsed is not None and backlog_hold_complete and backlog_buffer_peak>=args.max_buffer_points and result.get('writer_retries',0)>0)) and
             peak_hwm<args.rss_limit_mib*1024 and bool(observed) and
             all(events.get(x) is not None for x in ('ENGINE_READY','MIXED_START','MIXED_STOP','DRAIN_DONE','RECOVERY_READY','VERIFY_DONE')))
    if not success and reason is None:
        reason='completion audit did not pass; inspect result and events'
    summary={'success':success,'course_acceptance':False,'reason':reason,'exit_code':exit_code,'events_observed_s':events,
             'elapsed_wall_s':time.monotonic()-start,'sample_count':samples,'sampled_peak_rss_kib':peak_rss,
             'sampled_peak_hwm_kib':peak_hwm,'sampled_peak_logical_disk_bytes':peak_disk,'sampled_peak_wal_bytes':peak_wal,
             'checkpoint_backlog_pause':{'enabled':args.pause_checkpoint_for_backlog,
                                         'pause_started_s':events.get('CHECKPOINT_PAUSED'),
                                         'buffer_cap_reached_s':events.get('BUFFER_CAP_REACHED'),
                                         'released_s':backlog_release_elapsed,
                                         'pause_duration_s':(backlog_release_elapsed-events['CHECKPOINT_PAUSED']) if backlog_release_elapsed is not None and 'CHECKPOINT_PAUSED' in events else None,
                                         'peak_buffered_points':backlog_buffer_peak,
                                         'hold_completed':backlog_hold_complete},
             'min_free_bytes':min_free,'sampled_cpu_sets':sorted(observed),
             'limits':'sampled peaks may miss transients; SIGKILL is not power loss; storage type and full course acceptance require independent verification'}
    atomic_json(output/'status.json',summary);print(json.dumps(summary,sort_keys=True),flush=True);return 0 if success else 1

if __name__=='__main__':sys.exit(main())

#!/usr/bin/env python3
"""Guard a fixed-duration 4-writer/16-reader run against a cloned DB."""
import argparse
import json
import math
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import sys
import time
import zlib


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
    if len(manifest)<32 or manifest[:4]!=b'MNF2' or zlib.crc32(manifest[:-4])!=struct.unpack_from('<I',manifest,len(manifest)-4)[0]:
        raise RuntimeError('base manifest is invalid or unsupported')
    version=struct.unpack_from('<Q',manifest,4)[0]
    cutoff_flag=struct.unpack_from('<I',manifest,12)[0]
    expected=base_timestamps*10000//1000
    if version!=expected or cutoff_flag!=0:
        raise RuntimeError(f'base is not the expected unexpired checkpoint: version={version}, cutoff_flag={cutoff_flag}')
    wal=(source/'WAL').read_bytes()
    if len(wal)!=36 or struct.unpack_from('<I',wal,0)[0]!=0x32424454 or struct.unpack_from('<I',wal,4)[0]!=8 or struct.unpack_from('<I',wal,16)[0]!=3 or struct.unpack_from('<Q',wal,8)[0]!=version or struct.unpack_from('<Q',wal,24)[0]!=version or zlib.crc32(wal[:20])!=struct.unpack_from('<I',wal,20)[0] or zlib.crc32(wal[:32])!=struct.unpack_from('<I',wal,32)[0]:
        raise RuntimeError('base WAL is not an empty checkpoint suffix')
    return version


def clone_db(source, target):
    target.mkdir()
    names = {p.name for p in source.iterdir()}
    if not {'IDENTITY', 'MANIFEST', 'WAL'} <= names or not any(n.startswith('SEG-') for n in names):
        raise RuntimeError('source missing DB files')
    for entry in source.iterdir():
        name = entry.name
        if name == 'LOCK':
            continue
        if entry.is_symlink() or not entry.is_file():
            raise RuntimeError('source contains unexpected non-file entry: ' + name)
        if name.startswith('SEG-') and name[4:].isdigit():
            os.link(entry, target / name)
        elif name in ('IDENTITY', 'MANIFEST', 'WAL'):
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


def latency_summary(output, duration, result):
    groups = {'write': [], 'scan_short': [], 'scan_long': [], 'count_short': [], 'count_long': []}
    minute = [[0] * max(1, math.ceil(duration / 60)) for _ in range(20)]
    counts = []
    for i in range(20):
        raw = (output / f'latency-{i}.f64le').read_bytes()
        if len(raw) % 16:
            raise RuntimeError(f'truncated latency file {i}')
        group = 'write' if i < 4 else ('count' if i % 2 else 'scan') + ('_short' if i % 4 < 2 else '_long')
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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--base', required=True)
    ap.add_argument('--output', required=True)
    ap.add_argument('--seconds', type=int, default=3600)
    ap.add_argument('--base-timestamps', type=int, default=10000)
    ap.add_argument('--query-start', type=int, default=1000)
    ap.add_argument('--short-span', type=int, default=10)
    ap.add_argument('--long-span', type=int, default=100)
    ap.add_argument('--rss-limit-mib', type=int, default=480)
    ap.add_argument('--min-free-gib', type=int, default=10)
    ap.add_argument('--drain-seconds', type=int, default=1800)
    ap.add_argument('--recovery-seconds', type=int, default=60)
    ap.add_argument('--verify-seconds', type=int, default=3600)
    args = ap.parse_args()
    if args.seconds < 1 or sys.byteorder != 'little':
        ap.error('positive duration and little-endian host required')
    source, output = Path(args.base).resolve(), Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    allowed = sorted(os.sched_getaffinity(0))
    mem = int(next(x.split()[1] for x in Path('/proc/meminfo').read_text().splitlines() if x.startswith('MemTotal:')))
    free = shutil.disk_usage(output).free
    env_info = {'source': str(source), 'duration_s': args.seconds, 'base_timestamps': args.base_timestamps,
                'query_start': args.query_start, 'short_span': args.short_span, 'long_span': args.long_span,
                'engine_target_cpus': allowed[:4], 'driver_affinity': allowed, 'mem_total_kib': mem,
                'free_bytes_at_start': free, 'rss_guard_mib': args.rss_limit_mib,
                'disk_reserve_gib': args.min_free_gib, 'sigkill_not_power_loss': True,
                'disk_type': 'unverified by script; inspect device evidence'}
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
    cmd = [str(Path('build/soak_bench').resolve()), str(work), str(output), str(args.seconds),
           str(args.base_timestamps), str(args.query_start), str(args.short_span), str(args.long_span)]
    start = time.monotonic();events={};event_pos=0;partial='';reason=None;samples=0
    peak_rss=peak_hwm=peak_disk=peak_wal=0;observed=set();min_free=free
    with (output/'result.jsonl').open('w') as stdout, (output/'events.log').open('w') as stderr, (output/'samples.jsonl').open('w') as sample_file:
        proc=subprocess.Popen(cmd,stdout=stdout,stderr=stderr,start_new_session=True)
        while proc.poll() is None:
            now=time.monotonic()
            with (output/'events.log').open() as f:
                f.seek(event_pos);partial+=f.read();event_pos=f.tell()
            lines=partial.split('\n');partial=lines.pop()
            for line in lines:
                name=line.split(' ',1)[0]
                if name in ('ENGINE_READY','MIXED_START','MIXED_STOP','DRAIN_DONE','RECOVERY_READY','VERIFY_DONE'):
                    events.setdefault(name,now-start)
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
            for i in range(20):
                try:progress.append((output/f'latency-{i}.f64le').stat().st_size//16)
                except FileNotFoundError:progress.append(0)
            sample_file.write(json.dumps({'elapsed_s':round(now-start,3),'children':records,'disk_bytes':disk,'wal_bytes':wal,'free_bytes':free,'flushed_latency_records':progress})+'\n');sample_file.flush()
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
        if exit_code!=0:
            try:os.killpg(proc.pid,signal.SIGKILL)
            except ProcessLookupError:pass
    for line in (output/'events.log').read_text().splitlines():
        name=line.split(' ',1)[0]
        if name in ('ENGINE_READY','MIXED_START','MIXED_STOP','DRAIN_DONE','RECOVERY_READY','VERIFY_DONE') and name not in events:events[name]=None
    result=None;latencies=None
    try:
        result=json.loads((output/'result.jsonl').read_text())
        latencies=latency_summary(output,args.seconds,result)
        atomic_json(output/'latency-summary.json',latencies)
    except Exception as e:
        if reason is None:reason=f'result validation: {e}'
    success=(reason is None and exit_code==0 and result is not None and result.get('mixed_seconds',0)>=args.seconds and
             result.get('writers')==4 and result.get('readers')==16 and all(result.get('writer_successes',[])) and
             len(result.get('writer_successes',[]))==4 and len(result.get('query_counts',[]))==16 and all(result.get('query_counts',[])) and
             result.get('writes_during_checkpoint',0)>0 and result.get('queries_during_checkpoint',0)>0 and
             result.get('recovery_wall_seconds',float('inf'))<=args.recovery_seconds and
             result.get('engine_peak_rss_kib',float('inf'))<args.rss_limit_mib*1024 and
             result.get('recovery_peak_rss_kib',float('inf'))<args.rss_limit_mib*1024 and
             peak_hwm<args.rss_limit_mib*1024 and bool(observed) and
             all(x in events for x in ('ENGINE_READY','MIXED_START','MIXED_STOP','DRAIN_DONE','RECOVERY_READY','VERIFY_DONE')))
    summary={'success':success,'course_acceptance':False,'reason':reason,'exit_code':exit_code,'events_observed_s':events,
             'elapsed_wall_s':time.monotonic()-start,'sample_count':samples,'sampled_peak_rss_kib':peak_rss,
             'sampled_peak_hwm_kib':peak_hwm,'sampled_peak_logical_disk_bytes':peak_disk,'sampled_peak_wal_bytes':peak_wal,
             'min_free_bytes':min_free,'sampled_cpu_sets':sorted(observed),
             'limits':'sampled peaks may miss transients; SIGKILL is not power loss; storage type and full course acceptance require independent verification'}
    atomic_json(output/'status.json',summary);print(json.dumps(summary,sort_keys=True),flush=True);return 0 if success else 1

if __name__=='__main__':sys.exit(main())

#!/usr/bin/env python3
"""Guard a 100M-point baseline plus acknowledged, uncheckpointed WAL replay."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import time

spec = importlib.util.spec_from_file_location('soak', Path(__file__).with_name('guarded-soak.py'))
soak = importlib.util.module_from_spec(spec)
spec.loader.exec_module(soak)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--base', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    p.add_argument('--transactions', type=int, default=1000)
    p.add_argument('--rss-limit-mib', type=int, default=480)
    p.add_argument('--min-free-gib', type=int, default=10)
    p.add_argument('--timeout-seconds', type=int, default=1200)
    a = p.parse_args()
    if not 1 <= a.transactions <= 4000 or a.rss_limit_mib <= 0 or a.min_free_gib < 0 or a.timeout_seconds <= 0:
        p.error('invalid guard or transaction limit')
    base, out = a.base.resolve(), a.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    provenance = out / 'provenance'; provenance.mkdir()
    inputs = [*sorted(Path('src').glob('*.cpp')), *sorted(Path('src').glob('*.hpp')), Path('include/tsdb/db.hpp'), Path('bench/wal_recovery.cpp'), Path(__file__), Path('scripts/guarded-soak.py'), Path('build/wal_recovery')]
    shutil.copytree(Path("src"), provenance / "repro" / "src")
    shutil.copytree(Path("include"), provenance / "repro" / "include")
    hashes = {}
    for path in inputs:
        hashes[str(path)] = hashlib.sha256(path.read_bytes()).hexdigest()
        if path.name != 'wal_recovery': shutil.copyfile(path, provenance / path.name)
    soak.atomic_json(provenance/'sha256.json', hashes)
    allowed = sorted(os.sched_getaffinity(0))
    free = shutil.disk_usage(out).free
    soak.atomic_json(out/'environment.json', {'baseline': str(base), 'transactions': a.transactions,
        'rss_guard_mib': a.rss_limit_mib, 'free_reserve_gib': a.min_free_gib,
        'free_bytes_at_start': free, 'target_cpus': allowed[:4], 'sigkill_not_power_loss': True,
        'disk_type': 'Amazon Elastic Block Store NVMe on ext4; SSD-equivalent by user direction',
        'device_model': 'Amazon Elastic Block Store', 'user_reported_iops': 3000,
        'ebs_service_telemetry_collected': False})
    if len(allowed)<4 or free<max(20,a.min_free_gib)*1024**3:
        soak.atomic_json(out/'status.json', {'success':False,'reason':'preflight failed'});return 1
    try:
        soak.validate_base(base,10000)
        soak.clone_db(base,out/'database')
    except Exception as e:
        soak.atomic_json(out/'status.json', {'success':False,'reason':f'clone: {e}'});return 1
    reason = None; peak = 0; observed=set(); begin=time.monotonic()
    with (out/'result.jsonl').open('w') as stdout, (out/'events.log').open('w') as stderr, (out/'samples.jsonl').open('w') as samples:
        proc = subprocess.Popen([str(Path('build/wal_recovery').resolve()),str(out/'database'),str(a.transactions)],stdout=stdout,stderr=stderr,start_new_session=True)
        while proc.poll() is None:
            now=time.monotonic(); records=[]
            for pid in [proc.pid]+soak.children(proc.pid):
                st=soak.status(pid)
                if not st:continue
                try: hwm=int(st.get('VmHWM','0').split()[0]);rss=int(st.get('VmRSS','0').split()[0])
                except (ValueError,IndexError):reason='invalid RSS sample';break
                peak=max(peak,hwm);mask=st.get('Cpus_allowed_list');records.append({'pid':pid,'rss_kib':rss,'hwm_kib':hwm,'cpus':mask})
                if mask and soak.cpus(mask)==set(allowed[:4]):observed.add(mask)
            try:
                free=shutil.disk_usage(out).free
                wal=(out/'database'/'WAL').stat().st_size
            except OSError as e:
                reason=f'resource sampling failed: {e}';break
            samples.write(json.dumps({'elapsed_s':round(now-begin,3),'processes':records,'wal_bytes':wal,'free_bytes':free})+'\n');samples.flush()
            if peak>=a.rss_limit_mib*1024:reason='RSS guard reached'
            elif free<a.min_free_gib*1024**3:reason='disk reserve reached'
            elif now-begin>a.timeout_seconds:reason='overall timeout'
            if reason:break
            time.sleep(.1)
        if reason:
            try:os.killpg(proc.pid,signal.SIGKILL)
            except ProcessLookupError:pass
        code=proc.wait()
        if code!=0:
            try:os.killpg(proc.pid,signal.SIGKILL)
            except ProcessLookupError:pass
    result=None
    try:result=json.loads((out/'result.jsonl').read_text())
    except (ValueError,OSError) as e:
        if reason is None:reason=f'result parsing: {e}'
    events=(out/'events.log').read_text()
    success=(reason is None and code==0 and result is not None and bool(observed) and
             all(x in events for x in ('WRITE_READY','WRITES_ACKNOWLEDGED','RECOVERY_READY','VERIFY_DONE')) and
             result['replayed_transactions']==a.transactions and result['replayed_points']==a.transactions*1000 and
             result['verified_points']==100000000+a.transactions*1000 and result['wal_bytes']>a.transactions*24000 and
             result['recovery_wall_seconds']<=60 and result['recovery_rss_kib']<a.rss_limit_mib*1024)
    if not success and reason is None:reason='completion audit failed'
    soak.atomic_json(out/'status.json',{'success':success,'course_acceptance':False,'reason':reason,'exit_code':code,'elapsed_s':time.monotonic()-begin,'sampled_peak_hwm_kib':peak,'observed_target_affinities':sorted(observed),'limits':'SIGKILL is not power loss; recovery uses a warm page cache; sampled RSS may miss transients'})
    return 0 if success else 1

if __name__=='__main__':raise SystemExit(main())

#!/usr/bin/env python3
"""Capture host and storage provenance for focused fault-injection probes."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

out = Path(sys.argv[1]).resolve()
profile = sys.argv[2]
allowed = sorted(os.sched_getaffinity(0))
if len(allowed) < 4:
    raise SystemExit("four available CPUs are required")
def command(args):
    try:
        return subprocess.run(args, check=False, text=True, capture_output=True).stdout.strip()
    except OSError as exc:
        return str(exc)

memory_total = 0
for line in Path('/proc/meminfo').read_text().splitlines():
    if line.startswith('MemTotal:'):
        memory_total = int(line.split()[1])
        break
model_path = Path('/sys/block/nvme0n1/device/model')
rotational_path = Path('/sys/block/nvme0n1/queue/rotational')
value = {
    'profile': profile,
    'captured_epoch_s': time.time(),
    'host': command(['uname', '-a']),
    'available_cpus_before_run': allowed,
    'probe_process_cpus': allowed[:4],
    'mem_total_kib': memory_total,
    'free_disk_bytes_before_run': shutil.disk_usage(out).free,
    'results_mount': command(['findmnt', '-T', str(out), '--output', 'SOURCE,TARGET,FSTYPE,OPTIONS']),
    'database_temp_mount': command(['findmnt', '-T', '/tmp', '--output', 'SOURCE,TARGET,FSTYPE,OPTIONS']),
    'block_devices': command(['lsblk', '-o', 'NAME,TYPE,MODEL,TRAN,SIZE,MOUNTPOINT']),
    'nvme0_model': model_path.read_text().strip() if model_path.exists() else None,
    'nvme0_rotational': rotational_path.read_text().strip() if rotational_path.exists() else None,
    'disk_type': 'Amazon EBS NVMe on ext4; SSD-equivalent per user direction',
    'user_reported_iops': 3000,
    'aws_service_iops_latency_telemetry_collected': False,
    'cpu_affinity_scope': 'test harness process and all its worker threads pinned to the listed four CPUs',
}
(out / 'environment.json').write_text(json.dumps(value, indent=2, sort_keys=True) + '\n')

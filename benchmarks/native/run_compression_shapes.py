#!/usr/bin/env python3
"""Run paired compression-shape measurements under native benchmark guards."""
import argparse
import datetime
import hashlib
import importlib.util
import pathlib
import sys
import time
import traceback

ROOT = pathlib.Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('native_runner', ROOT / 'benchmarks/native/run.py')
b = importlib.util.module_from_spec(spec)
spec.loader.exec_module(b)
p = argparse.ArgumentParser()
p.add_argument('--baseline', required=True, type=pathlib.Path)
p.add_argument('--current', required=True, type=pathlib.Path)
p.add_argument('--output', required=True, type=pathlib.Path)
a = p.parse_args()
config_path = ROOT / 'benchmarks/native/config.json'
config = b.read_json(config_path)
output = b.create_output(a.output)
b.write_json(output / 'config.json', config)
b.write_json(output / 'environment.json', b.environment(config_path, config))
executables = {'baseline': a.baseline.resolve(), 'current': a.current.resolve()}
b.write_json(output / 'executables.json', {k: {'path': str(v), 'sha256': hashlib.sha256(v.read_bytes()).hexdigest()} for k,v in executables.items()})
if not b.passes_start_disk_gate(b.disk_free_bytes(), int(config['resource_budget']['minimum_start_free_bytes'])):
    raise RuntimeError('start disk-space gate failed')
run = b.Runner('formal', config_path, output, config)
scratch = output / 'scratch'
scratch.mkdir()
(scratch / '.native_bench_owned').write_text(output.name + '\n')
try:
    for rep in range(1, 4):
        for shape in ('regular', 'random'):
            order = ('baseline', 'current') if rep % 2 else ('current', 'baseline')
            for version in order:
                database = scratch / f'{shape}-{version}-{rep}'
                run.run_case(f'{shape}_{version}', {'shape': shape, 'version': version,
                             'series': 32, 'points_per_series': 4096, 'round': rep},
                             [executables[version], database, shape], category='compression', timeout=600)
                run.remove_owned(database)
    resource, free = run.sample_resources()
    guard = b.classify_memory_sample(resource, run.initial_memory_failcnt, run.initial_memory_events,
                                     int(config['resource_budget']['memory_max_bytes']))
    run.summary['memory_guard'] = guard
    if guard['fatal'] or free < int(config['resource_budget']['stop_free_bytes']):
        raise RuntimeError('final resource guard failed')
    run.remove_owned(scratch)
    run.write_report()
    run.summary['status'] = 'passed'
    run.summary['finished_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
    run.summary['duration_seconds'] = round(time.monotonic()-run.started, 3)
    run.save_summary()
except BaseException as e:
    run.summary['status'] = 'failed'
    run.summary['error'] = str(e)
    run.save_summary()
    traceback.print_exc()
    sys.exit(1)
finally:
    run.close()

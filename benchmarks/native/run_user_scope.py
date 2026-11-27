#!/usr/bin/env python3
"""Run an already-built native benchmark inside a resource-limited user scope.

Start this script using systemd-run --user --scope with the exact limits in the
native config. The original Runner enforces those limits and all its guards.
"""
import argparse
import importlib.util
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('native_runner', ROOT / 'benchmarks/native/run.py')
b = importlib.util.module_from_spec(spec)
spec.loader.exec_module(b)
p = argparse.ArgumentParser()
p.add_argument('--output', required=True, type=pathlib.Path)
p.add_argument('--build-dir', required=True, type=pathlib.Path)
p.add_argument('--config', type=pathlib.Path, default=ROOT / 'benchmarks/native/config.json')
p.add_argument('--write-only', action='store_true')
a = p.parse_args()
config_path = a.config.resolve()
config = b.read_json(config_path)
b.BUILD = a.build_dir.resolve()
output = b.create_output(a.output)
b.write_json(output / 'config.json', config)
b.write_json(output / 'environment.json', b.environment(config_path, config))
b.write_json(output / 'build-environment.json', {'build_directory': str(b.BUILD), 'build_type': 'Release',
             'note': 'The complete Release build was prepared before entering the scoped runner.'})
try:
    cg, limits = b.enforce_cgroup(config)
    b.write_json(output / 'launch.json', {'launcher': 'user systemd scope', 'limits': limits})
except Exception as e:
    b.write_json(output / 'summary.json', {'schema_version': 1, 'profile': 'formal', 'status': 'failed',
                                          'error': str(e), 'output': str(output)})
    raise
cmd = [sys.executable, str(ROOT / 'benchmarks/native/run.py'), '--inside', 'formal', '--config', str(config_path),
       '--output', str(output), '--build-dir', str(b.BUILD)]
if a.write_only:
    cmd.append('--write-only')
raise SystemExit(subprocess.call(cmd, cwd=ROOT))

#!/usr/bin/env python3
"""Replace this process with a command pinned to the first four allowed CPUs."""
import json
import os
from pathlib import Path
import sys

if len(sys.argv) < 3:
    raise SystemExit('usage: run-pinned4.py ENVIRONMENT_JSON COMMAND [ARG ...]')
environment = json.loads(Path(sys.argv[1]).read_text())
cpus = set(environment['probe_process_cpus'])
if len(cpus) != 4:
    raise SystemExit('environment file does not name exactly four CPUs')
os.sched_setaffinity(0, cpus)
os.execvp(sys.argv[2], sys.argv[2:])

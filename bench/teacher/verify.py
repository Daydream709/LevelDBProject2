"""Verify the entire S9 input after build.sh, optionally under the system cgroup."""

import argparse
import fcntl
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tsdb-benchmark"))
from benchmark.protocol import generate_regular_batch_file


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", nargs="?", type=Path, default=ROOT / "results/teacher")
    parser.add_argument("--scoped", action="store_true", help="check four CPUs and 512 MiB before executing")
    args = parser.parse_args()
    args.output = args.output.resolve()
    with tempfile.TemporaryDirectory(prefix="verify-", dir=args.output) as temp:
        fixture = Path(temp) / "oversized_batch.bin"
        generate_regular_batch_file(
            path=fixture,
            num_series=100,
            points_per_series=263962,
            base_series_id=1,
            base_timestamp=10_000_000,
            ts_step=10,
            value_scale=0.25,
        )
        command = [str(args.output / "verify"), str(fixture), str(Path(temp) / "db")]
        if not args.scoped:
            subprocess.run(command, check=True)
            return
        sys.path.insert(0, str(ROOT / "bench/bulk"))
        import run
        run.REQUEST.parent.mkdir(parents=True, exist_ok=True)
        with (run.REQUEST.parent / "serial.lock").open("a") as lock:
            fcntl.flock(lock.fileno(), fcntl.LOCK_EX)
            out = Path(tempfile.mkdtemp(prefix="verify-scope-", dir=args.output))
            print(out, flush=True)
            run.execute(out, command)
            print((out / "stdout.log").read_text(), end="")


if __name__ == "__main__":
    main()

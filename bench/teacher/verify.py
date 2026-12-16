"""Run inside the 512 MiB scope after build.sh. Use the same output directory."""

import argparse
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
    args = parser.parse_args()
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
        subprocess.run([args.output / "verify", fixture, Path(temp) / "db"], check=True)


if __name__ == "__main__":
    main()

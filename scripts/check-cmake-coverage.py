#!/usr/bin/env python3
"""Check that every tests/*.cpp and bench/*.cpp source is referenced by CMake."""

from pathlib import Path
import re
import sys


ROOT = Path(__file__).resolve().parent.parent
cmake = (ROOT / "CMakeLists.txt").read_text()

test_sources = {path.stem for path in (ROOT / "tests").glob("*.cpp")}
bench_sources = {path.stem for path in (ROOT / "bench").glob("*.cpp")}

mapped_tests = set(re.findall(r"tests/([A-Za-z0-9_]+)\.cpp", cmake))
for variable, names in re.findall(
    r"foreach\(\s*([A-Za-z_][A-Za-z0-9_]*)\s+IN ITEMS\s+([^)]*)\)", cmake
):
    if "${" + variable + "}" in cmake:
        mapped_tests.update(names.split())

mapped_benches = set(re.findall(r"bench/([A-Za-z0-9_]+)\.cpp", cmake))

missing_tests = sorted(test_sources - mapped_tests)
stale_tests = sorted(mapped_tests - test_sources)
missing_benches = sorted(bench_sources - mapped_benches)
stale_benches = sorted(mapped_benches - bench_sources)

print(f"tests: {len(test_sources)} source files, {len(test_sources & mapped_tests)} mapped")
print(f"benchmarks: {len(bench_sources)} source files, {len(bench_sources & mapped_benches)} mapped")
for label, paths in (
    ("unmapped tests", missing_tests),
    ("stale test references", stale_tests),
    ("unmapped benchmarks", missing_benches),
    ("stale benchmark references", stale_benches),
):
    if paths:
        print(f"{label}: {', '.join(paths)}", file=sys.stderr)

sys.exit(bool(missing_tests or stale_tests or missing_benches or stale_benches))

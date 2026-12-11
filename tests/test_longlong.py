"""Small end-to-end tests for the TSBS longlong stage orchestration."""
import importlib.util
import json
import os
import pathlib
import struct
import subprocess
import tempfile
import types
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("longlong_runner", ROOT / "benchmarks/tsbs/run_longlong.py")
longlong = importlib.util.module_from_spec(spec)
spec.loader.exec_module(longlong)


class LocalRunner:
    """Exercise actual commands without pretending to test cgroup enforcement."""
    def __init__(self, profile, config_path, output, config, **kwargs):
        self.output = output
        self.summary = {}

    def save_summary(self):
        pass

    def close(self):
        pass

    def run_case(self, name, params, command, env=None):
        case = self.output / "cases" / (name + "_rep1")
        case.mkdir(parents=True)
        child_env = os.environ.copy()
        if env:
            child_env.update({str(k): str(v) for k, v in env.items()})
        result = subprocess.run([str(x) for x in command], capture_output=True, text=True, env=child_env)
        (case / "stdout.log").write_text(result.stdout + "\n" + result.stderr)
        if result.returncode:
            raise RuntimeError(result.stderr)


class LonglongTest(unittest.TestCase):
    def test_import_prefix_and_source_integrity(self):
        adapter = ROOT / "build/tsdb_tsbs_adapter"
        if not adapter.is_file():
            self.skipTest("build tsdb_tsbs_adapter first")
        with tempfile.TemporaryDirectory() as directory:
            temp = pathlib.Path(directory)
            source = temp / "data"
            subprocess.run(["python3", str(ROOT / "benchmarks/tsbs/generate_longlong_dataset.py"), str(source),
                            "--hosts", "2", "--initial-timestamps", "3", "--total-timestamps", "5",
                            "--query-timestamps", "3", "--reserve-bytes", "0"], check=True)
            before = (source / "initial.bin").read_bytes()
            output = temp / "output"
            output.mkdir()
            db_root = temp / "database-volume"
            db_root.mkdir()
            args = types.SimpleNamespace(config=str(ROOT / "benchmarks/native/config.json"), dataset=str(source),
                query_set=1, until="import", estimated_db_bytes=0, seconds=.1, writers=4, batch=20,
                adapter=str(adapter), import_points=40, profile="long", write_profiling=True, db_root=str(db_root), sync="false")
            with mock.patch.object(longlong.native, "Runner", LocalRunner):
                longlong.execute(args, output)
            result = json.loads((output / "cases/import_rep1/stdout.log").read_text().strip().splitlines()[-1])
            self.assertTrue((db_root / output.name).is_dir())
            self.assertFalse((output / "db").exists())
            self.assertEqual(result["succeeded_points"], 40)
            self.assertFalse(result["sync"])
            self.assertTrue(result["write_profiling"])
            self.assertIn("wal_write", result["profile_at_load_end"])
            self.assertEqual((source / "initial.bin").read_bytes(), before)
            manifest = json.loads((source / "manifest.json").read_text())
            start = manifest["start_ns"]
            subprocess.run([str(adapter), "longlong-query-binary", str(source / "initial.bin"),
                            str(source / "running.bin"), str(db_root / output.name), "10", str(start),
                            str(start + 2 * manifest["interval_ns"]), "2", "384", str(temp / "query.csv")],
                           check=True, capture_output=True)
            args.import_points = 61
            other = temp / "too-large"
            other.mkdir()
            with mock.patch.object(longlong.native, "Runner", LocalRunner):
                with self.assertRaisesRegex(RuntimeError, "dataset contains"):
                    longlong.execute(args, other)
            self.assertFalse((db_root / other.name).exists())
            args.import_points = 40
            low_space = temp / "low-space"
            low_space.mkdir()
            with mock.patch.object(longlong.native, "Runner", LocalRunner), \
                 mock.patch.object(longlong.native, "disk_free_bytes", return_value=0) as space:
                with self.assertRaisesRegex(RuntimeError, "insufficient free space"):
                    longlong.execute(args, low_space)
                space.assert_called_once_with(db_root.resolve())
            self.assertFalse((db_root / low_space.name).exists())
            truncated = temp / "short.bin"
            truncated.write_bytes(before[:24])
            result = subprocess.run([str(adapter), "longlong-load-binary", str(truncated), str(temp / "short-db"),
                                     "4", "20", "384", str(temp / "short.csv"), "0", "0", "0", "2"],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("shorter than point limit", result.stderr)

    def test_generation_refuses_insufficient_space_and_existing_directory(self):
        with tempfile.TemporaryDirectory() as directory:
            temp = pathlib.Path(directory)
            target = temp / "dataset"
            command = ["python3", str(ROOT / "benchmarks/tsbs/generate_longlong_dataset.py"),
                       str(target), "--hosts", "1", "--initial-timestamps", "2",
                       "--total-timestamps", "3", "--query-timestamps", "2"]
            result = subprocess.run([*command, "--reserve-bytes", str(2**62)], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(target.exists())
            target.mkdir()
            marker = target / "keep"
            marker.write_text("unchanged")
            result = subprocess.run([*command, "--reserve-bytes", "0"], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(marker.read_text(), "unchanged")

    def test_monitor_selects_database_disk_when_it_has_less_space(self):
        runner = longlong.native.Runner.__new__(longlong.native.Runner)
        runner.disk_paths = [pathlib.Path("/logs"), pathlib.Path("/db")]
        runner.cg = {}
        runner.lowest_disk = 10000
        runner.peak_disk_used = runner.peak_rss = runner.peak_memory = 0
        runner.max_memory_failcnt = 0
        runner.max_memory_events = {}
        runner.started = 0
        runner.sample_writer = mock.Mock()
        runner.samples = mock.Mock()
        usages = {pathlib.Path("/logs"): (100, 500, 600), pathlib.Path("/db"): (700, 20, 720)}
        with mock.patch.object(longlong.native, "cgroup_sample", return_value={}), \
             mock.patch.object(longlong.native, "process_rss_kib", return_value=0), \
             mock.patch.object(longlong.native, "disk_usage", side_effect=lambda path: usages[path]):
            _, free = runner.sample_resources()
        self.assertEqual(free, 20)
        self.assertEqual(runner.lowest_disk, 20)
        self.assertEqual(runner.sample_writer.writerow.call_args.args[0][-1], "/db")

    def test_resource_limit_validation(self):
        budget = {"memory_max_bytes": 512 * 1024 * 1024, "cpu_quota_percent": 400}
        good = {"memory_max_bytes": budget["memory_max_bytes"], "cpu_quota_cores": 4.0}
        self.assertEqual(longlong.native.limit_validation_errors(good, budget), [])
        self.assertTrue(longlong.native.limit_validation_errors({**good, "cpu_quota_cores": None}, budget))
        self.assertTrue(longlong.native.limit_validation_errors({**good, "memory_max_bytes": None}, budget))
        self.assertTrue(longlong.native.classify_memory_sample(
            {"memory_current_bytes": None, "memory_peak_bytes": None}, None, {},
            budget["memory_max_bytes"])["fatal"])

    def test_v1_peak_accounting_preserves_current_limit_and_oom(self):
        original = longlong.native.classify_memory_sample
        with mock.patch.object(longlong.native, "find_cgroup", return_value={"version": 1}):
            try:
                longlong.install_v1_peak_accounting()
                check = longlong.native.classify_memory_sample
                limit = 536870912
                sample = {"memory_current_bytes": limit, "memory_peak_bytes": limit + 4096,
                          "memory_events": {}, "memory_failcnt": 0}
                self.assertFalse(check(sample, 0, {}, limit)["fatal"])
                self.assertTrue(check({**sample, "memory_current_bytes": limit + 1}, 0, {}, limit)["fatal"])
                self.assertEqual(check({**sample, "memory_peak_bytes": limit + 8192}, 0, {}, limit)["v1_peak_above_limit_bytes"], 8192)
                self.assertTrue(check({**sample, "memory_events": {"oom_kill": 1}}, 0, {}, limit)["fatal"])
            finally:
                longlong.native.classify_memory_sample = original

    def test_stage_selection_and_data_validation(self):
        adapter = ROOT / "build/tsdb_tsbs_adapter"
        if not adapter.is_file():
            self.skipTest("build tsdb_tsbs_adapter first")
        with tempfile.TemporaryDirectory() as directory:
            temp = pathlib.Path(directory)
            source = temp / "data"
            generate = ["python3", str(ROOT / "benchmarks/tsbs/generate_longlong_dataset.py"), str(source),
                        "--hosts", "2", "--initial-timestamps", "3", "--total-timestamps", "5",
                        "--query-timestamps", "3", "--reserve-bytes", "0"]
            subprocess.run(generate, check=True)
            generated = (source / "initial.bin").read_bytes()
            self.assertTrue(any(value != int(value) for _, _, value in struct.iter_unpack("<Qqd", generated)))
            replica = temp / "replica"
            subprocess.run([*generate[:2], str(replica), *generate[3:]], check=True)
            self.assertEqual(generated, (replica / "initial.bin").read_bytes())
            self.assertEqual((source / "running.bin").read_bytes(), (replica / "running.bin").read_bytes())
            for stage, query_set in (("import", 1), ("running", 1), ("query", 1), ("query", 2), ("query", 3)):
                output = temp / f"{stage}-{query_set}"
                output.mkdir()
                args = types.SimpleNamespace(config=str(ROOT / "benchmarks/native/config.json"),
                    dataset=str(source), query_set=query_set, until=stage, estimated_db_bytes=0,
                    seconds=.1, writers=4, batch=20, adapter=str(adapter))
                with mock.patch.object(longlong.native, "Runner", LocalRunner):
                    longlong.execute(args, output)
                self.assertTrue((output / "db").is_dir())
                self.assertEqual((output / "running-latencies.csv").exists(), stage != "import")
                self.assertEqual((output / "query-latencies.csv").exists(), stage == "query")
                if stage == "query" and query_set == 3:
                    q = json.loads((source / "query-3.json").read_text())
                    data = source / "running.bin"
                    content = bytearray(data.read_bytes())
                    value = struct.unpack_from("<d", content, 16)[0]
                    struct.pack_into("<d", content, 16, value + .25)
                    data.write_bytes(content)
                    result = subprocess.run([str(adapter), "longlong-query-binary", str(source / "initial.bin"),
                        str(data), str(output / "db"), ",".join(map(str, q["series_ids"])),
                        str(q["start_ns"]), str(q["end_ns_exclusive"]), "3", "384", str(temp / "mismatch.csv")],
                        capture_output=True, text=True)
                    self.assertEqual(result.returncode, 1)
                    self.assertNotEqual(subprocess.run(["python3", str(ROOT / "benchmarks/tsbs/verify_longlong_dataset.py"), str(source)], capture_output=True).returncode, 0)


if __name__ == "__main__":
    unittest.main()

"""Bounded tests of the reviewed cTrader timing protocol; no market data."""

import argparse
from collections import Counter
import hashlib
from pathlib import Path
import sys
import types
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--sha256", required=True)
    args = parser.parse_args()
    raw = args.source.read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    if digest.lower() != args.sha256.lower():
        raise SystemExit("Reviewed source changed; stop and review it again")
    module = types.ModuleType("reviewed_benchmark_protocol")
    exec(compile(raw, str(args.source), "exec"), module.__dict__)

    class ProtocolTests(unittest.TestCase):
        def test_balanced_positions(self):
            for count in (2, 3, 4, 9):
                with self.subTest(backends=count):
                    names = [str(i) for i in range(count)]
                    orders = module.balanced_orders(names, count * 2, seed=173)
                    for position in range(count):
                        self.assertEqual(Counter(row[position] for row in orders),
                                         Counter({name: 2 for name in names}))

        def test_seed_is_reproducible(self):
            self.assertEqual(module.balanced_orders(["a", "b", "c"], 6, 11),
                             module.balanced_orders(["a", "b", "c"], 6, 11))

        def test_bad_schedule_rejected(self):
            for names, rounds in ((["a"], 2), (["a", "a"], 4),
                                  (["a", "b"], 3), (["a", "b"], 0)):
                with self.subTest(names=names, rounds=rounds):
                    with self.assertRaises(ValueError):
                        module.balanced_orders(names, rounds)

        def test_every_output_checked(self):
            checked = []
            clock = iter(range(0, 100000, 1000))
            with patch.object(module.time, "perf_counter_ns", lambda: next(clock)):
                result = module.paired_benchmark(
                    {"a": lambda: 7, "b": lambda: 7},
                    lambda name, value: checked.append((name, value)),
                    baseline="a", rounds=4, warmups=2)
            self.assertEqual(Counter(name for name, _ in checked), {"a": 6, "b": 6})
            self.assertTrue(all(value == 7 for _, value in checked))
            self.assertEqual(len(result["samples"]), 8)
            self.assertEqual(result["paired_speedups"]["b"]["median_paired_speedup"], 1)

        def test_failure_after_warmup_rejected(self):
            calls = 0

            def candidate():
                nonlocal calls
                calls += 1
                return 7 if calls == 1 else None

            def validate(_, output):
                if output != 7:
                    raise ValueError("invalid measured output")

            with self.assertRaisesRegex(ValueError, "invalid measured output"):
                module.paired_benchmark({"a": lambda: 7, "b": candidate},
                                        validate, baseline="a", rounds=4)

        def test_zero_duration_rejected(self):
            with patch.object(module.time, "perf_counter_ns", lambda: 10):
                with self.assertRaisesRegex(ValueError, "duration"):
                    module.paired_benchmark({"a": lambda: 7, "b": lambda: 7},
                                            lambda *_: None, baseline="a", rounds=4)

        def test_missing_baseline_rejected(self):
            with self.assertRaisesRegex(ValueError, "baseline"):
                module.paired_benchmark({"a": lambda: 7, "b": lambda: 7},
                                        lambda *_: None, baseline="missing", rounds=4)

    result = unittest.TextTestRunner(verbosity=2).run(
        unittest.defaultTestLoader.loadTestsFromTestCase(ProtocolTests))
    print(f"source_sha256={digest}; tests={result.testsRun}; success={result.wasSuccessful()}")
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    raise SystemExit(main())

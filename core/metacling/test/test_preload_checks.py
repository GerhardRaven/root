# Copyright (C) CERN for the benefit of the ROOT project.
# For the licensing terms see $ROOTSYS/LICENSE.

import signal
import subprocess
import tempfile
import unittest
from pathlib import Path

from unittest.mock import Mock, patch

from check_preload import bounded, check_override, collect_startup, compiler_observed, task_cap, verify_shells


class PreloadChecks(unittest.TestCase):
    trace = """1: calling init: /build/libHist.so
2: initialize program: sh
2: calling init: /build/libHist.so
3: initialize program: /bin/sh
"""

    def test_require_bounded_tasks(self):
        self.assertTrue(bounded("12"))
        for limit in ("", "max", "0", "17"):
            self.assertFalse(bounded(limit))

    def test_nested_task_cap(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "test mount"
            group = root / "job"
            group.mkdir(parents=True)
            mount = str(root).replace(" ", r"\040")
            mounts = f"1 0 0:1 /ci {mount} rw - cgroup2 cgroup rw"
            (root / "pids.max").write_text("max")
            (group / "pids.max").write_text("12")
            self.assertTrue(task_cap("0::/ci/job", mounts))
            self.assertTrue(task_cap("0::/ci/job/test", mounts))
            self.assertFalse(task_cap("0::/ci", mounts))
            self.assertFalse(task_cap("0::/ci/other", mounts))
            self.assertFalse(task_cap("0::/../ci/job", mounts))

    def test_unwrapped_compiler(self):
        self.assertEqual(verify_shells(self.trace, "1", "2"), {"3"})
        with self.assertRaisesRegex(ValueError, "unexpected libHist"):
            verify_shells(self.trace + "3: calling init: /build/libHist.so\n", "1", "2")

    def test_compiler_override_without_path_wrapper(self):
        self.assertFalse(compiler_observed(self.trace, set()))
        for program in ("/usr/bin/x86_64-linux-gnu-g++-14", "/build/bin/clang", "c++"):
            observed = compiler_observed(self.trace + f"4: initialize program: {program}\n", set())
            self.assertTrue(observed)
            with self.assertRaisesRegex(SystemExit, "despite the override"):
                check_override(Mock(return_value=observed), ["/include"])

    @patch("os.killpg")
    def test_startup_timeout(self, kill):
        proc = Mock(pid=42)
        proc.communicate.side_effect = [subprocess.TimeoutExpired("root", 8), ("", "loader diagnostics")]
        with self.assertRaisesRegex(SystemExit, "timed out: loader diagnostics"):
            collect_startup(proc, "startup")
        kill.assert_called_once_with(42, signal.SIGKILL)
        self.assertEqual(proc.communicate.call_count, 2)

    def test_override_requires_observed_baseline(self):
        probe = Mock(return_value=False)
        with patch("builtins.print") as output:
            check_override(probe, ["/include"])
            output.assert_called_once_with("SKIP: no baseline compiler probe")
        self.assertEqual(probe.call_count, 1)
        probe.side_effect = [True, False]
        check_override(probe, ["/include"])
        self.assertEqual(probe.call_args.kwargs["CLING_CPPSYSINCL"], "/include")

    def test_missing_user_shell(self):
        with self.assertRaisesRegex(ValueError, "missing loader"):
            verify_shells(self.trace, "1", None)


if __name__ == "__main__":
    unittest.main()

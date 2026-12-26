# Copyright (C) CERN for the benefit of the ROOT project.
# For the licensing terms see $ROOTSYS/LICENSE.

"""Check both Core and Cling discovery during real ROOT startup on Linux."""

import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
from pathlib import Path


def bounded(limit):
    return limit.isdecimal() and 0 < int(limit) <= 16


def task_cap(cgroups, mounts):
    """Check the current cgroup and its visible ancestors, including bind mounts."""
    current = next((Path(line[3:]) for line in cgroups.splitlines() if line.startswith("0::/")), None)
    if current is None or ".." in current.parts:
        return False
    for line in mounts.splitlines():
        if " - cgroup2 " not in line:
            continue
        root, mount = (Path(re.sub(r"\\([0-7]{3})", lambda m: chr(int(m[1], 8)), field))
                       for field in line.split()[3:5])
        if not current.is_relative_to(root):
            continue
        relative = current.relative_to(root)
        for directory in (relative, *relative.parents):
            try:
                if bounded((mount / directory / "pids.max").read_text().strip()):
                    return True
            except OSError:
                continue
    return False


def verify_shells(trace, root_pid, user_pid):
    loaded = set(re.findall(r"(\d+):\s+calling init: .*/libHist\.so\b", trace))
    shells = set(re.findall(r"(\d+):\s+initialize program: (?:/bin/)?sh\b", trace))
    if root_pid not in loaded or user_pid not in shells & loaded:
        raise ValueError("missing loader evidence for ROOT or the user shell")
    # Include absolute and sibling compiler probes that bypass PATH wrappers.
    discovery = shells - {user_pid}
    if discovery & loaded:
        raise ValueError(f"unexpected libHist in shell(s) {discovery & loaded}")
    return discovery


def compiler_observed(trace, wrapped):
    # Absolute and sibling compilers bypass PATH. Match the executable rather
    # than counting unrelated shells launched during interpreter startup.
    return bool(wrapped or re.search(
        r"\d+:\s+initialize program: (?:.*/)?(?:[\w.-]+-)?(?:clang\+\+|clang|g\+\+|gcc|c\+\+|icpx)(?:-[\d.]+)?$",
        trace, re.MULTILINE))


def collect_startup(proc, label):
    # Leave time for cleanup within the 30 s CTest limit (up to three runs).
    try:
        return proc.communicate(timeout=8)
    except subprocess.TimeoutExpired as error:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        _, trace = proc.communicate()
        raise SystemExit(f"{label}: ROOT startup timed out: {trace[-2000:]}") from error


def check_override(check, headers):
    overrides = dict(ROOT_LDSYSPATH="/ROOT test path", CLING_LDSYSPATH="")
    if not headers:
        print("SKIP: no independent compiler include paths")
    elif not check("library paths cached", **overrides):
        print("SKIP: no baseline compiler probe")
    elif check("cached", **overrides, CLING_CPPSYSINCL=headers[0]):
        sys.exit("cached: compiler ran despite the override")


def main():
    try:
        glibc = os.confstr("CS_GNU_LIBC_VERSION")
    except (ValueError, OSError):
        glibc = None
    if not glibc:
        print("SKIP: requires glibc loader diagnostics")
        sys.exit(0)

    # A timeout alone cannot bound the number of tasks during startup.
    try:
        limited = task_cap(Path("/proc/self/cgroup").read_text(), Path("/proc/self/mountinfo").read_text())
    except OSError:
        limited = False
    if not limited:
        print("SKIP: requires a dedicated cgroup v2 with pids.max <= 16")
        return

    root, hist, compiler_arg, *options = sys.argv[1:]
    compiler = compiler_arg.removeprefix("--compiler=")
    base = dict(os.environ, LD_DEBUG="files")
    for key in ("ROOT_LDSYSPATH", "CLING_LDSYSPATH", "CLING_CPPSYSINCL", "LD_DEBUG_OUTPUT"):
        base.pop(key, None)


    def has_libc(directory):
        return directory and (Path(directory) / "libc.so.6").is_file()


    # Keep build and dependency paths, but don't let them satisfy the system lookup.
    for key in ("LD_LIBRARY_PATH", "ROOT_LIBRARY_PATH"):
        if key in base:
            base[key] = ":".join(d for d in base[key].split(":") if d and not has_libc(d))

    expression = """
    auto value = std::vector<int>{42}.at(0);
    auto preload = gSystem->Getenv("LD_PRELOAD");
    auto paths = std::string(gSystem->GetDynamicPath());
    // A user command is not a discovery probe. It should retain the environment.
    if (gSystem->Exec("echo USER_SHELL_PID=$$") != 0)
        gSystem->Exit(3);
    std::cout << "CORE_PATHS=" << paths << std::endl;
    if (!gSystem->Getenv("CLING_LDSYSPATH") && gInterpreter->Load("libc.so.6", true) < 0)
        gSystem->Exit(2);
    bool overridden = paths.find("/ROOT test path") != std::string::npos;
    gSystem->Exit(value != 42 || !preload || std::string(preload) != gSystem->Getenv("EXPECTED_HIST")
                  || overridden != bool(gSystem->Getenv("ROOT_LDSYSPATH")));
    """


    def record_probe(directory, name, kind):
        # The shell may exec the tool in place or wait for it in a child.
        tool = shutil.which(name)
        if not tool or Path(name).name != name:
            return False
        wrapper = Path(directory) / name
        wrapper.write_text(
            "#!/bin/sh\n"
            'case "$*" in\n'
            f'  /dev/null|*"-xc++ -E -v /dev/null") echo "{kind} $$ $PPID" >> "$PROBE_LOG" ;;\n'
            "esac\n"
            f'exec {shlex.quote(tool)} "$@"\n'
        )
        wrapper.chmod(0o700)
        return True


    def check(label, **overrides):
        probe_log.write_text("")
        # Check loader events before any shell assignments can mask inheritance.
        with subprocess.Popen(
            [root, "-n", "-l", "-b", "-q", "-e", expression], env={**base, **overrides},
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace", start_new_session=True
        ) as proc:
            output, trace = collect_startup(proc, label)
            if proc.returncode:
                sys.exit(f"{label}: ROOT exited with {proc.returncode}: {trace[-2000:]}")

        # Compiler discovery captures its own stderr. Use glibc's per-process
        # logs so even an absolute compiler invocation remains observable.
        for path in Path(tmp).glob("loader.*"):
            trace += "\n" + path.read_text(errors="replace")
            path.unlink()

        if "ROOT_LDSYSPATH" not in overrides:
            paths = re.search(r"^CORE_PATHS=(.*)$", output, re.MULTILINE)
            if not paths or not any(map(has_libc, paths[1].split(":"))):
                sys.exit(f"{label}: no system library directory in {output}")

        user = re.search(r"^USER_SHELL_PID=(\d+)$", output, re.MULTILINE)
        shells = verify_shells(trace, str(proc.pid), user[1] if user else None)
        probes = {"library": set(), "compiler": set()}
        for line in probe_log.read_text().splitlines():
            kind, child, parent = line.split()
            pid = child if parent == str(proc.pid) else parent
            if pid not in shells:
                sys.exit(f"{label}: {kind} probe shell {pid} missing or loaded libHist")
            probes[kind].add(pid)

        expected = sum(key not in overrides for key in ("ROOT_LDSYSPATH", "CLING_LDSYSPATH"))
        if len(probes["library"]) != expected:
            sys.exit(f"{label}: expected {expected} library probes, got {probes['library']}")
        observed = compiler_observed(trace, probes["compiler"])
        print(f"{label}: verified {expected} library probes; compiler observed: {observed}")
        return observed


    # The loader splits LD_PRELOAD on spaces and colons, even inside quotes.
    with tempfile.TemporaryDirectory() as tmp:
        if " " in tmp or ":" in tmp or not os.access(tmp, os.X_OK):
            print("SKIP: requires a loader-compatible temporary directory")
            return
        alias = os.path.join(tmp, "libHist.so")
        os.symlink(os.path.abspath(hist), alias)
        base.update(LD_PRELOAD=alias, EXPECTED_HIST=alias)

        probe_log = Path(tmp) / "probes"
        if not record_probe(tmp, "ls", "library"):
            sys.exit("Cannot locate ls for library discovery")
        if not os.access(Path(tmp) / "ls", os.X_OK):
            print("SKIP: requires executable temporary files")
            return
        if compiler:
            record_probe(tmp, compiler, "compiler")
        base.update(PROBE_LOG=str(probe_log), PATH=tmp + os.pathsep + os.environ["PATH"])
        if options:
            if options[0] != "--check-override":
                sys.exit("Unexpected argument: " + options[0])
            # Library discovery itself consumes loader diagnostics on stderr.
            # Redirect only when both library paths are supplied.
            base["LD_DEBUG_OUTPUT"] = os.path.join(tmp, "loader")
            return check_override(check, options[1:])
        check("Core discovery", CLING_LDSYSPATH="")
        check("Cling discovery", ROOT_LDSYSPATH="/ROOT test path")
        check("normal startup")


if __name__ == "__main__":
    main()

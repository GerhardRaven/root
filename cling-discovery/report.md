# Recursive initialization during ROOT and Cling discovery on Linux

[Proposed fix](https://github.com/GerhardRaven/root/tree/codex/cling-isolate-discovery) | [Draft PR description](draft-pr.md)

During a run with ROOT 6.42.02 on x86-64 Linux, an application was launched with ROOT-linked libraries preloaded. The shared host experienced severe process exhaustion. A saved process snapshot showed nested shells and 8,343 shells matching discovery commands: 5,927 library-path probes and 2,416 compiler include-path probes. These are snapshot counts, not direct children of a single invocation. The library probe is shared by ROOT and Cling, so the command alone does not distinguish them.

The likely cause is inherited LD_PRELOAD. A library that starts the interpreter when loaded can do so again in a discovery shell before it executes any command. Assignments inside the shell command therefore come too late. I have not reproduced the process storm or established an impact beyond local resource exhaustion.

I prepared six commits based on ROOT master 74863e78:

1. 41b26530: Share POSIX discovery, loader path parsing and failure reporting. Filter LD_PRELOAD before launching internal Linux discovery shells, leaving the parent unchanged.
2. 5a6e9431: Fix the pre-existing verbose SplitPaths loop before reusing it for configured directories.
3. 8504446d: Use shared discovery for Core and Cling; use LLVM executable lookup and platform-specific configured paths. Share filtered build flags and explicit compiler arguments between configuration and runtime, separate override selection from execution, quote compiler paths and distinguish failed library discovery from an empty override.
4. 8591067b: Use the ordinary pipe for empty or absent LD_PRELOAD, isolate pipe handling in a private header, share interrupted reads and handle descriptors above lowered soft and hard limits.
5. c7aedeb7: Bound each startup attempt and exercise real ROOT startup with libHist in a bounded cgroup and check loader evidence, including shells not seen by PATH wrappers.
6. 55f05163: Fix the pre-existing dynamic path reset, serialize path changes with ROOT's system mutex and return a per-thread snapshot.

Commits 2 and 6 address independent pre-existing defects, not causes of the original incident.

In an earlier negative control in an offline Ubuntu 24.04 ARM64 container I kept the consolidated Cling changes and rebuilt libCore twice. With only TUnixSystem.cxx restored to master, the regression failed because one shell initialized libHist. With the full fix restored it passed: ROOT loaded libHist and none of three observed shells did. Both runs peaked at nine tasks under a container limit of 12, with no limit hits. This tests inheritance, not the original incident's full initialization sequence.

Ubuntu 24.04 ARM64, offline, minimal ROOT with bundled LLVM/Clang. Cling lit: 195 discovered, 169 passed, 11 expected failures, 15 unsupported. All 81 enabled ROOT-side GoogleTests passed, including 23 discovery tests. TClingCallFunc.DISABLED_OverloadedTemplate remains disabled upstream. The CMake check and seven Python fixture tests passed. The concurrent dynamic-path test checks both published states before racing reads against resets. It also passed 25 additional runs with ROOT thread safety enabled.

The dedicated GitHub workflow requires both startup tests to run. The report check was validated locally against passing and skipped JUnit results; the hosted workflow has not yet run. The two real-library tests skip unless a visible cgroup v2 task limit is at most 16. In the separate 12-task Linux container all five startup configurations passed (peak 7). The compiler override test skips separately if the baseline is unobservable. Normal startup verified two library probes and compiler execution. A separate run without the compiler wrapper confirmed compiler execution before the override and suppression afterwards (peak 6 tasks). The user shell retained libHist. Absolute and sibling compiler suppression is covered by direct unit tests, independently of PATH wrapper coverage.

On glibc 2.34+ discovery uses a close-from action. Otherwise, procfs enumeration is a snapshot; if the listing is unavailable, the filtered probe fails before spawn. Some libcs may reject close actions above the soft limit. Callers must keep the environment stable during discovery. On the procfs fallback, concurrent descriptor creation must use close-on-exec or be serialized with discovery. No older-libc, external Cling or full macOS build was run on this revision.

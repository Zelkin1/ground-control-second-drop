"""This script runs clang-tidy on the C sources of the mod, the simulator, and the tests.

Each source is checked with the checks in `.clang-tidy` and the compiler flags of its build. The
files run in parallel, one for each processor core. Each finding is printed once, and the script
exits with status 1 when there is a finding or when clang-tidy could not check a file. It uses
the Windows clang-tidy of the project toolchain.

Usage: python -I tools/check_lint.py
"""
import os
import pathlib
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

PROJECT_FOLDER = pathlib.Path(__file__).resolve().parent.parent  # This script is in `tools`.
CLANG_TIDY = PROJECT_FOLDER / "tools" / "toolchain" / "llvm-mingw" / "bin" / "clang-tidy.exe"
PATHFINDING_DIR = "mod/pathfinding"
COMMON_FLAGS = ["--target=i686-w64-mingw32", "-std=c11", "-msse2", "-msse4.1", "-mfpmath=sse"]
# These flags and include folders repeat those of `mod/build.sh`, `simulator/build.sh`, and
# `tests/run_tests.sh`. Without a folder, clang-tidy would fail with "file not found".
MOD_FLAGS = [*COMMON_FLAGS, "-mstackrealign", "-DGCSD", "-Imod/base", "-Imod/core", "-Imod/game",
             "-Imod/loader", "-Imod/gameplay", "-Imod/graphics", "-Imod/graphics/fog",
             "-Imod/graphics/grass", "-Imod/interface", "-Imod/sound", f"-I{PATHFINDING_DIR}",
             f"-I{PATHFINDING_DIR}/game", f"-I{PATHFINDING_DIR}/formation",
             f"-I{PATHFINDING_DIR}/neural", "-Ibuild/mod/generated"]
SIMULATOR_FLAGS = [*COMMON_FLAGS, "-Imod/base", "-Imod/game", f"-I{PATHFINDING_DIR}",
                   f"-I{PATHFINDING_DIR}/game", f"-I{PATHFINDING_DIR}/formation",
                   f"-I{PATHFINDING_DIR}/route", f"-I{PATHFINDING_DIR}/groups",
                   f"-I{PATHFINDING_DIR}/neural", "-Isimulator/src"]
TEST_FLAGS = [*COMMON_FLAGS, "-Imod/base", "-Imod/game", "-Imod/core", "-Imod/interface",
              "-Imod/graphics/grass", f"-I{PATHFINDING_DIR}", f"-I{PATHFINDING_DIR}/game",
              f"-I{PATHFINDING_DIR}/formation", f"-I{PATHFINDING_DIR}/groups",
              f"-I{PATHFINDING_DIR}/coordination", "-Itests"]
# A clang-tidy diagnostic starts with "path:line:column: severity: ". Its other lines show the
# source line and the notes. Only warnings and errors count as findings.
DIAGNOSTIC_PATTERN = re.compile(r"^(?:[A-Za-z]:)?[^:\n]+:\d+:\d+: (?:warning|error|note): ")
SEVERE_PATTERN = re.compile(r": (?:warning|error): ")


def list_mod_sources():
    """`list_mod_sources` returns the sources that `mod/build.sh` compiles into the core and the
    switches doc tool. Like the build, it takes every mod source outside the pathfinding folder,
    then the pathfinding sources of the core and those that `sources.txt` lists.
    """
    sources_list_path = PROJECT_FOLDER / PATHFINDING_DIR / "sources.txt"
    shared_names = sources_list_path.read_text(encoding="utf-8").split()
    feature_sources = [path for path in sorted((PROJECT_FOLDER / "mod").rglob("*.c"))
                       if not path.is_relative_to(PROJECT_FOLDER / PATHFINDING_DIR)]
    pathfinding_names = ["bridge.c", "groups/group_order.c", *shared_names]
    pathfinding_sources = [PROJECT_FOLDER / PATHFINDING_DIR / name for name in pathfinding_names]
    switches_doc_source = PROJECT_FOLDER / "tools" / "mod" / "write_switches_doc.c"
    return [*feature_sources, *pathfinding_sources, switches_doc_source]


def list_jobs():
    """`list_jobs` pairs each source to check with the compiler flags of its build.

    The shared pathfinding sources are checked once, with the mod flags. The simulator adds only
    its own sources and `route/path_search.c`, a pathfinding source outside the core.
    """
    simulator_sources = [*sorted((PROJECT_FOLDER / "simulator" / "src").rglob("*.c")),
                         PROJECT_FOLDER / PATHFINDING_DIR / "route" / "path_search.c"]
    test_sources = sorted((PROJECT_FOLDER / "tests").glob("*.c"))
    jobs = [(path, MOD_FLAGS) for path in list_mod_sources()]
    jobs += [(path, SIMULATOR_FLAGS) for path in simulator_sources]
    jobs += [(path, TEST_FLAGS) for path in test_sources]
    return jobs


def run_clang_tidy(job):
    """`run_clang_tidy` checks one (path, flags) job and returns the exit code, the output with
    the diagnostics, and the error output of clang-tidy.
    """
    path, flags = job
    # All cores run clang-tidy at once. At normal priority, the computer would respond slowly.
    priority = subprocess.BELOW_NORMAL_PRIORITY_CLASS
    result = subprocess.run([str(CLANG_TIDY), "--quiet", str(path), "--", *flags],
                            cwd=PROJECT_FOLDER, capture_output=True, encoding="utf-8",
                            errors="replace", creationflags=priority)
    return result.returncode, result.stdout, result.stderr


def split_findings(output):
    """`split_findings` splits the clang-tidy output into findings, each a list of lines. A
    finding starts at a warning or error line and holds the lines up to the next one, including
    the notes.
    """
    findings = []
    for line in output.splitlines():
        if DIAGNOSTIC_PATTERN.match(line) and SEVERE_PATTERN.search(line):
            findings.append([line])
        elif findings:
            findings[-1].append(line)
    return findings


def normalize_finding_key(first_line):
    """`normalize_finding_key` returns the file, line, column, and message of a finding. The
    path is made absolute and lowercase. Otherwise, one finding could get two keys when two
    sources name its header with different paths or letter case.
    """
    location, _, message = first_line.partition(": ")
    path_text, line, column = location.rsplit(":", 2)
    path = pathlib.Path(path_text)
    if not path.is_absolute():
        path = PROJECT_FOLDER / path
    return (str(path.resolve()).lower(), line, column, message)


def main():
    """`main` checks all sources in parallel, prints each finding once, and returns the exit
    status: 0 when all files pass, 1 on a finding or a file that was not checked.
    """
    if sys.argv[1:]:
        print("usage: python -I tools/check_lint.py")
        return 2

    # Check all sources in parallel.
    jobs = list_jobs()
    with ThreadPoolExecutor(max_workers=os.cpu_count()) as pool:
        results = list(pool.map(run_clang_tidy, jobs))

    # Print each finding once. clang-tidy reports a header finding again for each source that
    # includes the header. A file that fails without findings is reported as not checked.
    seen_keys = set()
    finding_count = 0
    failed_paths = []
    for (path, _), (return_code, output, errors) in zip(jobs, results):
        findings = split_findings(output)
        for finding in findings:
            key = normalize_finding_key(finding[0])
            if key in seen_keys:
                continue
            seen_keys.add(key)
            finding_count += 1
            print("\n".join(finding))
        if return_code and not findings:
            failed_paths.append(path)
            print(errors.strip() or output.strip())
    if finding_count or failed_paths:
        print(f"lint check failed: {finding_count} findings, "
              f"{len(failed_paths)} files not checked")
        return 1
    print(f"{len(jobs)} files checked")
    return 0


if __name__ == "__main__":
    sys.exit(main())

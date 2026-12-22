"""This script runs clang-tidy on the C++ sources of the mod and the simulator.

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
CPP_STANDARD_FLAGS = ["-std=c++23", "-fno-exceptions", "-fno-rtti"]
COMMON_FLAGS = ["--target=i686-w64-mingw32", "-msse2", "-msse4.1", "-mfpmath=sse"]
# These flags and include folders repeat those of `mod/build.sh` and `simulator/build.sh`.
# Without a folder, clang-tidy would fail with "file not found".
MOD_FLAGS = [*COMMON_FLAGS, *CPP_STANDARD_FLAGS, "-mstackrealign", "-DGCSD", "-Imod/base", "-Imod/core", "-Imod/game",
             "-Imod/loader", "-Imod/gameplay", "-Imod/graphics", "-Imod/graphics/fog",
             "-Imod/graphics/grass", "-Imod/interface", "-Imod/sound", f"-I{PATHFINDING_DIR}",
             f"-I{PATHFINDING_DIR}/game", f"-I{PATHFINDING_DIR}/formation",
             f"-I{PATHFINDING_DIR}/neural", "-Ibuild/mod/generated"]
SIMULATOR_FLAGS = [*COMMON_FLAGS, *CPP_STANDARD_FLAGS, "-Imod/base", "-Imod/game",
                   f"-I{PATHFINDING_DIR}", f"-I{PATHFINDING_DIR}/game",
                   f"-I{PATHFINDING_DIR}/formation",
                   f"-I{PATHFINDING_DIR}/route", f"-I{PATHFINDING_DIR}/groups",
                   f"-I{PATHFINDING_DIR}/neural", "-Isimulator/src"]
# A clang-tidy diagnostic starts with "path:line:column: severity: ". Its other lines show the
# source line and the notes. Only warnings and errors count as findings.
DIAGNOSTIC_PATTERN = re.compile(r"^(?:[A-Za-z]:)?[^:\n]+:\d+:\d+: (?:warning|error|note): ")
SEVERE_PATTERN = re.compile(r": (?:warning|error): ")


def list_mod_sources():
    """`list_mod_sources` returns the sources that `mod/build.sh` compiles into the core and the
    switches doc tool: the mod sources outside pathfinding, then the core and shared pathfinding.
    """
    sources_list_path = PROJECT_FOLDER / PATHFINDING_DIR / "sources.txt"
    shared_names = sources_list_path.read_text(encoding="utf-8").split()
    folder = PROJECT_FOLDER / "mod"
    paths = sorted(folder.rglob("*.cpp"))
    feature_sources = [path for path in paths
                       if not path.is_relative_to(PROJECT_FOLDER / PATHFINDING_DIR)]
    pathfinding_names = ["bridge.cpp", "groups/group_order.cpp", *shared_names]
    pathfinding_sources = [PROJECT_FOLDER / PATHFINDING_DIR / name for name in pathfinding_names]
    source = PROJECT_FOLDER / "tools" / "mod" / "write_switches_doc.cpp"
    return [*feature_sources, *pathfinding_sources, source]


def list_jobs():
    """`list_jobs` pairs each source to check with the compiler flags of its build.

    The shared pathfinding sources are checked once, with the mod flags. The simulator adds only
    its own sources and `route/path_search.cpp`, a pathfinding source outside the core.
    """
    simulator_sources = [*sorted((PROJECT_FOLDER / "simulator" / "src").rglob("*.cpp")),
                         PROJECT_FOLDER / PATHFINDING_DIR / "route" / "path_search.cpp"]
    jobs = [(path, MOD_FLAGS) for path in list_mod_sources()]
    jobs += [(path, SIMULATOR_FLAGS) for path in simulator_sources]
    return jobs


def run_clang_tidy(job):
    """`run_clang_tidy` checks one (path, flags) job and returns the exit code, the output with
    the diagnostics, and the error output of clang-tidy.
    """
    path, flags = job

    # All cores run clang-tidy at once. At normal priority, the computer would respond slowly.
    priority = subprocess.BELOW_NORMAL_PRIORITY_CLASS
    result = subprocess.run([str(CLANG_TIDY), "--quiet", "--experimental-custom-checks", str(path),
                             "--", *flags],
                            cwd=PROJECT_FOLDER, capture_output=True, encoding="utf-8",
                            errors="replace", creationflags=priority)
    return result.returncode, result.stdout, result.stderr


def split_findings(output):
    """`split_findings` splits the clang-tidy output into findings, each a list of lines from a
    warning or error line up to the next one, notes included.
    """
    findings = []
    for line in output.splitlines():
        if DIAGNOSTIC_PATTERN.match(line) and SEVERE_PATTERN.search(line):
            findings.append([line])
        elif findings:
            findings[-1].append(line)
    return findings


def normalize_finding_key(first_line):
    """`normalize_finding_key` returns the file, line, column, and message of a finding, with the
    path absolute and lowercase, so that two spellings of one header path give one key.
    """
    location, _, message = first_line.partition(": ")
    text, line, column = location.rsplit(":", 2)
    path = pathlib.Path(text)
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
    keys = set()
    count = 0
    paths = []
    for (path, _), (code, output, errors) in zip(jobs, results):
        findings = split_findings(output)
        for finding in findings:
            key = normalize_finding_key(finding[0])
            if key in keys:
                continue
            keys.add(key)
            count += 1
            print("\n".join(finding))
        if code and not findings:
            paths.append(path)
            print(errors.strip() or output.strip())
    if count or paths:
        print(f"lint check failed: {count} findings, "
              f"{len(paths)} files not checked")
        return 1
    print(f"{len(jobs)} files checked")
    return 0


if __name__ == "__main__":
    sys.exit(main())

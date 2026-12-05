# check_format.py checks the layout of the C sources and headers in the mod, simulator, tests, and
# tools/mod folders against the .clang-format file in the project root. With `--fix`, it formats
# the files in place instead. The exit status is 1 when the check fails and 2 for wrong arguments.
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
# The clang-format of the pinned llvm-mingw release in tools/toolchain. CI unzips the same release
# there. Another clang-format version could lay out the same code differently.
CLANG_FORMAT = ROOT / "tools" / "toolchain" / "llvm-mingw" / "bin" / "clang-format.exe"
SOURCE_ROOTS = [ROOT / "mod", ROOT / "simulator" / "src", ROOT / "tests", ROOT / "tools" / "mod"]
SOURCE_SUFFIXES = {".c", ".h"}


# `list_sources` lists the C sources and headers under the source folders, sorted by path within
# each folder.
def list_sources():
    sources = []
    for source_root in SOURCE_ROOTS:
        paths = sorted(source_root.rglob("*"))
        sources.extend(path for path in paths
                       if path.suffix in SOURCE_SUFFIXES and path.is_file())
    return sources


# `main` runs clang-format on all sources, and returns the exit status. Without `--fix`,
# clang-format reports each layout difference as an error and changes no file.
def main():
    arguments = sys.argv[1:]
    if arguments not in ([], ["--fix"]):
        print("usage: python -I tools/check_format.py [--fix]")
        return 2
    sources = [str(path) for path in list_sources()]
    mode = ["-i"] if arguments == ["--fix"] else ["--dry-run", "--Werror"]
    result = subprocess.run([str(CLANG_FORMAT), *mode, *sources], cwd=ROOT)
    if result.returncode:
        print("format check failed: run python -I tools/check_format.py --fix")
        return 1
    print(f"{len(sources)} files formatted" if mode == ["-i"] else f"{len(sources)} files checked")
    return 0


if __name__ == "__main__":
    sys.exit(main())

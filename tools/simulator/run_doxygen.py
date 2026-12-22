"""This script runs Doxygen on the C++ sources of the simulator and writes the HTML documentation
to build/doxygen/html (start page: index.html).

It reads simulator/Doxyfile and adds two settings that depend on this machine:
- `INPUT_FILTER`: a command that runs tools/simulator/doxygen_filter.py with the Python that runs
  this script. The filter turns the plain comments into Doxygen comments while Doxygen reads each
  file.
- `DOT_PATH`: the bin folder of the newest Graphviz in tools/toolchain/, for the call graphs.
Doxygen itself is the newest tools/toolchain/doxygen-*/doxygen.exe. It runs from the project root.
Otherwise, the relative paths in simulator/Doxyfile would not resolve.

Usage: python -I tools/simulator/run_doxygen.py
"""
import subprocess
import sys
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[2]  # This script is in tools/simulator.
TOOLCHAIN = PROJECT / "tools" / "toolchain"
# Relative: Doxygen passes the filter to the shell.
FILTER = Path("tools") / "simulator" / "doxygen_filter.py"


def find_newest(pattern):
    """`find_newest` returns the match of `pattern` under tools/toolchain/ that sorts last by
    name, or exits with a message."""
    matches = sorted(TOOLCHAIN.glob(pattern))
    if not matches:
        sys.exit(f"run_doxygen: nothing matches tools/toolchain/{pattern}")
    return matches[-1]


doxygen = find_newest("doxygen-*/doxygen.exe")
dot_dir = find_newest("graphviz-*/*/bin")
config = (PROJECT / "simulator" / "Doxyfile").read_text(encoding="utf-8")
config += f"\nINPUT_FILTER = \"{Path(sys.executable).as_posix()} -I {FILTER.as_posix()}\"\n"
config += f"DOT_PATH = \"{dot_dir.as_posix()}\"\n"  # Absolute: dot runs in the output folder.
(PROJECT / "build" / "doxygen").mkdir(parents=True, exist_ok=True)
subprocess.run([str(doxygen), "-"], input=config, text=True, cwd=PROJECT, check=True)
warnings = (PROJECT / "build" / "doxygen" / "warnings.txt").read_text(encoding="utf-8").strip()
warning_count = len(warnings.splitlines()) if warnings else 0
print(f"wrote build/doxygen/html/index.html ({warning_count} warning lines in warnings.txt)")

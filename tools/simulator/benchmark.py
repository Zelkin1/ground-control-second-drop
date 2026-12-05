"""This script compares the moving tick times of two simulator builds.

It runs both builds in coord mode with seeds 0 to `SEED_COUNT` - 1, and averages the mean moving
tick time of each scenario over the seeds. Seed 0 places the units as the scenario defines them.
The runs go one at a time; parallel runs would share the processor cores and make the timings
unsteady. The script exits with status 1 when the new build is more than `MAX_SLOWDOWN_SHARE`
slower in total.

Usage: python -I tools/simulator/benchmark.py OLD_SIM_EXE NEW_SIM_EXE
"""
import re
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

PROJECT_FOLDER = Path(__file__).resolve().parents[2]  # This script is in `tools/simulator`.
SEED_COUNT = 3
# The runs turn off the set-up threads; otherwise, thread scheduling could make the tick times
# vary between runs.
RUN_ARGUMENTS = ["--avoid", "coord", "--setupthreads", "false"]
MAX_SLOWDOWN_SHARE = 0.30  # The new build fails when its total time is 30% above the old one.
# `sim.exe` prints one timing line per scenario. Group 1 is the scenario name, and group 3 is the
# mean moving tick time in microseconds.
TIMING_PATTERN = re.compile(r"^timing (\S+) (\S+): moving ticks mean (\d+) us, max (\d+) us; "
                            r"order ticks max (\d+) us", re.MULTILINE)


def run_timed(exe, seed):
    """`run_timed` runs the simulator `exe` with one seed and returns a dict that maps each
    scenario name to its mean moving tick time in microseconds.
    """
    command = [str(Path(exe).resolve()), "--seed", str(seed), *RUN_ARGUMENTS]
    result = subprocess.run(command, cwd=PROJECT_FOLDER, capture_output=True, text=True,
                            check=True)
    means = {}
    for match in TIMING_PATTERN.finditer(result.stderr):
        means[match.group(1)] = int(match.group(3))
    return means


def measure(exes):
    """`measure` runs each simulator in `exes` with every seed and returns, for each simulator, a
    dict that maps each scenario name to its mean moving tick times summed over the seeds.
    """
    sums = [defaultdict(int) for _ in exes]
    # The builds take turns for each seed. If the computer load changed during the benchmark, a
    # build that ran all its seeds first could get faster or slower times than the other.
    for seed in range(SEED_COUNT):
        for exe_index, exe in enumerate(exes):
            for scenario, mean in run_timed(exe, seed).items():
                sums[exe_index][scenario] += mean
    return sums


def main():
    """`main` times both builds, prints the mean of each scenario and the total change, and
    returns the exit status: 1 when the new build is too slow or no timing lines were read.
    """
    if len(sys.argv) != 3:
        print("usage: python -I tools/simulator/benchmark.py OLD_SIM_EXE NEW_SIM_EXE")
        return 2

    # Time both builds, and compare only the scenarios that both of them printed.
    old_sums, new_sums = measure(sys.argv[1:])
    scenarios = sorted(set(old_sums) & set(new_sums))
    if not scenarios:
        print("benchmark failed: no timing lines")
        return 1

    # Print the mean of each scenario over the seeds.
    print(f"mean moving tick time over {SEED_COUNT} seeds, old -> new:")
    for scenario in scenarios:
        old_mean = old_sums[scenario] / SEED_COUNT
        new_mean = new_sums[scenario] / SEED_COUNT
        print(f"  {scenario:20} {old_mean:8.0f} us -> {new_mean:8.0f} us")

    # Compare the totals over all scenarios and seeds. The old total can be 0 when every mean
    # rounds to 0 us; the division would then fail.
    old_total = sum(old_sums[scenario] for scenario in scenarios)
    new_total = sum(new_sums[scenario] for scenario in scenarios)
    change_share = new_total / max(old_total, 1) - 1
    print(f"total change: {change_share:+.1%}")
    if change_share > MAX_SLOWDOWN_SHARE:
        print(f"benchmark failed: more than {MAX_SLOWDOWN_SHARE:.0%} slower than the old build")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

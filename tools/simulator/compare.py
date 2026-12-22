"""This script compares simulator setups over the same seeds, like `average.py` for each setup,
but faster: it puts every run of every setup into one pool. All processor cores then stay busy
until the last run; with one pool per setup, they would wait at the end of each setup.

A setup is a label, an optional simulator build, and switches, in the form
`LABEL=[PATH.exe,]ARGUMENT,ARGUMENT,...`. Arguments after `--` go to every setup.

Usage: python -I tools/simulator/compare.py N SETUP... [-- ARGUMENT...]
  e.g. python -I tools/simulator/compare.py 100 "off=--smoothdriving,false" "on=" -- --avoid coord

For each setup, it prints the totals line of each mode, as `average.py` does, and for each
scenario and mode the sums over its squads of the averaged arrival time, stops, slow time, time
of turning on the spot, bumps with other squads, avoidance onsets (starts of changes by the ORCA
avoidance) and start delay.
"""
import os
import sys
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

# `python -I` leaves the script folder off the import path. Without this line, `import average`
# would fail.
SCRIPT_FOLDER = Path(__file__).resolve().parent  # `average.py` is in this folder too.
sys.path.insert(0, str(SCRIPT_FOLDER))
import average  # noqa: E402

SETUP_SEPARATOR = "="  # The label of a setup ends at the first of these.
COMMON_MARKER = "--"  # Arguments after this go to every setup.
# The scenario lines sum these metrics.
SCENARIO_COLUMNS = ["arrive", "stops", "slow_s", "onspot", "bmpx", "onset", "start"]


def parse_setup(text):
    """`parse_setup` reads one setup in the form `LABEL=[PATH.exe,]ARGUMENT,...`.

    Result: It returns the label, the simulator path or None for the default build, and the list
      of arguments.
    """
    label, _, rest = text.partition(SETUP_SEPARATOR)
    parts = [part for part in rest.split(",") if part]
    exe = None
    if parts and parts[0].endswith(".exe"):
        exe = parts.pop(0)
    return label, exe, parts


def print_setup(label, results):
    """`print_setup` prints the totals of each mode and the sums of each scenario for one setup,
    from its runs `results`, one per seed."""

    # Average every squad, and add it to the totals of its mode and the sums of its scenario.
    totals_by_mode = {}
    scenario_sums = defaultdict(lambda: defaultdict(float))
    for key in results[0]:
        means, _ = average.add_squad_averages(results, totals_by_mode, key)
        sums = scenario_sums[(key.scenario, key.mode)]
        for column in SCENARIO_COLUMNS:
            value = means[average.COLUMNS.index(column)]
            sums[column] += max(0.0, value)

    # Print the label, the totals line of each mode, and the sums of each scenario and mode.
    print(f"== {label}")
    for line in average.format_totals_lines(results, totals_by_mode):
        print(line)
    for (scenario, mode), sums in scenario_sums.items():
        sum_texts = "  ".join(f"{column} {sums[column]:7.2f}" for column in SCENARIO_COLUMNS)
        print(f"    {scenario:<13} {mode:<8} {sum_texts}")


def main():
    """`main` runs every seed of every setup in one pool and prints each setup."""

    # Read the seed count, the setups and the arguments for every setup.
    seed_count = int(sys.argv[1])
    arguments = sys.argv[2:]
    common_arguments = []
    if COMMON_MARKER in arguments:
        marker_index = arguments.index(COMMON_MARKER)
        common_arguments = arguments[marker_index + 1:]
        arguments = arguments[:marker_index]
    setups = [parse_setup(text) for text in arguments]

    # One thread pool runs every run of every setup, collected in setup order; each thread only
    # waits for its `sim.exe`, as fast as a process pool (56-57 s for 4 setups x 100 seeds).
    worker_count = os.cpu_count() or average.FALLBACK_WORKER_COUNT
    seeds = range(1, seed_count + 1)
    with ThreadPoolExecutor(worker_count) as pool:
        futures_by_setup = []
        for _label, exe, setup_arguments in setups:
            sim_arguments = setup_arguments + common_arguments
            futures = []
            for seed in seeds:
                futures.append(pool.submit(average.run_seed, seed, sim_arguments, exe))
            futures_by_setup.append(futures)
        results_by_setup = []
        for futures in futures_by_setup:
            results_by_setup.append([future.result() for future in futures])

    # Print each setup.
    for (label, _sim_exe, _arguments), results in zip(setups, results_by_setup):
        print_setup(label, results)


if __name__ == "__main__":
    main()

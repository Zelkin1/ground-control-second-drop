"""This script compares neural pathing with the hand-made driving of the mod on the test
scenarios, over the same seeds, in the coord mode.

The first setup is the mod with its defaults. Each weights file adds a setup with
`--neuralpathing true --neuralweights FILE`. All runs of all setups share one pool of parallel runs
at below-normal priority, as `tools/simulator/compare.py` does. For each setup, it prints the
totals of `average.py` and the two metrics that the training puts first: the mean share of time at
top speed over the squads (`top`, percent of the travel time) and the mean extra spread of the
formation (`sep`, meters).

Usage: python -I simulator/training/evaluate.py N WEIGHTS.bin... [-- ARGUMENT...]
  e.g. python -I simulator/training/evaluate.py 20 build/training/imitation.bin
Arguments after `--` go to every setup.
"""
import os
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

# `python -I` leaves the folders of the scripts off the module path.
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "simulator"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import average  # noqa: E402
import neural_model as nm  # noqa: E402

COMMON_MARKER = "--"
REPORT_COLUMNS = ["arrive", "top", "sep", "sepmax", "stops", "slow_s", "onspot", "bmpo", "bmpx",
                  "terrain", "interrain"]
MEAN_COLUMNS = {"top", "sep"}  # These columns are means over the squads; the others are sums.


def summarize(seed_results):
    """`summarize` returns the report values of one setup and the count of runs that never arrived.
    Each value is the sum or mean, over the squads, of the per-squad averages over the seeds."""
    squad_keys = list(seed_results[0].keys())
    totals = {column: 0.0 for column in REPORT_COLUMNS}
    never_arrived_total = 0
    for squad_key in squad_keys:
        means, never_arrived_count = average.average_squad(seed_results, squad_key)
        never_arrived_total += never_arrived_count
        for column in REPORT_COLUMNS:
            value = means[average.COLUMNS.index(column)]
            if column == "arrive" and value < 0:
                continue
            totals[column] += value
    for column in MEAN_COLUMNS:
        totals[column] /= max(1, len(squad_keys))
    return totals, never_arrived_total


def main():
    """`main` runs the seeds of every setup and prints one report line per setup."""
    # Build the mod setup and one neural setup per weights file, each with the common arguments.
    arguments = sys.argv[1:]
    common = []
    if COMMON_MARKER in arguments:
        marker_index = arguments.index(COMMON_MARKER)
        common = arguments[marker_index + 1:]
        arguments = arguments[:marker_index]
    seed_count = int(arguments[0])
    setups = [("mod", ["--avoid", "coord", *common])]
    for weights_path in arguments[1:]:
        neural = ["--neuralpathing", "true", "--neuralweights", weights_path]
        setups.append((Path(weights_path).stem, ["--avoid", "coord", *neural, *common]))

    # Run every seed of every setup in one pool.
    jobs = [(setup_index, seed) for setup_index in range(len(setups))
            for seed in range(1, seed_count + 1)]
    worker_count = os.cpu_count() or average.FALLBACK_WORKER_COUNT

    def run_job(job):
        """`run_job` runs one seed of one setup at below-normal priority."""
        setup_index, seed = job
        return average.run_seed(seed, setups[setup_index][1],
                                creation_flags=nm.LOW_PRIORITY_FLAGS)

    with ThreadPoolExecutor(worker_count) as pool:
        results = list(pool.map(run_job, jobs))

    # Print one line per setup.
    for setup_index, (label, _setup_arguments) in enumerate(setups):
        seed_results = [result for (index, _seed), result in zip(jobs, results)
                        if index == setup_index]
        totals, never_arrived_total = summarize(seed_results)
        values = "  ".join(f"{column} {totals[column]:.1f}" for column in REPORT_COLUMNS)
        print(f"{label:<16} {values}  never {never_arrived_total}")


if __name__ == "__main__":
    main()

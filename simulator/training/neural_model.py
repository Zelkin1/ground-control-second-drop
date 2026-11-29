"""Shared parts of the neural pathing training: the network, its weights file, the rollout
files of the simulator, and the parallel simulator runs.

The policy network must compute exactly what `mod/pathfinding/neural/neural_net.c` computes: two
hidden layers of `tanh` neurons and a linear output layer. Its two outputs `u` give the target
speed of a squad member as `(1 + tanh(u[0])) / 2` of its top speed, and its target direction as
the heading turned clockwise by `pi * tanh(u[1])`. The value network exists only here; it
estimates the return of the policy from the same inputs.

Rollout file: one record per decision of a squad member, written by `simulator/src/rollout.c`
(see `RECORD_DTYPE`). A trajectory starts at a record with `ROLLOUT_FIRST` and ends at a record
with `ROLLOUT_TERMINAL` or `ROLLOUT_TRUNCATED`, which holds no decision. The reward of a record
belongs to the decision of the record before it.
"""
import os
import subprocess
import struct
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
import torch
from torch import nn

PROJECT_FOLDER = Path(__file__).resolve().parents[2]  # This script is in `simulator/training`.
SIM_EXE = PROJECT_FOLDER / "build" / "sim.exe"
TRAINING_FOLDER = PROJECT_FOLDER / "build" / "training"  # Rollouts and weights; not in Git.

# Sizes of the network; they must match `mod/pathfinding/neural/neural.h`: own, goal, squad with
# the place in its formation, terrain, nearest units, nearest other squads.
INPUT_COUNT = 7 + 12 + 9 + (16 + 1) + 8 * 9 + 4 * 19
HIDDEN_COUNT = 192
OUTPUT_COUNT = 2
VALUE_HIDDEN_COUNT = 256
START_LOG_NOISE_SCALE = -0.5  # about 0.6: the exploration noise of a new network
START_OUTPUT_GAIN = 0.01  # a new network starts near half speed straight ahead

WEIGHTS_MAGIC = 0x4E4E4347  # "GCNN" as a little-endian 32-bit integer
WEIGHTS_VERSION = 1

ROLLOUT_FIRST = 1
ROLLOUT_TERMINAL = 2
ROLLOUT_TRUNCATED = 4
RECORD_DTYPE = np.dtype([
    ("unit_key", "<i4"),
    ("flags", "<i4"),
    ("reward", "<f4"),
    ("inputs", "<f4", (INPUT_COUNT,)),
    ("outputs", "<f4", (OUTPUT_COUNT,)),
    ("labels", "<f4", (OUTPUT_COUNT,)),  # teacher: speed share 0..1, turn share -1..1
])

# `BELOW_NORMAL_PRIORITY_CLASS` keeps the computer responsive while the runs use every core.
LOW_PRIORITY_FLAGS = getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0)
FALLBACK_WORKER_COUNT = 4  # This many runs go in parallel when the core count is unknown.


class PolicyNet(nn.Module):
    """`PolicyNet` maps the inputs of a squad member to the mean of its outputs `u`, with a learned
    standard deviation of the sampling noise for each output. A new network has small output
    weights, which start it near `u = 0`: half speed, straight ahead."""

    def __init__(self, hidden_count=HIDDEN_COUNT):
        """`__init__` builds the layers with `hidden_count` neurons in each hidden layer."""
        super().__init__()
        self.hidden1 = nn.Linear(INPUT_COUNT, hidden_count)
        self.hidden2 = nn.Linear(hidden_count, hidden_count)
        self.output = nn.Linear(hidden_count, OUTPUT_COUNT)
        start_scales = torch.full((OUTPUT_COUNT,), START_LOG_NOISE_SCALE)
        self.log_noise_scales = nn.Parameter(start_scales)
        with torch.no_grad():
            self.output.weight.mul_(START_OUTPUT_GAIN)
            self.output.bias.zero_()

    def forward(self, inputs):
        """`forward` returns the mean outputs `u` for each row of `inputs`, without noise."""
        hidden = torch.tanh(self.hidden1(inputs))
        hidden = torch.tanh(self.hidden2(hidden))
        return self.output(hidden)


class ValueNet(nn.Module):
    """`ValueNet` estimates the return of the policy from the inputs of a squad member."""

    def __init__(self):
        """`__init__` builds two hidden layers of `VALUE_HIDDEN_COUNT` neurons and one output."""
        super().__init__()
        self.layers = nn.Sequential(
            nn.Linear(INPUT_COUNT, VALUE_HIDDEN_COUNT), nn.Tanh(),
            nn.Linear(VALUE_HIDDEN_COUNT, VALUE_HIDDEN_COUNT), nn.Tanh(),
            nn.Linear(VALUE_HIDDEN_COUNT, 1),
        )

    def forward(self, inputs):
        """`forward` returns one value estimate for each row of `inputs`."""
        return self.layers(inputs).squeeze(-1)


def save_weights(policy, path):
    """`save_weights` writes the weights of `policy` into the weights file `path`, in the layout
    of `NeuralWeights` in neural_net.c: each weight matrix row by row, one row per neuron."""
    arrays = [
        policy.hidden1.weight, policy.hidden1.bias,
        policy.hidden2.weight, policy.hidden2.bias,
        policy.output.weight, policy.output.bias,
        policy.log_noise_scales,
    ]
    header = struct.pack("<5I", WEIGHTS_MAGIC, WEIGHTS_VERSION, INPUT_COUNT,
                         policy.hidden1.out_features, OUTPUT_COUNT)
    with open(path, "wb") as file:
        file.write(header)
        for array in arrays:
            values = array.detach().cpu().numpy().astype("<f4")
            file.write(values.tobytes())


def read_rollouts(paths):
    """`read_rollouts` reads the records of the rollout files `paths` into one record array. The
    unit keys of each file get an offset. Otherwise, equal keys of two files would be read as one
    unit."""
    record_arrays = []
    key_offset = 0
    for path in paths:
        records = np.fromfile(path, dtype=RECORD_DTYPE)
        if len(records) == 0:
            continue
        records["unit_key"] += key_offset
        key_offset = int(records["unit_key"].max()) + 1
        record_arrays.append(records)
    if not record_arrays:
        return np.zeros(0, dtype=RECORD_DTYPE)
    return np.concatenate(record_arrays)


def split_trajectories(records):
    """`split_trajectories` sorts `records` into trajectories and returns, for each decision, its
    record index, its reward, whether its trajectory ends after it, and the record index of the
    state after it.

    Result: a dict of NumPy arrays over the decisions, in trajectory order: `decision_index`,
    `reward`, `is_terminal` (the unit stopped driving after this decision), `is_truncated` (the
    run ended after it), `next_index`. Decisions without a record after them are left out.
    """
    # A stable sort by unit key keeps the time order of the records of each unit.
    order = np.argsort(records["unit_key"], kind="stable")
    keys = records["unit_key"][order]
    flags = records["flags"][order]

    # Each record except the last of a trajectory is a decision, and the next record of the same
    # unit holds its reward. A first record also ends the trajectory before it.
    is_same_unit_next = np.zeros(len(order), dtype=bool)
    is_same_unit_next[:-1] = keys[1:] == keys[:-1]
    is_end = (flags & (ROLLOUT_TERMINAL | ROLLOUT_TRUNCATED)) != 0
    next_flags = np.zeros(len(order), dtype=np.int32)
    next_flags[:-1] = flags[1:]
    is_next_first = (next_flags & ROLLOUT_FIRST) != 0
    is_decision = ~is_end & is_same_unit_next & ~is_next_first
    decision_positions = np.nonzero(is_decision)[0]
    next_positions = decision_positions + 1
    return {
        "decision_index": order[decision_positions],
        "reward": records["reward"][order[next_positions]],
        "is_terminal": (flags[next_positions] & ROLLOUT_TERMINAL) != 0,
        "is_truncated": (flags[next_positions] & ROLLOUT_TRUNCATED) != 0,
        "next_index": order[next_positions],
    }


def run_simulations(argument_lists, worker_count=None):
    """`run_simulations` runs `build/sim.exe` once for each argument list of `argument_lists`, at
    below-normal priority, as many at a time as the computer has cores, and returns the exit codes
    in the same order. The output of the runs is dropped."""
    worker_count = worker_count or os.cpu_count() or FALLBACK_WORKER_COUNT

    def run_one(arguments):
        """`run_one` runs the simulator with `arguments` and returns its exit code."""
        command = [str(SIM_EXE), *arguments]
        return subprocess.run(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                              creationflags=LOW_PRIORITY_FLAGS).returncode

    with ThreadPoolExecutor(worker_count) as pool:
        return list(pool.map(run_one, argument_lists))

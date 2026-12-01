"""This script trains the policy network of neural pathing to copy the movement of the mod, as
the start of its training; train_ppo.py then improves on it from the saved weights.

The mod is the teacher (`--neuralteacher`): it plans every move (route set-up, anchor,
coordination, re-routes). For each squad member decision, the rollout records what the mod's
hand-made driving code would choose, as a target speed share and a turn share (the rollout
labels). In round 0, the mod drives. In each later round, the network of the round before drives,
without noise, while the mod labels the decisions. The network then also learns to recover from
the states that its own mistakes lead to (DAgger, dataset aggregation). After each round, the
script trains the network on the decisions of all rounds so far, with the mean squared error
between its squashed outputs and the labels.

Usage: python -I simulator/training/imitate.py SEEDS ROUNDS [HIDDEN_COUNT]
  e.g. python -I simulator/training/imitate.py 300 3
Round 0 runs SEEDS training orders, and each later round `SEEDS // 2` new ones. The script
uses the last `VALIDATION_SHARE` of each round's seeds only to measure the error. HIDDEN_COUNT
other than the size in `mod/pathfinding/neural/neural.h` works only with ROUNDS 0, since the
simulator cannot load such weights.
Output: build/training/imitation_mod/: `policy_rN.pt` and `policy_rN.bin` after round N, and
`imitation.pt` / `imitation.bin`, the last-round weights with the sampling noise for the first
PPO iterations.
"""
import math
import sys
import time
from pathlib import Path

import numpy as np
import torch

# `python -I` leaves the script folder off the module path.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import neural_model as nm  # noqa: E402

RUN_MAX_SECONDS = 90  # longest simulated time of a run, as in train_ppo.py
VALIDATION_SHARE = 0.1  # share of each round's seeds kept for the validation error
EPOCH_COUNT = 6  # passes over all decisions so far after each round
MINIBATCH_SIZE = 4096
LEARNING_RATE = 1e-3
PPO_START_NOISE = 0.2  # sampling noise of the saved network, for the first PPO iterations
OUTPUT_FOLDER = nm.TRAINING_FOLDER / "imitation_mod"
END_FLAGS = nm.ROLLOUT_TERMINAL | nm.ROLLOUT_TRUNCATED  # records without a decision


def collect_round(round_index, first_seed, seed_count, weights_path):
    """`collect_round` runs the training orders of one round and returns the decisions of its
    training seeds and of its validation seeds, each as (inputs, labels). Round 0 lets the mod
    drive; later rounds let the network of `weights_path` drive."""
    rollout_folder = OUTPUT_FOLDER / f"rollouts_r{round_index}"
    rollout_folder.mkdir(parents=True, exist_ok=True)
    teacher = "drive" if round_index == 0 else "label"
    paths = [rollout_folder / f"run_{index}.bin" for index in range(seed_count)]
    argument_lists = [
        ["training", "--seed", str(first_seed + index), "--avoid", "coord",
         "--neuralpathing", "true", "--neuralweights", str(weights_path),
         "--neuralteacher", teacher, "--maxseconds", str(RUN_MAX_SECONDS),
         "--rollout", str(path)]
        for index, path in enumerate(paths)
    ]
    nm.run_simulations(argument_lists)

    # The last record of a trajectory holds no decision (rollout.c). The filter on `END_FLAGS`
    # leaves it out of the training data.
    validation_count = max(1, int(seed_count * VALIDATION_SHARE))
    split_index = seed_count - validation_count
    parts = []
    for part_paths in (paths[:split_index], paths[split_index:]):
        records = nm.read_rollouts([path for path in part_paths if path.exists()])
        decisions = records[(records["flags"] & END_FLAGS) == 0]
        parts.append((decisions["inputs"].copy(), decisions["labels"].copy()))
    return parts


def predict_shares(policy, inputs):
    """`predict_shares` returns the target speed share and the turn share that `policy` gives for
    `inputs`. It maps the raw network outputs with `tanh` in the same way as the C code."""
    outputs = policy(inputs)
    speed_share = (1 + torch.tanh(outputs[:, 0])) / 2
    turn_share = torch.tanh(outputs[:, 1])
    return torch.stack([speed_share, turn_share], dim=1)


def measure_error(policy, inputs, labels, device):
    """`measure_error` returns the mean squared error of `policy` on all decisions, and the mean
    absolute error of each of the two shares."""
    squared_sum = 0.0
    absolute_sums = np.zeros(2)
    with torch.no_grad():
        for start in range(0, len(inputs), MINIBATCH_SIZE):
            batch_inputs = torch.from_numpy(inputs[start:start + MINIBATCH_SIZE]).to(device)
            batch_labels = torch.from_numpy(labels[start:start + MINIBATCH_SIZE]).to(device)
            difference = predict_shares(policy, batch_inputs) - batch_labels
            squared_sum += float((difference ** 2).mean(dim=1).sum())
            absolute_sums += difference.abs().sum(dim=0).cpu().numpy()
    count = max(1, len(inputs))
    return squared_sum / count, absolute_sums / count


def train_policy(policy, optimizer, inputs, labels, device):
    """`train_policy` runs `EPOCH_COUNT` passes of minibatch updates of `policy` over all
    decisions, in a new random order each pass."""
    for _ in range(EPOCH_COUNT):
        order = np.random.permutation(len(inputs))
        for start in range(0, len(order), MINIBATCH_SIZE):
            batch_indexes = order[start:start + MINIBATCH_SIZE]
            batch_inputs = torch.from_numpy(inputs[batch_indexes]).to(device)
            batch_labels = torch.from_numpy(labels[batch_indexes]).to(device)
            loss = ((predict_shares(policy, batch_inputs) - batch_labels) ** 2).mean()
            optimizer.zero_grad()
            loss.backward()
            optimizer.step()


def main():
    """`main` runs the imitation rounds and saves the weights after each round and at the end."""
    seed_count = int(sys.argv[1])
    round_count = int(sys.argv[2])
    hidden_count = int(sys.argv[3]) if len(sys.argv) > 3 else nm.HIDDEN_COUNT
    device = "cuda" if torch.cuda.is_available() else "cpu"
    OUTPUT_FOLDER.mkdir(parents=True, exist_ok=True)
    policy = nm.PolicyNet(hidden_count).to(device)
    optimizer = torch.optim.Adam(policy.parameters(), lr=LEARNING_RATE)

    # In round 0, the mod drives, and the simulator needs the start weights only to turn neural
    # pathing on. They use the simulator's network sizes; it could not load other sizes.
    weights_path = OUTPUT_FOLDER / "start.bin"
    nm.save_weights(nm.PolicyNet(), weights_path)
    train_parts = []
    validation_parts = []
    first_seed = 1
    for round_index in range(round_count + 1):
        # Collect the decisions of the round, then train on everything so far.
        round_start_seconds = time.time()
        round_seed_count = seed_count if round_index == 0 else seed_count // 2
        train_part, validation_part = collect_round(round_index, first_seed, round_seed_count,
                                                    weights_path)
        first_seed += round_seed_count
        train_parts.append(train_part)
        validation_parts.append(validation_part)
        inputs = np.concatenate([part[0] for part in train_parts])
        labels = np.concatenate([part[1] for part in train_parts])
        collect_end_seconds = time.time()
        train_policy(policy, optimizer, inputs, labels, device)

        # The validation error of each round shows how well the network copies the mod in the
        # states of that round.
        torch.save(policy.state_dict(), OUTPUT_FOLDER / f"policy_r{round_index}.pt")
        weights_path = OUTPUT_FOLDER / f"policy_r{round_index}.bin"
        nm.save_weights(policy, weights_path)
        train_error, _ = measure_error(policy, inputs, labels, device)
        line = (f"round {round_index}: hidden {hidden_count}, decisions {len(inputs)}, "
                f"train error {train_error:.5f}")
        for part_index, (part_inputs, part_labels) in enumerate(validation_parts):
            error, share_errors = measure_error(policy, part_inputs, part_labels, device)
            line += (f", validation r{part_index} {error:.5f} "
                     f"(speed {share_errors[0]:.3f}, turn {share_errors[1]:.3f})")
        run_seconds = collect_end_seconds - round_start_seconds
        training_seconds = time.time() - collect_end_seconds
        line += f", runs {run_seconds:.0f} s, training {training_seconds:.0f} s"
        print(line, flush=True)

    # PPO starts from the last round, with a smaller sampling noise than a new network has.
    with torch.no_grad():
        policy.log_noise_scales.fill_(math.log(PPO_START_NOISE))
    torch.save(policy.state_dict(), OUTPUT_FOLDER / "imitation.pt")
    nm.save_weights(policy, OUTPUT_FOLDER / "imitation.bin")


if __name__ == "__main__":
    main()

"""This script trains the policy network of neural pathing by reinforcement learning, with
proximal policy optimization (PPO), from scratch or from saved weights.

In each iteration, the script writes the current weights, runs the simulator on new training
orders with `--neuralpathing true --neuralsample true`, and reads the rollouts back. With these
switches, the mod's C code drives every squad member, with sampling noise. The simulator
computes the rewards (rollout.c). Generalized advantage estimation (GAE) turns them into
advantages with the value network, and a few epochs of clipped policy updates follow.

Usage: python -I simulator/training/train_ppo.py ITERATIONS [START_POLICY.pt]
  e.g. python -I simulator/training/train_ppo.py 300
Without START_POLICY.pt, the policy network starts new (`PolicyNet`).
Output: build/training/ppo/: `policy_N.bin` (weights for `--neuralweights`), `policy_N.pt`,
`value_N.pt`, and `log.txt` with one line per iteration.

The discount is per decision (about 0.04 s). The first `VALUE_WARMUP_ITERATIONS` iterations
train only the value network, since its first estimates would make the advantages noise.
"""
import sys
import time
from pathlib import Path

import numpy as np
import torch

# `python -I` leaves the script folder off the module path.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import neural_model as nm  # noqa: E402

SEEDS_PER_ITERATION = 24  # an iteration takes about 2 s; each seed's rollouts take ~80 MB
RUN_MAX_SECONDS = 90  # longest simulated time of a training run; longer runs end truncated
DISCOUNT = 0.995  # per decision; the discount horizon is about 200 decisions (8 s)
GAE_SMOOTHING = 0.95
CLIP_RANGE = 0.2
EPOCH_COUNT = 4
MINIBATCH_SIZE = 32768  # with large minibatches, an iteration's update takes under 1 s
POLICY_LEARNING_RATE = 3e-4
VALUE_LEARNING_RATE = 5e-4
MAX_GRADIENT_NORM = 0.5
TARGET_KL = 0.02  # `update_networks` stops an iteration's epochs past this mean KL divergence
VALUE_WARMUP_ITERATIONS = 3
MIN_LOG_NOISE_SCALE = -3.0  # the noise never drops below about 0.05
ADVANTAGE_STD_EPSILON = 1e-8  # keeps the normalization finite when all advantages are equal
OUTPUT_FOLDER = nm.TRAINING_FOLDER / "ppo"


def collect_rollouts(iteration_index, weights_path):
    """`collect_rollouts` runs the simulator on the training orders of one iteration with the
    weights file `weights_path` and returns the records of all runs."""
    rollout_folder = OUTPUT_FOLDER / "rollouts"
    rollout_folder.mkdir(parents=True, exist_ok=True)
    first_seed = 1 + iteration_index * SEEDS_PER_ITERATION
    paths = [rollout_folder / f"run_{index}.bin" for index in range(SEEDS_PER_ITERATION)]
    argument_lists = [
        ["training", "--seed", str(first_seed + index), "--avoid", "coord",
         "--neuralpathing", "true", "--neuralweights", str(weights_path), "--neuralsample", "true",
         "--maxseconds", str(RUN_MAX_SECONDS), "--rollout", str(path)]
        for index, path in enumerate(paths)
    ]
    nm.run_simulations(argument_lists)
    return nm.read_rollouts([path for path in paths if path.exists()])


def estimate_advantages(rewards, values, next_values, is_terminal, is_end):
    """`estimate_advantages` returns the GAE advantages and returns of decisions in trajectory
    order, where `is_end` marks the last decision of each trajectory. The next-state value
    counts for a truncated decision but not for a terminal one."""
    # `deltas` are the one-step errors of the value estimates. Each advantage is their
    # discounted sum up to the trajectory end, computed backward.
    deltas = rewards + DISCOUNT * next_values * (~is_terminal) - values
    advantages = np.zeros_like(deltas)
    running_advantage = 0.0
    for decision_index in range(len(deltas) - 1, -1, -1):
        if is_end[decision_index]:
            running_advantage = 0.0
        running_advantage = deltas[decision_index] + DISCOUNT * GAE_SMOOTHING * running_advantage
        advantages[decision_index] = running_advantage
    return advantages, advantages + values


def compute_values(value_net, inputs, device):
    """`compute_values` returns the value estimates of `inputs` as a NumPy array."""
    values = []
    with torch.no_grad():
        for start in range(0, len(inputs), MINIBATCH_SIZE):
            chunk = torch.from_numpy(inputs[start:start + MINIBATCH_SIZE]).to(device)
            values.append(value_net(chunk))
    return torch.cat(values).cpu().numpy()


def compute_log_probabilities(policy, inputs, outputs):
    """`compute_log_probabilities` returns the log probability of the sampled `outputs` under the
    Gaussian noise of `policy` around its means for `inputs`."""
    means = policy(inputs)
    scales = torch.exp(policy.log_noise_scales)
    distribution = torch.distributions.Normal(means, scales)
    return distribution.log_prob(outputs).sum(-1)


def update_networks(policy, value_net, optimizers, batch, is_policy_trained):
    """`update_networks` runs the epochs of one iteration on `batch` and returns the mean
    divergence from the old policy, the share of clipped samples and the value error of the last
    epoch."""
    policy_optimizer, value_optimizer = optimizers
    sample_count = len(batch["inputs"])
    kl_divergence = 0.0
    clip_share = 0.0
    value_error = 0.0
    for _epoch_index in range(EPOCH_COUNT):
        permutation = torch.randperm(sample_count, device=batch["inputs"].device)
        kl_sum = 0.0
        clip_sum = 0.0
        error_sum = 0.0
        for start in range(0, sample_count, MINIBATCH_SIZE):
            rows = permutation[start:start + MINIBATCH_SIZE]
            inputs = batch["inputs"][rows]

            # Fit the value network to the returns.
            value_loss = torch.mean((value_net(inputs) - batch["returns"][rows]) ** 2)
            value_optimizer.zero_grad()
            value_loss.backward()
            torch.nn.utils.clip_grad_norm_(value_net.parameters(), MAX_GRADIENT_NORM)
            value_optimizer.step()
            error_sum += value_loss.item() * len(rows)
            if not is_policy_trained:
                continue

            # The policy loss clips the probability ratio. Without the clip, one update could
            # move the new policy far from the policy of the rollouts.
            log_probabilities = compute_log_probabilities(policy, inputs, batch["outputs"][rows])
            log_ratio = log_probabilities - batch["old_log_probabilities"][rows]
            ratio = torch.exp(log_ratio)
            advantages = batch["advantages"][rows]
            clipped = torch.clamp(ratio, 1 - CLIP_RANGE, 1 + CLIP_RANGE)
            policy_loss = -torch.mean(torch.minimum(ratio * advantages, clipped * advantages))
            policy_optimizer.zero_grad()
            policy_loss.backward()
            torch.nn.utils.clip_grad_norm_(policy.parameters(), MAX_GRADIENT_NORM)
            policy_optimizer.step()
            with torch.no_grad():
                policy.log_noise_scales.clamp_(min=MIN_LOG_NOISE_SCALE)
                kl_sum += torch.mean((ratio - 1) - log_ratio).item() * len(rows)
                is_clipped = (torch.abs(ratio - 1) > CLIP_RANGE).float()
                clip_sum += torch.mean(is_clipped).item() * len(rows)

        # Keep the measures of the last epoch, and stop early past `TARGET_KL`.
        kl_divergence = kl_sum / sample_count
        clip_share = clip_sum / sample_count
        value_error = error_sum / sample_count
        if kl_divergence > TARGET_KL:
            break
    return kl_divergence, clip_share, value_error


def make_batch(records, policy, value_net, device):
    """`make_batch` turns the records of one iteration into the training batch on `device`, and
    returns it with the mean return per trajectory and the share of trajectories that parked."""
    # Each decision gets its advantage from the value estimates of its state and of the next one.
    trajectories = nm.split_trajectories(records)
    decision_indexes = trajectories["decision_index"]
    inputs = records["inputs"][decision_indexes].astype(np.float32)
    outputs = records["outputs"][decision_indexes].astype(np.float32)
    next_inputs = records["inputs"][trajectories["next_index"]].astype(np.float32)
    is_terminal = trajectories["is_terminal"]
    is_end = is_terminal | trajectories["is_truncated"]
    values = compute_values(value_net, inputs, device)
    next_values = compute_values(value_net, next_inputs, device)
    advantages, returns = estimate_advantages(trajectories["reward"], values, next_values,
                                              is_terminal, is_end)
    normalized = (advantages - advantages.mean()) / (advantages.std() + ADVANTAGE_STD_EPSILON)

    # The batch also holds the output log probabilities under the rollout policy. The clipped
    # ratio in `update_networks` compares the new log probabilities against them.
    batch = {
        "inputs": torch.from_numpy(inputs).to(device),
        "outputs": torch.from_numpy(outputs).to(device),
        "advantages": torch.from_numpy(normalized.astype(np.float32)).to(device),
        "returns": torch.from_numpy(returns.astype(np.float32)).to(device),
    }
    with torch.no_grad():
        batch["old_log_probabilities"] = compute_log_probabilities(policy, batch["inputs"],
                                                                   batch["outputs"])

    # Every trajectory ends at a terminal or truncated record.
    trajectory_count = max(1, int(is_end.sum()))
    mean_return = float(trajectories["reward"].sum()) / trajectory_count
    parked_share = float(is_terminal.sum()) / trajectory_count
    return batch, mean_return, parked_share


def main():
    """`main` runs the PPO iterations and saves the networks and a log line after each one."""
    iteration_count = int(sys.argv[1])
    device = "cuda" if torch.cuda.is_available() else "cpu"
    OUTPUT_FOLDER.mkdir(parents=True, exist_ok=True)
    policy = nm.PolicyNet().to(device)
    if len(sys.argv) > 2:
        start_state = torch.load(Path(sys.argv[2]), map_location=device)
        policy.load_state_dict(start_state)
    value_net = nm.ValueNet().to(device)
    optimizers = (torch.optim.Adam(policy.parameters(), lr=POLICY_LEARNING_RATE),
                  torch.optim.Adam(value_net.parameters(), lr=VALUE_LEARNING_RATE))
    log_path = OUTPUT_FOLDER / "log.txt"

    for iteration_index in range(iteration_count):
        # Collect rollouts with the current weights, then learn from them.
        iteration_start_seconds = time.time()
        weights_path = OUTPUT_FOLDER / f"policy_{iteration_index}.bin"
        nm.save_weights(policy, weights_path)
        records = collect_rollouts(iteration_index, weights_path)
        collect_end_seconds = time.time()
        batch, mean_return, parked_share = make_batch(records, policy, value_net, device)
        is_policy_trained = iteration_index >= VALUE_WARMUP_ITERATIONS
        kl_divergence, clip_share, value_error = update_networks(policy, value_net, optimizers,
                                                                 batch, is_policy_trained)
        torch.save(policy.state_dict(), OUTPUT_FOLDER / f"policy_{iteration_index}.pt")
        torch.save(value_net.state_dict(), OUTPUT_FOLDER / f"value_{iteration_index}.pt")

        # Report the iteration on the console and in the log file.
        noise = torch.exp(policy.log_noise_scales).detach().cpu().numpy()
        run_seconds = collect_end_seconds - iteration_start_seconds
        update_seconds = time.time() - collect_end_seconds
        line = (f"iteration {iteration_index}: decisions {len(batch['inputs'])}, "
                f"return {mean_return:.3f}, parked {parked_share:.3f}, kl {kl_divergence:.4f}, "
                f"clipped {clip_share:.3f}, value error {value_error:.4f}, "
                f"noise {noise[0]:.3f} {noise[1]:.3f}, "
                f"runs {run_seconds:.1f} s, update {update_seconds:.1f} s")
        print(line, flush=True)
        with open(log_path, "a") as log_file:
            log_file.write(line + "\n")


if __name__ == "__main__":
    main()

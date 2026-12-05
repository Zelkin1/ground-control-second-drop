"""This script builds the replay page of one faction from a simulator trace.

Usage: python -I simulator/replay/make_replay.py [--leave-out <names>] [--faction <name>]
           <trace.json> <out_dir> [<extra.json> <suffix> <note> <mode>]...

`build/sim.exe --trace <trace.json>` writes the trace. `replay_template.html` links its styles in
`replay.css` and its script in the five files of `SCRIPT_NAMES`. This script copies each file into
the template in place of the tag that links it, and it saves the result as `out_dir/index.html`.
The runs go into two data files beside the page, and the page script loads them when the page
opens. `runs_seeds.json` holds the runs with a seed suffix (" seed 99") in their name, and
`runs_base.json` all other runs.

Each group of four extra arguments adds the runs of another trace, for example one written with
`--seed 99 ridge`. Each of its runs gets `suffix` added to its name and `note` added to its
description, each after a space. With the new name, the page shows the run on a tab of its own.
The runs also take `mode` as their mode. A trace written with other switches, such as
`--avoid coord --smoothroute false`, can then fill a mode button of its own. An empty argument
keeps the names, the descriptions or the modes as they are. `suffix` and `mode` must not hold a
"-": the page splits its address at "-" and would split them too.

`--leave-out` drops from all traces every run of the scenarios in `names`, a comma-separated list.
A page with many runs could otherwise pass the size limit for one published file.

`--faction` picks the faction in the page title from `PAGE_TITLES`, "crayven" by default.
"""
import json
import sys
from pathlib import Path

REPLAY_FOLDER = Path(__file__).parent  # The template, styles and script sit beside this file.
TEMPLATE_PATH = REPLAY_FOLDER / "replay_template.html"
STYLE_PATH = REPLAY_FOLDER / "replay.css"
# The template links these scripts; the list follows its tag order. Each script text replaces
# the tag that links it, and the page keeps the template's script order.
SCRIPT_NAMES = [
    "replay_trace.js",
    "replay_map.js",
    "replay_strip.js",
    "replay_side.js",
    "replay.js",
]
STYLE_LINK = '<link rel="stylesheet" href="replay.css">'  # The styles replace this tag.
TRACE_PLACEHOLDER = "/*TRACE_JSON*/null"  # The trace replaces this text in replay_trace.js.
PAGE_PLACEHOLDER = "/*PAGE_JSON*/null"  # The page settings replace this text in replay_trace.js.
EXTRA_GROUP_SIZE = 4  # Each extra trace comes with its path, suffix, note and mode.
LEAVE_OUT_OPTION = "--leave-out"  # Followed by the names of the scenarios to leave out.
FACTION_OPTION = "--faction"  # Followed by a key of `PAGE_TITLES`.
PAGE_NAME = "index.html"
BASE_RUNS_NAME = "runs_base.json"
SEED_RUNS_NAME = "runs_seeds.json"
SEED_SUFFIX_MARK = " seed "  # build_replay.sh names the runs of a chosen seed "<name> seed <n>".
# The faction title replaces the page title and heading of the template.
TEMPLATE_TITLE = "<title>Squad Traffic Replay</title>"
TEMPLATE_HEADING = "<h1>Squad Traffic Replay</h1>"
PAGE_TITLES = {
    "crayven": "Crayven Squad Traffic Replay",
    "order": "Order Squad Traffic Replay",
    "phoenix": "Phoenix Squad Traffic Replay",
}

# Read the options in any order, then the trace path and the page folder.
arguments = sys.argv[1:]
left_out_names = set()
faction = "crayven"
while arguments[0] in (LEAVE_OUT_OPTION, FACTION_OPTION):
    if arguments[0] == LEAVE_OUT_OPTION:
        left_out_names = set(arguments[1].split(","))
    else:
        faction = arguments[1]
    arguments = arguments[2:]
trace_path = Path(arguments[0])
output_dir = Path(arguments[1])

# Read the trace. Add the runs of each extra trace, renamed, after the main trace's runs. All
# traces must use the same time between frames, because the page reads it once for all runs.
trace = json.loads(trace_path.read_text(encoding="utf-8"))
extra_arguments = arguments[2:]
for group_start in range(0, len(extra_arguments), EXTRA_GROUP_SIZE):
    group = extra_arguments[group_start:group_start + EXTRA_GROUP_SIZE]
    extra_path, suffix, note, mode = group
    extra_text = Path(extra_path).read_text(encoding="utf-8")
    extra_trace = json.loads(extra_text)
    if extra_trace["frame_dt"] != trace["frame_dt"]:
        sys.exit(f"{extra_path} has another time between frames")
    for extra_run in extra_trace["runs"]:
        if suffix:
            extra_run["name"] = f"{extra_run['name']} {suffix}"
        if note:
            extra_run["desc"] = f"{extra_run['desc']} {note}"
        if mode:
            extra_run["mode"] = mode
        trace["runs"].append(extra_run)

# Leave out the runs of `left_out_names`. A run name starts with its scenario name, and
# scenario names hold no space.
trace["runs"] = [run for run in trace["runs"] if run["name"].split()[0] not in left_out_names]

# Write the runs into the data files, and leave the page trace without runs. One published file
# may hold at most 16 MB, and one file with all runs could pass this limit.
output_dir.mkdir(parents=True, exist_ok=True)
seed_runs = [run for run in trace["runs"] if SEED_SUFFIX_MARK in run["name"]]
base_runs = [run for run in trace["runs"] if SEED_SUFFIX_MARK not in run["name"]]
for file_name, runs in ((BASE_RUNS_NAME, base_runs), (SEED_RUNS_NAME, seed_runs)):
    data_text = json.dumps({"runs": runs}, separators=(",", ":"))
    (output_dir / file_name).write_text(data_text, encoding="utf-8")
trace["runs"] = []
page_settings = {"data_files": [BASE_RUNS_NAME, SEED_RUNS_NAME]}

# Read the template and the styles.
template = TEMPLATE_PATH.read_text(encoding="utf-8")
style = STYLE_PATH.read_text(encoding="utf-8")

# Write the trace as compact JSON, with each "</" changed into "<\/". JavaScript reads both as
# the same text. Otherwise, a "</script>" in the trace would end the page script early.
trace_json = json.dumps(trace, separators=(",", ":")).replace("</", "<\\/")

# Put the styles and each script into the template in place of their tags. Each closing tag
# starts a new line, because all files end with a line break.
page = template.replace(STYLE_LINK, f"<style>\n{style}</style>")
for script_name in SCRIPT_NAMES:
    script = (REPLAY_FOLDER / script_name).read_text(encoding="utf-8")
    script_link = f'<script src="{script_name}"></script>'
    page = page.replace(script_link, f"<script>\n{script}</script>")

# Put the trace and the page settings into the script, the faction into the title and heading,
# and save the page.
page = page.replace(TRACE_PLACEHOLDER, trace_json)
page = page.replace(PAGE_PLACEHOLDER, json.dumps(page_settings))
page_title = PAGE_TITLES[faction]
page = page.replace(TEMPLATE_TITLE, f"<title>{page_title}</title>", 1)
page = page.replace(TEMPLATE_HEADING, f"<h1>{page_title}</h1>", 1)
(output_dir / PAGE_NAME).write_text(page, encoding="utf-8")
print(f"wrote {output_dir / PAGE_NAME}, {BASE_RUNS_NAME} and {SEED_RUNS_NAME}")

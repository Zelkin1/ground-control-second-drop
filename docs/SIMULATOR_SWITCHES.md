# Simulator switches

This file lists what docs/SWITCHES.md cannot hold: the switches that act only in the simulator, and the simulator part of the shared switches. docs/SWITCHES.md explains how to set a switch. Unlike that file, this file is written by hand.

## Simulator only

The mod reads these switches from `gcsd_settings.ini` too, but they change nothing in the game. Neural pathing is also on the "second drop" tab of the game options; when it is on, the mod logs that neural pathing is not in the mod yet, and keeps the hand-made pathfinding.

| Switch | Default | What it does | Code |
|---|---|---|---|
| `--neuralpathing` | false | A small neural network drives the units in place of the hand-made pathfinding. It needs a weights file (`--neuralweights`). A unit stops at its final position as in the base game. | neural_driving.cpp |
| `--neuralparallel` | true | With neural pathing, the route searches of one tick run at the same time on several processor cores. | squad.cpp, path_search.cpp |
| `--fullsearch` | true | Each path search finishes within one tick. | squad.cpp |
| `--parkedpush` | true | The units of a squad without an order are pushed out of overlaps, as the game does. | physics.cpp |
| `--squadfriends` | true | The base game avoidance counts only the units of one squad as friends, as the game does. | movement.cpp |
| `--gamelayout` | true | The final positions of an order are laid out without the parked units, as the game does. | squad.cpp |

## Simulator part of the shared switches

| Switch | In the simulator | Simulator code |
|---|---|---|
| `--squadboarding` | The `boarding` scenario tests it. | boarding.cpp |
| `--formationboarding` | In the `boarding` scenario, both marine squads get an order to board an APC at the start. | boarding.cpp, squad.cpp, movement.cpp, scenarios.cpp |
| `--setupthreads` | The simulator runs the route smoothing of several squads on several processor cores. | squad.cpp |
| `--crush` | The simulator kills no units: only the avoidance and route parts of the switch act there. | — |

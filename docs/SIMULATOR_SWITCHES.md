# Simulator switches

This file lists what docs/SWITCHES.md cannot hold: the switches that act only in the simulator, and the simulator part of the shared switches. docs/SWITCHES.md explains how to set a switch. Unlike that file, this file is written by hand.

## Simulator only

The mod has no setting for these switches, except `squadboarding`, a setting of its own with the default true (docs/SWITCHES.md). A line of `gcsd_settings.ini` with another of these names changes nothing, and the mod logs that it cannot use the line.

| Switch | Default | What it does | Code |
|---|---|---|---|
| `--neuralpathing` | false | A small neural network drives the units in place of the hand-made pathfinding. It needs a weights file (`--neuralweights`). A unit stops at its final position as in the base game. | neural_driving.cpp |
| `--neuralparallel` | true | With neural pathing, the route searches of one tick run at the same time on several processor cores. | squad.cpp, path_search.cpp |
| `--fullsearch` | true | Each path search finishes within one tick. | squad.cpp |
| `--parkedpush` | true | The units of a squad without an order are pushed out of overlaps, as the game does. | physics.cpp |
| `--squadfriends` | true | The base game avoidance counts only the units of one squad as friends, as the game does. | movement.cpp |
| `--gamelayout` | true | The final positions of an order are laid out without the parked units, as the game does. | squad.cpp |
| `--squadboarding` | false | When one member of a squad boards an APC, the other members that drive to it board at once. The `boarding` scenario tests it. | boarding.cpp |

## Simulator part of the shared switches

| Switch | In the simulator | Simulator code |
|---|---|---|
| `--formationboarding` | In the `boarding` scenario, both marine squads get an order to board an APC at the start. | boarding.cpp, squad.cpp, movement.cpp, scenarios.cpp |
| `--setupthreads` | The simulator runs the route smoothing of several squads on several processor cores. | squad.cpp |
| `--crush` | The simulator kills no units: only the avoidance and route parts of the switch act there. | — |

# Structure of gameplay/

In the diagrams, `--` is a call, the names after a colon are the file variables that an entry point reads or writes, and the names in parentheses are the file variables that it passes to a helper. Only entry points name file variables. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp -- apc::installHooks --> apc_exit.cpp
core.cpp -- crush::installHook, crush::noteFrame --> crush.cpp
core.cpp -- slow::installHook --> hit_slowdown.cpp
core.cpp -- reverse_order::installHook --> reverse_order.cpp
core.cpp -- budget::installHook --> search_budget.cpp
core.cpp -- boarding::noteFrame --> squad_boarding.cpp

Calls between the files: none.
Variables shared between the files and with other folders:
  Config (core.cpp), the mod settings: hit_slowdown.cpp and reverse_order.cpp store its address in
    HookConfig, and their hooks read its fields at each call
Includes between the files:
  apc_exit.cpp includes gameplay.h
  crush.cpp includes gameplay.h
  hit_slowdown.cpp includes gameplay.h
  reverse_order.cpp includes gameplay.h
  search_budget.cpp includes gameplay.h
  squad_boarding.cpp includes gameplay.h
```

## apc_exit.cpp: lets infantry leave an APC toward its move destination or attack target

```
hookUnloadSquad: AttackTarget, Orig -- writeLog (mod.h)
  |-- findExitTarget(AttackTarget)
  `-- findCarrier
hookAttackOrder: AttackTarget, Orig
installHooks: Orig -- writeLog (mod.h)
```

## crush.cpp: lets moving ground vehicles run over enemy foot units

```
hookPhysics: CrushListLengths, Vehicles, FootUnits, Orig, RunOvers
  `-- recordRunOvers(Vehicles, FootUnits, RunOvers, CrushListLengths)
        |-- findCrushUnit
        |-- readEntitySpeedMPerSec
        |-- isRunningOver
        `-- addRunOver
noteFrame: CrushListLengths, Vehicles, FootUnits, RunOvers
  |-- killRunOverUnits(RunOvers, CrushListLengths) -- writeLog (mod.h)
  |     `-- isSquadMember -- getGameSquad (bridge.cpp)
  `-- listCrushUnits(CrushListLengths, Vehicles, FootUnits) -- getGameSquad (bridge.cpp)
        `-- readEntitySpeedMPerSec
installHook: Orig -- writeLog (mod.h)
```

## hit_slowdown.cpp: leaves out the slowdown of units that take damage

```
hookSpeedEffects: HookConfig, Orig
installHook: HookConfig, Orig -- writeLog (mod.h)
```

## reverse_order.cpp: notes the move orders given with the reverse key held

```
hookOrderMove: HookConfig, Orig, ReverseQueuedMoveCount, ReverseQueuedMoves -- noteMoveOrder (bridge.cpp)
  `-- takeReverseMove(ReverseQueuedMoves, ReverseQueuedMoveCount)
hookQueueMove: HookConfig, Orig, ReverseQueuedMoveCount, ReverseQueuedMoves
  |-- takeReverseMove(ReverseQueuedMoves, ReverseQueuedMoveCount)
  `-- addReverseMove(ReverseQueuedMoves, ReverseQueuedMoveCount)
        `-- takeReverseMove
installHook: HookConfig, Orig, ReverseQueuedMoveCount -- writeLog (mod.h)
```

## search_budget.cpp: raises the node budget of the game's squad route search

```
hookPathfinderUpdate: Orig
installHook: Orig -- writeLog (mod.h)
```

## squad_boarding.cpp: boards the squad members that drive to the same carrier

```
noteFrame -- getGameSquad (bridge.cpp), writeLog (mod.h)
  `-- boardWholeSquad -- boardMember (gc_entities.cpp)
        `-- isDrivingTo
```

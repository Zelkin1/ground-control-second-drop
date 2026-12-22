# Structure of pathfinding/groups/

The [map of mod/](../../STRUCTURE.md) shows the links between this folder and the others.

In the diagrams, `--` is a call, the names after a colon are the file variables that a function reads or writes, the names in parentheses right after a call are the file variables whose entries it passes, and a file name in parentheses after a call names the file that defines the called function. `tools/list_function_links.py` prints the same links from the code.

```
Calls from outside the folder:
core.cpp          -- noteGroupPositions (through the core interface)            --> group_order.cpp
Builds outside mod/ also call matchPlaces.

Calls between the files:
group_order.cpp   -- matchPlaces                                                --> group_places.cpp

Variables shared between the files: none.

Includes between the files: group_order.cpp includes group_places.h.
```

## group_order.cpp: matches the squads of a group order to its target positions

```
noteGroupPositions: LoggedAssignment -- readPoint, findSquadPoint, matchPlaces (group_places.cpp)
  `-- logNewAssignment(LoggedAssignment) -- writeLog (mod.h)
```

## group_places.cpp: orders places and matches squads to them

```
matchPlaces -- measurePlace, compareFrontFirst, compareLeftFirst (through qsort)
compareFrontFirst -- compareLeftFirst
```

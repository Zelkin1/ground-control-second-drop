# tests

The tests check mod code that needs no game files:

| Test file | Tested code |
|---|---|
| `test_pathfinding.c` | the member-to-slot solvers of `mod/pathfinding/formation/permutation_solver.c`, and the group order places of `mod/pathfinding/groups/group_places.c` |
| `test_motion_prediction.c` | the polylines, capsules, and motion predictions of `mod/pathfinding/coordination/motion_prediction.c` |
| `test_config.c` | the settings parser of `mod/main/config.c`, with the settings table of `mod/main/settings.c` and the settings file in `build/tests` |
| `test_vector_math.c` | the helpers of `mod/base/vector.h` and `mod/base/fast_math.h`, against the C math library |
| `test_grass_random.c` | the random numbers and the patch noise of `mod/graphics/grass/grass_random.h` |

```bash
bash tests/run_tests.sh
```

`run_tests.sh` builds one program in `build/tests` from each test file and the files that it tests, all at the same time, with the compile flags of the simulator. It then runs them one by one. It exits with a nonzero status when a build or a check fails. With `WERROR=1`, compiler warnings fail the build. `check.h` holds the check counter that all test files share. `test_motion_prediction.c` and `test_config.c` also define stand-ins for the few functions and globals that the tested files use from other mod files.

## Allowed includes

`base`, `game`, `core`, `pathfinding`, `graphics` (`mod/dependencies.txt`).

## Name prefixes

The test files have only `static` functions, apart from the stand-ins for the functions that the tested files use from other mod files. `static` functions need no prefix.

## Set-up, teardown, and threads

None.

## Owner

Zelkin1 (GitHub)

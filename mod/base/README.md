# base

The base area holds the code that every other area may use: the log, the 2D vector and segment math, the fast sine and exponential, the hashes and random numbers, the text functions, the clock, the key state, the writes to protected memory, and the interface between the loader and the core. It has no state of its own and includes no other area.

## Public headers

| Header | Content |
|---|---|
| `mod.h` | `mod::writeLog` and `mod::getGameFolderPath`. The core defines both and sends its log lines through the loader, which defines only `mod::writeLog`. |
| `core_api.h` | `CoreHost_` (loader services for the core), `CoreApi_` (core functions for the loader hooks), `api::layoutVersion`, and `InstallHookFunction` |
| `vector.h` | the `V2` type and inline vector helpers |
| `segment.h` | `segment::getClosestPoint`, `segment::measureDistance`, `segment::doCross`, and `segment::measureTotalLength`, for line segments and polylines of `V2` points |
| `fast_math.h` | inline sine, cosine, and exponential approximations for code that calls them many times per frame, `floorDivide`, a whole-number division that rounds down, `clampFloat`, a clamp that also accepts a lower limit above the upper one, `smoothStep`, a smooth step from 0 to 1, `pi`, and `percentPerWhole` |
| `hashing.h` | `hashing::mixBits` and `hashing::mixCell`, repeatable hashes that turn small inputs, such as seeds and grid cells, into well-spread bits |
| `rng.h` | `rng::start` and the `rng::draw...` functions, a repeatable xorshift generator whose state each caller keeps |
| `text.h` | `containsIgnoringCase`, a text search that ignores letter case, `findFolderLength`, the length of the folder part of a path, `trimSpaces`, `splitSettingLine`, which splits a settings line into its name and value, and `readWholeNumber` and `readNumber`, which read a whole text as a number |
| `timer.h` | `timer::readClockSec`, the steady clock in seconds |
| `keyboard.h` | `keyboard::isKeyDown` and `keyboard::isNewPress`, which read the key state from Windows |
| `protected_memory.h` | `memory::writeProtected` and `memory::writeFunctionPointer`, which write to memory pages that are not writable, such as code, vtables, and import slots |

## Allowed includes

None (`mod/dependencies.txt`).

## Namespaces

- `mod::`: the functions of `mod.h`, and the `installTypedHook` template of `core_api.h`
- `hashing::` and `rng::`: the functions and constants of `hashing.h` and `rng.h`
- `segment::`, `timer::`, `keyboard::`, and `memory::`: the functions and constants of `segment.h`, `timer.h`, `keyboard.h`, and `protected_memory.h`
- Global namespace: the `V2` type and the helpers of `vector.h` (`vecAdd`, `vecMult`, `vecDot`, `vecLen`, ...), `fast_math.h` (`sine`, `cosine`, `exponential`, ...), and `text.h`

## Contracts

`CoreHost_` and `CoreApi_` both start with `apiVersion`. A change to either struct needs a new `api::layoutVersion`. The core refuses a `CoreHost_` of another version, and the loader refuses a `CoreApi_` of another version.

## Set-up, teardown, and threads

None. The vector, segment, math, text, clock, and hash helpers have no state, and any thread may call them. A random generator state belongs to its caller; two threads must not share one.

## Owner

Zelkin1 (GitHub)

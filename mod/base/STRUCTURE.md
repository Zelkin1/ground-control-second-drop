# Structure of base/

The [map of mod/](../STRUCTURE.md) shows the links between this folder and the others.

The folder holds headers only. In the diagrams, `--` is a call, and a file name in parentheses after a call names the header that defines the called function. `tools/list_function_links.py` prints the same links from the code, with the calls into headers in its `headers` column.

```
Calls from outside the folder: most areas call the functions below.
Calls between the files:
segment.h -- vecAdd, vecCross, vecDot, vecLen, vecLenSquared, vecMult, vecSub --> vector.h
Variables shared between the files and with other folders: none.
Includes between the files: segment.h includes vector.h.
```

## core_api.h: the interface between the loader and the core

```
installTypedHook
```

## fast_math.h: fast approximations of math functions, and whole-number helpers

```
squared
roundToInt
floorDivide
floorModulo -- floorDivide
clampFloat
smoothStep -- squared
sineTurns -- roundToInt, squared
cosineTurns -- sineTurns
sine -- sineTurns
cosine -- cosineTurns
exponential -- roundToInt
```

## hashing.h: repeatable hashes of seeds and grid cells

```
mixBits
mixCell -- mixBits
```

## keyboard.h: reads the state of keyboard keys from Windows

```
isKeyDown
isNewPress -- isKeyDown
```

## protected_memory.h: writes to memory pages that are not writable

```
writeProtected
writeFunctionPointer -- writeProtected
```

## rng.h: repeatable random numbers

```
start
drawFraction
drawSignedFraction -- drawFraction
drawIndex -- drawFraction
```

## segment.h: math of line segments and polylines

```
getClosestPoint -- vecAdd, vecDot, vecLenSquared, vecMult, vecSub (vector.h)
measureDistance -- getClosestPoint, vecLen, vecSub (vector.h)
doCross -- vecCross, vecSub (vector.h)
measureTotalLength -- vecLen, vecSub (vector.h)
countSpacings
```

## text.h: searches, trims, and splits texts, and reads numbers from them

```
containsIgnoringCase
findFolderLength
trimSpaces
splitSettingLine -- trimSpaces
readWholeNumber
readNumber
```

## timer.h: reads the steady clock in seconds

```
readClockSec
```

## vector.h: the `V2` type and its vector math

```
operator==
vecAdd
vecSub
vecMult
vecDot
vecCross
vecLenSquared -- vecDot
vecLen -- vecLenSquared
vecTurnRight
vecNormalize -- vecLenSquared, vecMult
vecToFacingFrame -- vecDot, vecTurnRight
vecToMap -- vecAdd, vecMult, vecTurnRight
```

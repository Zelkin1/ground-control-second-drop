# sound

The sound area changes the game audio: the loading music on repeat during a mission, and a separate volume for the computer voice announcements.

## Files

| File | Content |
|---|---|
| `music_loop.cpp` | keeps the loading music playing during a mission (`music_loop` setting), with a pause between repeats |
| `ai_voice_volume.cpp` | the volume of the voice announcements (`ai_voice_volume` setting), and its "AI voice" slider on the General options page |

## Public header

`sound.h` declares `music::installHook` and `voice::installHook`.

## Allowed includes

`base`, `game`, `core`, `interface` (`mod/dependencies.txt`).

## Namespaces

- `music::`: `music_loop.cpp`
- `voice::`: `ai_voice_volume.cpp`

## Set-up and teardown

`start_core` calls both install functions. The loader removes the hooks when it unloads the core.

## Threads

The area starts no threads.

## Owner

Zelkin1 (GitHub)

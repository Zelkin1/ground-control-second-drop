# sound

The sound area changes the game audio: the loading music on repeat during a mission, and a separate volume for the computer voice announcements.

## Files

| File | Content |
|---|---|
| `music_loop.c` | keeps the loading music playing during a mission (`music_loop` setting), with a pause between repeats |
| `ai_voice_volume.c` | the volume of the voice announcements (`ai_voice_volume` setting), and its "AI voice" slider on the General options page |

## Public header

`sound.h` declares `music_loop_install_hook` and `ai_voice_install_hooks`.

## Allowed includes

`base`, `game`, `core`, `interface` (`mod/dependencies.txt`).

## Name prefixes

- `music_loop_`: `music_loop.c`
- `ai_voice_`: `ai_voice_volume.c`

## Set-up and teardown

`start_core` calls both install functions. The loader removes the hooks when it unloads the core.

## Threads

The area starts no threads.

## Owner

Zelkin1 (GitHub)

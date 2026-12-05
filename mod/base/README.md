# base

The base area holds the code that every other area may use: the log, the 2D vector math, the fast sine and exponential, and the interface between the loader and the core. It has no state of its own and includes no other area.

## Public headers

| Header | Content |
|---|---|
| `mod.h` | `mod_write_log` and `mod_get_game_folder_path`. The loader and the core each define them: the core sends its log lines through the loader. |
| `core_api.h` | `CoreHost` (loader services for the core), `CoreApi` (core functions for the loader hooks), `CORE_API_VERSION`, and `InstallHookFunction` |
| `vector.h` | the `V2` type and inline vector helpers |
| `fast_math.h` | inline sine, cosine, and exponential approximations for code that calls them many times per frame, and `floor_divide`, a whole-number division that rounds down |

## Allowed includes

None (`mod/dependencies.txt`).

## Name prefixes

- `mod_`: the functions of `mod.h`
- The helpers of `vector.h` (`v2`, `add`, `sub`, `dot`, `len`, ...) and `fast_math.h` (`sine`, `cosine`, `exponential`, ...) keep their short names.

## Contracts

`CoreHost` and `CoreApi` both start with `api_version`. A change to either struct needs a new `CORE_API_VERSION`. The core refuses a `CoreHost` of another version, and the loader refuses a `CoreApi` of another version.

## Set-up, teardown, and threads

None. The vector and math helpers have no state, and any thread may call them.

## Owner

Zelkin1 (GitHub)

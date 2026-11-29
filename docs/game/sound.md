# Sound and music

This file covers the MP3 stream player, the loading music, the mission soundtrack, the sound manager with its emitters, and the voice announcements. See [README.md](README.md) for the conventions.

## MP3 streams (`SE_StreamMp3`)

A stream plays an MP3 file into a DirectSound buffer, with one update thread per playing stream (0x53d0d0).

| Offset | Meaning |
|---|---|
| `+0x00` | handle of the update thread; it stays set after the thread ends |
| `+0x04` | read by StopPlayback (0x53cf90), which ends the update thread through it |
| `+0x0c` | playing flag |
| `+0x0d` | loop flag |
| `+0x10` | `IDirectSoundBuffer`; `SetVolume` is at vtable offset 0x3c |
| `+0x1c` | a fade-in or fade-out runs |
| `+0x34` | volume in hundredths of a decibel |

| Address | Function |
|---|---|
| 0x53c7b0 | `FadeInPlay` (this, thread flag, loop flag → `+0xd`, fade milliseconds); starts at the volume −4000 |
| 0x53c850 | `FadeOutStop` (milliseconds); refused while a fade runs (`+0x1c` ≠ 0, "ALREADY FADING") |
| 0x53c820 | `Stop` |
| 0x53c780 | `Play` (thiscall: stream, threaded flag, loop flag; returns a byte; `ret 8`); 0x53cfe0 rewinds the file (precache 0x53c700 → 0x53e210) and plays at the stored volume |
| 0x53c8b0 | sets the volume (float; stored in `+0x34`); skips the buffer while a fade runs |
| 0x53c500 | deletes the stream |
| 0x53cd90 | fills the buffer: with the loop flag, 0x53dfc0 rewinds the file at its end (0x53e210, file offset 4); otherwise it pads with silence and logs "reached end of sample, stopping playback" |
| 0x53d070 | creates the update thread; refuses when `+0` is set |

Every music start of the game passes the loop flag 1. The thread starts through 0x5e8b35; whether its handle needs a close is unknown (TODO: confirm).

## Loading music

* `SessionClient::Init` (**0x4a4af0**) calls `StartLoadingMusic` (**0x4a4c30**): a random `sound/soundtrack/track%d.mpd` from 1 to 8 (in music.sdf), a stream at `SessionClient` `+0`, a fade-in of 5000 ms, and the music volume option `[[0x69b69c]+0x48]+8` (0 → no stream).
* `SessionClient::SessionUpdate` (**0x4a6950**) runs at each session update: the `CL_Session` update (0x4a39f0, session at `SessionClient` `+0xac`), then `StopLoadingMusic` (**0x4a4d00**, thiscall: session client; first bytes `push esi; mov esi, ecx; mov ecx, [esi]`). That function starts `FadeOutStop(5000)`, keeps the result in `+4` (it tries again while the fade-out is refused) and deletes the stream once it has stopped.
* The session teardown (0x4a49e0) stops and deletes a remaining loading stream, then destroys `CL_Session` (0x4a0640, which runs the soundtrack destructor 0x4b9680).

## Mission soundtrack (`CL_SoundTrack`, `CL_Session` `+0x24`)

| Offset | Meaning |
|---|---|
| `+0` | stream of the current track |
| `+4` | old stream that fades out |
| `+8` | path of the current track |
| `+0xc` | volume |

* The script command `SoundTrack` (file name) becomes the message 0x6d, which `ParseSoundTrack` (0x4a30e0) hands to the play function (**0x4b9710**): `sound/soundtrack/%s`; refused while `+4` is set; the current track moves to `+4` with `FadeOutStop(5000)`, and the new track fades in over 5000 ms.
* The update (0x4b97c0) deletes stopped streams. The volume function (0x4b9820; called by the options apply 0x4a3ca0) deletes both streams at volume 0, and starts the `+8` track again when the volume rises above 0 with no current track.
* The factor function (0x4b9890), called by 0x4b15a0 from `CL_Session::InterfaceUpdate` (0x4a3a70), lowers the soundtrack to × 0.33 while the message box (`IGMessageBox2`, 0x4cbf70) shows a message, and brings it back to 1 at 0.5/s.
* Mission scripts (`.SCT` in Missions.sdf): nearly every campaign script sets a soundtrack at its start. Most set an ambient loop (`AMB*.MPD`: AmbDesertDay, AmbDesertNight, AmbJungleDay, AmbWinter, AmbWinterDisturbance, AmbGrassLands); MISSION1, 6, 10, 12, 15, TUTORIAL 1 to 3 and W_MISSION2, 10, 15 set music (`TRACKn.MPD`). So the "music that fades away" at a mission start is the loading music, crossfaded into the ambient loop.
* Seen in game: MISSION3 sets an ambient soundtrack at its start.

## Sound manager and emitters

* The sound manager is at `[0xc09724]`: device `+0`, sounds by number `+4`, sound count `+8` (16-bit). A sound holds its channels at `+0xc` (0x18 bytes each: buffer `+0`, emitter `+0x14`) and its channel count at `+0x10` (byte).
* A sound emitter (vtable **0x6128ec**) has: slot 1 frequency override (0 = default), slot 2 returns 1, slot 3 the position, slot 4 a float frequency factor (× 0.025), slot 5 the sound number. 0x53d780 hands an emitter to the manager (0x53b2e0 → 0x53bd10), which picks a channel by distance (0x53c1a0), sets the volume from the distance (0x53c080, at least −4000; set by 0x53bf30 = `IDirectSoundBuffer::SetVolume`, vtable `+0x3c`), the pan (0x53c0e0) and the frequency (0x53bfd0, `SetFrequency` `+0x44`, 100 to 100000). 0x53d790 stops an emitter (0x53be60, `Stop` `+0x48`).
* 0x53f4c0 ends with `or eax, -1; ret`; as slot 5 it gives the sound number −1, which is not below the sound count, so the manager returns early.
* The dropship visual holds an emitter at `+0xc` for the engine sound 0x47; its destructor (0x4da0e0) writes the vtable 0x6128ec back.

## Voice announcements

The interface queues voice announcements with 0x4c2f50; see [interface.md](interface.md#announcements). The file table (0x6129a4) holds the lines of the computer announcer: drop zones, mission failed and accomplished, "squad N taking friendly fire", "enemy attacking squad N", "unit lost squad N", "squad N destroyed", "squad N recharging", allied and enemy units and structures destroyed (`enemyinfantrydestroyed.wav` and others), and "reinforcements available".

## Volume options

The three volume sliders are on the General page of the options menu.

* The options block is at `[0x69b69c]+0x48` and holds 0xa4 bytes. It holds the music volume at `+8`, the voice volume at `+0xc` and the effects volume at `+0x10`, as floats from 0 to 1. The defaults (0x420390 with the flag 0) are 0.5, 0.9 and 0.9.
* The save function (0x41b970) writes the file `data/games/settings.dat`: a 16-bit version 0x131, two name strings, the byte count 0xa4 and the options block, the byte count 0x6c and the video settings `+0x7c0`, then more blocks. Each block is written with a fixed size.
* The menu edits a copy at `[0x69c018]` (0x10c bytes; made by 0x420580 with the constructor 0x4204a0, deleted by 0x4205e0). The copy holds a pointer to a copy of the video settings at `+0` and a copy of the options block at `+0x68`. So the sliders edit `+0x70` (music), `+0x74` (voice) and `+0x78` (effects).
* The load function (0x4206f0, thiscall: copy, byte flag; `ret 4`) copies the options block into the copy. With the flag set, it then sets the copy to the defaults. The constructor calls it with 0, the Reset button (0x474dd0) with 1, and the Back button (0x474df0) with 0. The constructor also keeps the three volumes in 0x69c010, 0x69c00c and 0x69c008, and the load function writes them back into the options block.
* The Accept button (0x474cc0) calls the copy-back function (0x420610, thiscall: copy), which copies the options block back and applies the video settings. It then applies the volumes of the menu streams (0x456010) and saves `settings.dat` (0x41b970). Accept does nothing while the 16-bit value at copy `+0x54` is 0 (TODO: confirm what that value is).

The page builder (0x4748f0, cdecl: page) builds the General page. The game calls it through a table entry (0x670afc), not with a direct call. Its labels come from `localization/options_general.loc`: 0 reduced violence, 1 music volume, 2 voice volume, 3 effects volume, 4 squad markers, 5 waypoints, and 6 full-screen movies (only in the Data1 and Data2 copies of the file). It adds, in this order: the violence check box (only when `[0x69b69c]+0x17c` is below 2 and byte `[0x6e5610]+0xc4` is 0), the music, voice and effects sliders, and the check boxes bound to copy `+0x7d`, `+0x7c` and `+0x108`.

| Address | Function |
|---|---|
| 0x4629b0 | slider constructor (thiscall: slider, 0); the slider takes 0x5c bytes from the game's `operator new` (0x5e89be) |
| 0x462400 | sets a label (thiscall: label, text); it copies the text with the game's `operator new`. The slider label is at `+0x34`, and its text pointer at `+0x38` |
| 0x462d40 | binds a slider to a float (thiscall: slider, float pointer; `ret 4`); it stores the pointer at `+0x34` and sets `+0x58` to 1 |
| 0x467cc0 | adds a widget to a page (thiscall: page, widget, 0) |
| 0x462470 | check box constructor (0x50 bytes); 0x49b990 binds it to a byte |

The builder sets the slider range in `+0x50` (0) and `+0x54` (1.0), and calls slot 4 of the widget vtable with (0, 0, −1, −1) to set its area. It sets each label before it binds the slider, and adds the slider to the page right after the binding.

## Voices and their volume

* The conversion function (0x53b4c0, cdecl: float volume, returns an integer) limits the volume to the range 0.1 to 1. It returns 4000 × log10(volume) in hundredths of a decibel, from −4000 to 0, through `_ftol` (0x53f8d0), which cuts off the fraction. So a voice slider at 0 still plays voices at −40 dB.
* 0x53d200 (cdecl: float) sets the voice volume at `0xc09740` to the converted value; 0x53b490 sets the effects volume at `0xc09738` the same way. The emitter volume function (0x53c080) and 0x53bb60, 0x53bc10 and 0x53b4b0 read the effects volume (TODO: confirm how).
* A voice object (made by 0x53b430 with the sound manager and 4) holds its DirectSound buffer at `+0`. 0x53d4a0 (thiscall: voice, file name) loads a file into it. The play function (0x53d660, thiscall: voice) calls `Stop`, `SetCurrentPosition(0)`, `SetVolume` with the value at `0xc09740`, and `Play`. 0x53d6e0 is called before a new play (TODO: confirm that it tests whether the voice still plays).
* The play function has two callers. `IGMessageQueue::Update` (0x4c3070) plays the announcements with the voice at queue `+0x18` (made by 0x4c2ec0). The squad reply function (0x4c6980) plays the replies of the squads with the voice `[0x6eafe0]`; it picks the file from the table 0x6e778c by the squad kind (`+0x44`), the reply number and one of three variants. The voice volume is read only when a voice starts.
* The options apply of `CL_Session` (0x4a3ca0) passes the voice and effects volumes to 0x4ac240 (thiscall: interface, …). That function keeps the voice volume at interface `+0x10de0` and the effects volume at `+0x10de4`. It gives the voice volume to the message box (0x4cbf20; message box at interface `+0x8e8`, voice stream `+0x6c`, volume `+0x74`; volume 0 deletes the stream) and to 0x53d200.
* While the message box shows a mission message (0x4cbf70), 0x4b15a0 lowers the voice volume, the effects volume and the soundtrack to × 0.33 (`0x611f74`). It sets the state at interface `+0x10de8` to 1. After the message, the state is 2, and the factor at `+0x10dec` rises at 0.5 per second back to 1 (state 0). Announcements and squad replies that start during a message are therefore quieter, while the message voice keeps the full voice volume. 0x4b15a0 calls `IGMessageQueue::Update` before it updates this state.
* The menu streams (0x456010): the menu music at `+0x48` plays at the music volume, and a second stream at `+0x4c` at the voice volume (TODO: confirm what it plays).

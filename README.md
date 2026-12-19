# Wolper Replay

Client-side demo recording and playback for Paladins.

Paladins ships a demo recorder, but it was built to run on a server. On a
client it writes a file that is missing most of the match, and playing one back
crashes or leaves effects hanging in the air. Replay hooks the recorder so a
client writes a complete demo, then repairs playback wherever a client never
held the state a server would have supplied. The recorded bytes are the
engine's own. Clips are the one exception: they are cut from a finished
recording's own packets, renumbered so the cut stands on its own.

[REPLAY-OVERVIEW.md](REPLAY-OVERVIEW.md) describes the result for players.
[STREAMING.md](STREAMING.md) covers live sharing through the relay.

Replay is a product of [Wolper](https://github.com/thprinkleth/Wolper), at
`runtime/products/replay` there. Its settings are kept in
`%APPDATA%\Wolper\replay.json`.

## Layout

```
src/Replay/
├── ReplayProductExtension.cpp   Registration with the Wolper host
├── ReplayProductComposition.cpp Standalone module entry point
├── ReplayState.h                Settings in memory; ReplaySettings.cpp owns replay.json
├── ReplayInput.cpp              Record and player-menu keys
├── ReplayRuntime.*              Game thread: requests, session lifecycle, snapshot
├── ReplayCompatibility.h        Facade of the hook layer
│
├── Compat/                      Hooks that make the game behave
│   ├── GameBuildLayout.h        Every offset, mask and signature. Start here after a game update.
│   ├── HookGroup.*              One lazily installed set of detours; FindCode
│   ├── HookInstall.cpp          Core signature scan and session activation
│   ├── CompatState.*            Recording/playback flags, cached classes, demo-driver masking
│   ├── SharedHooks.*            ProcessEvent and the script dispatcher
│   ├── RecordingHooks.*         Client → demo file
│   ├── PlaybackHooks.*          Spectator ownership, Wwise index guards, projectile endings
│   ├── WwiseStats.*             Read-only Wwise pool and emitter counts
│   ├── AudioEmitters.*          Registers emitters Wwise dropped while its pool was full
│   └── …                        One file per repair; each header says what it fixes
│
├── Runtime/                     Game-thread services
│   ├── ReplayEngineAccess.*     Validated UObject access across world travel
│   ├── ReplayPlaybackSession.*  Load phases and asset precaching
│   ├── ReplayTransport.*        Pause, speed, seeking
│   ├── ReplayRoster.*           Who can be watched and which seat they hold
│   ├── ReplayCooldowns.*        Ability cooldowns rebuilt from replicated events
│   ├── ReplayAmmo.*             Ammo rebuilt from replicated state
│   ├── ReplaySpectatorHud.*     Skill, card and ammo HUD painting for the spectator
│   ├── ReplaySoundCheck.*       Whether playback makes sound, and the report a viewer copies
│   ├── ReplayCatalog.*          The replay list, indexed on a worker
│   ├── ReplayLibrary.*          .demo files on disk: names, rename, archive
│   ├── ReplayClips.*            Clip marks and the worker that saves them
│   ├── ReplayClipFile.*         Cuts a frame range into a standalone demo
│   └── ReplayFavorites.*        Starred files
│
├── Streaming/                   Live sharing: recorder, relay client, viewer
├── Support/ReplayMemory.*       Guarded reads. Every raw offset goes through this.
├── Support/SoundOutputMeter.*   This process's Windows audio sessions: volume, mute, level
├── ReplayUi.cpp, Ui/            The ImGui tab, overlay and panels
```

## Threads

The interface and the catalog worker never touch a UObject.

```
UI / input thread             Game thread                      Engine
ReplayRuntime::Request*() ──► queue
                              ReplayRuntime::OnGameTick()
                                ├─ EnsureInstalled()       ──►  signatures resolved once
                                ├─ resolve world/controller
                                ├─ playback phases, repairs
                                ├─ execute one request     ──►  DEMOREC / DEMOPLAY / Rewind
                                └─ publish Snapshot
ReplayRuntime::GetSnapshot() ◄─ copy

Catalog worker: index the directory, parse each .demo, publish an immutable catalog
Clip worker: cut the marked frames out of the replay file into a new .demo
Publisher worker: read the growing recording, upload chunks (STREAMING.md)
Sound meter worker: sample the game's Windows audio sessions while playback runs
```

A request that can replace the world (play, stop, checkpoint restore) ends the
tick without publishing through the old pointers, and
`ProductExtension::NotifyEngineObjectsInvalidated()` tells the host to abandon
the actor Tick dispatch the request ran inside.

## Hooks

`ReplayCompatibility::EnsureInstalled()` runs each tick until the script
packages are loaded, then scans the mandatory signature set once. A missing
signature disables Replay for the process; a partly hooked session is worse
than none. Everything else is a `HookGroup`: a module declares how to resolve
its targets and which detours to attach, and a session installs it on first
use. Hooks stay attached for the process lifetime and forward untouched while
neither session is active.

### Recording

`UDemoRecDriver` reuses the server replication path, so the hooks supply what
a client lacks:

| Group | Fixes |
| --- | --- |
| Marshal safety (mandatory) | The marshal resolves its connection through the live server connection, never the demo driver's `ClientConnections[0]`. Stays active while the engine still holds the driver after a stop. |
| Recording | Admits only actors that were ever server-owned plus predicted projectiles, so local map actors cannot exhaust the 2,048 channels. Marks actors dirty from inbound bunches. Synthesizes health, aim and the recorder's own Strix stealth juice for the demo connection. Presents local actors as `SimulatedProxy`. Mirrors accepted server RPCs. Serializes an actor's final state before its closing channel destroys it. Tears off finished projectiles. |
| Process event (shared) | Mirrors the simulated-projectile ring and accepted RPCs before the client consumes them; arms projectile tear-off at terminal events. |
| Live combat feedback | Starting a demo reroutes combat messages and zeroes the local player id; keep damage numbers working. |
| Combat HUD filters | Enables the native damage, crit and healing filters for demo clients. |
| Chat audio, camera shake, ability timers | Local presentation that rejects or misroutes while a demo driver exists. |

### Playback

| Group | Fixes |
| --- | --- |
| Decal pools, camera ownership, pawn materials, pawn bone maps (mandatory) | Null references a checkpoint restore leaves behind that native code dereferences. |
| Playback (mandatory) | Keeps the demo spectator as the local controller, validates the Wwise position index, restores Ak emitter registrations. |
| Script dispatch (mandatory) | Observes the script frames for explosions and cooldown events. |
| Package stand-ins | Loading art that a mod changed on either side or that this game lacks, and recorder-only mod packages, which would otherwise fail the map load. |
| Pawn presentation | Precaches champion assets before the native device setup. |
| Ammo HUD, received healing, capture HUD, ability timers, ultimate icon, scoreboard, freecam health bars | HUD elements that read owner-only or local-player state. |
| Fast-forward | Drops the RPCs and defers the property notifications of packets played without their effects: a clip's preamble and a forward seek (see Seeking and Clips). |

Repairs that run inside `ProcessEvent` rather than as detours: camera tick
guard, spectator keybinds, animation-node caches, Strix stealth, lane pusher
sync, simulated projectile events, cooldown observation and the pre-rewind
reset. `DeployableLinks` and `ReplayObjectiveAlerts` run on the runtime tick,
`MountPresentation` through the roster refresh, `SeekPresentation` around each
checkpoint restore, and `AssetPrecache` through the playback session.

## Seeking

Paladins can only restore its own checkpoints: full-world snapshots taken
once a second of replay while playback runs (raised from the native five), and
thinned out once there are 1,800 (raised from the native 400; about 150 to
190 KB each, so up to about 300 MB). The timeline accepts any moment, so
`ReplayTransport::Seek` combines two steps:

1. When the target lies behind the playhead, or a checkpoint more than ten
   seconds ahead of the playhead lies before it, restore the latest checkpoint
   before the target.
2. Play the packets from there to the target in one tick with the world
   paused. The demo driver plays every record up to its frame counter in the
   next tick, so the transport sets that counter to the target. A 6-minute
   jump is about 45,000 bunches and 1 MB, almost all of it property updates
   of actors that live through the jump.

During step 2 `FastForward` drops RPCs and defers `ReplicatedEvent`, so the
catch-up does not replay the sounds and effects on the way. No checkpoints
are captured inside a skipped stretch, so a later jump back into it restores
the one before the jump and plays forward from there, again in one tick. The
paused ticks must stay few: a first version stepped two seconds of replay per
paused tick, so what spawned on the way never aged, frames slowed and a
particle buffer crashed after about a minute (2026-10-09). The world resumes with the earlier pause
state and speed; a pause or speed change during the catch-up applies then. A
native checkpoint jump during the catch-up cancels it.

## Clips

A clip is a standalone `.demo` cut from a saved replay while it plays. The
player marks a start and an end frame; `ReplayClipFile` writes the file on a
worker, and the result appears in the library like any recording.

A demo cannot simply start mid-match, because the actors that exist at the
cut were opened, and got their state, in earlier packets. The clip's layout:

| Frame | Content |
| --- | --- |
| 0 | An empty record that marks the file as a clip, then the preamble: the control channel and the whole history of every channel still open at the cut. Channels closed before the cut are left out, and the reliable sequences after them on the same index move down to stay contiguous. |
| 1 | Empty. The driver plays frames 0 and 1 together in the first tick after the map loads, so the preamble ends before the clip's first frame. |
| 2 onward | The clip's records, byte for byte apart from packet ids and reliable sequences. |

Packet header fields have fixed widths, so ids and sequences are rewritten in
place, and the writer re-parses the result before saving. Replaying the
preamble would also re-run its RPCs and every recorded property change, so
`FastForward` drops RPCs and defers `ReplicatedEvent` for actor bunches of
frames 0 and 1, then fires each deferred event once per actor and property.
The world starts like a recording made at the cut.

The preamble is as large as the history it replays: a clip from late in a
match is close to the size of the recording up to that point, and loading it
replays that history in one tick.

## Rules

- Every raw offset is read through `ReplayMemory` and fails closed. Validate
  the value anyway.
- Retained UObjects are checked against `GObjects` before use
  (`ReplayEngine::IsLiveInstance`). Hot native paths use ordinary class checks.
- Recording hooks are the hottest path: no playback class checks, no object
  probes, no object-table walks.
- Object-table walks run only at seek boundaries or session start.
- Native structures stay engine-owned: arrays are compacted in place, never
  freed; Wwise's position index is validated, never rewritten.
- SEH forwarders hold no C++ objects; paired mask/restore calls replace RAII
  where MSVC `__try` is required.
- A world restore can run inside a hook's dispatch. Capture
  `SeekGeneration()` first and abandon the rest when it changed.
- Nothing is written to disk besides the engine's own recording and clips cut
  from its packets.

## After a Paladins update

1. Update `Compat/GameBuildLayout.h`. Nothing else holds build numbers.
2. If the log says `replay compatibility signatures were not found`, a
   mandatory pattern no longer matches and Replay is disabled for the process.
3. `waiting for …` means the script packages had not loaded yet; that retries.
4. A missing optional group logs `replay hooks unavailable` and the session
   continues without that repair.

## License

The code is published to be read. [`LICENSE`](LICENSE) does not allow using,
changing or redistributing it without the author's permission.

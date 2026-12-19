# Replay playback contract and Compat triage (draft, 2026-10-22)

Status: proposal. Nothing in this document is implemented yet.

## 1. Why this exists

Paladins demos are a client-side capture of what the server replicated to one
client. Everything that client computed locally, and everything the server sent
only to that client's controller, is not in the stream. The replay product
closes those gaps one at a time, and the result is `src/Replay/Compat`:

| | |
|---|---|
| Compat modules | 40 (7,589 lines) |
| Native signatures the product scans | 67 patterns, 105 struct offsets |
| Commits touching Compat since 2026-09-01 | 64 |
| Highest churn | HookInstall 31, SharedHooks 23, RecordingHooks 18, PlaybackHooks 15, PawnPresentation 14 |

The modules are individually reasonable. The problem is that there is no stated
line between "must be exact", "best effort" and "out of scope", so every
difference from the live game becomes a fix, and every fix is a new hook with
its own capture, storage and restore path. This document draws that line and
sorts the existing modules against it.

## 2. The contract

A replay shows the match as a spectator standing in the recorder's seat would
have seen it on the live client. Playback is a clone of the recorder's client,
not a reconstruction of the server.

Every piece of state falls into one of five classes. The class decides what
playback owes the viewer.

| Class | What it is | Playback owes | Mechanism |
|---|---|---|---|
| **A. World** | Replicated to every client: actors, movement, projectiles, deployables, objectives, scoreboard data, sounds posted on actors | Exact. Any gap is a recorder bug | Recorder admission and role repair (RecordingHooks) |
| **B. Recorder-only** | Sent only to the recorder's controller or computed on the recorder's own pawn: own health, own view rotation, simulated-projectile ring, controller sound RPCs, round countdown, own Strix juice | Exact when viewing the recorder; present in the file | One typed side-channel written by the recorder (section 4) |
| **C. Local-only** | Never on the wire for anyone, computed from each client's own devices: cooldowns, ammo, timer bars, ult readiness of *other* players | Shown only when derivable from class A data by a generic rule. Otherwise hidden, never guessed | One ability-state model, no champion-specific rules |
| **D. Viewer-local** | Depends on the viewer's machine, not the recording: missing packages, loading art that differs between recorder and viewer, no account voice packs, Wwise pool size, freecam colours, spectator keybinds | Exact. These are generic and finite | Keep as hooks |
| **R. Recorder-invisible** | Side effects DEMOREC has on the recorder's own live game: demo driver mistaken for a demo client, spectator first in ControllerList | Recording must not change the live client at all | One module that masks the demo driver and redirects first-controller lookups |

Rules that follow from the table:

1. **No champion-specific code in Compat.** A champion mechanic that needs
   its own hook is out of scope unless it can be expressed as one row in a
   generic table (section 4.3). Strix stealth juice is the test case.
2. **Class C shows nothing rather than something plausible.** No observed-peak
   ammo, no inferred timers. If the rule is not exact, the HUD element is
   hidden for that pawn.
3. **Checkpoint-restore repairs are one subsystem**, not eight modules. Every
   dangling-reference guard registers with it (section 5).
4. **Sound has one owner** with one pool policy (section 6).
5. **Every Compat module states its class** in its header comment. A module
   that cannot name its class does not belong in Compat.

## 3. Verdicts

KEEP = stays as a module. MERGE = functionality stays, module dissolves into
the named shared mechanism. DROP = delete, or demote to "hidden when unknown".

### Infrastructure (keep)

| Module | Class | Verdict | Notes |
|---|---|---|---|
| HookGroup, HookInstall, CompatState, GameBuildLayout | — | KEEP | HookInstall's two install lists are the only place the module set is enumerated. Fine. |
| SharedHooks (ProcessEvent chokepoint) | — | KEEP, restructure | `PlaybackProcessEvent` calls seven modules by name in an implicit order. Replace with a registration table of `BeforeScript`/`AfterScript` observers so adding one does not edit the chokepoint. |
| RecordingHooks + RecordingAdmission | A | KEEP | This is the recorder: admission, role repair, tear-off, closing-actor flush, channel budget. Core and correct. Move `SynthesizeHealth`/`SynthesizeSpectatorRotation`/`SynthesizeOwnStrixStealthJuice` out (section 4.3). |
| PlaybackHooks | A / crash guard | KEEP, split | Three unrelated things: controller-switch guard, audio-position-index SEH guards, projectile finishing. Projectile finishing joins ProjectileModel; the SEH guards join RestoreRepairs. |
| ProjectileModel | A | KEEP | |
| FastForward | — | KEEP | Seek and clip core. Gains one duty: keep the last side-channel message per key instead of dropping it (section 4.2). |
| ControllerRpcs, AudioModel | B | KEEP, trim | `BuildLocalPlaybackRpc`, `RefreshRecordingFunctions` and `LocalPlaybackRpc` have no callers. Delete. |

### Class B: recorder-only data

| Module | Verdict | Notes |
|---|---|---|
| SimulatedProjectiles | MERGE → side-channel client #1 | Already is the side channel (hex in ClientMessage). Becomes the first typed message of the shared one. |
| SpectatorState | MERGE → own-pawn synthesis table | Health and rotation of the recorder's pawn, written into the replicated stream before demo serialization. Correct approach, wrong home. |
| StrixStealthJuice (+ `SynthesizeOwnStrixStealthJuice` in RecordingHooks) | MERGE → one table row, or DROP | Two halves of one rule: recorder writes `m_fOwlStealthJuice` into `r_fRemoteOwlStealthJuice`; viewer copies it back on ReplicatedEvent. As a bespoke module it violates rule 1. As a row in the property-mirror table it costs nothing. If the table is not built, drop it. |
| ReceivedHealing | MERGE → combat numbers | Healing numbers for the viewed champion, rebuilt from the replicated flash ring. Same concern as LiveCombatFeedback::HudGroup (which enables the heal filter). One "combat numbers" module. |
| CaptureHud | KEEP | Objective state is class A; the HUD only needs a stand-in CachedPRI. 92 lines, generic. |

### Class C: local-only HUD

| Module | Verdict | Notes |
|---|---|---|
| PlaybackAbilityTimers + Runtime/ReplayCooldowns | MERGE → ability-state model | Timer bars from the form's fire time and refire; cooldowns from the flash ring and cooldown script events. Generic and derivable from class A, so it stays. The Koga Agility special case goes (rule 1). |
| PlaybackUltimateIcon | MERGE → ability-state model | 58 lines whose whole content is "the viewed pawn has no slot-2 device". The model owns that fact. |
| AmmoHud + Runtime/ReplayAmmo | DROP the heuristic | Ammo of other players is not on the wire; "match's observed peak" is a guess (rule 2). Show ammo only where exact: the recorder's own pawn via the side channel. Hide the element otherwise. |
| RecordingAbilityTimers | KEEP as class R | Talent slots missed after DEMOREC on the recorder's own HUD. Belongs with the recorder-invisible module. |

### Class D: viewer-local

| Module | Verdict | Notes |
|---|---|---|
| PackageStandIns | KEEP | Viewer lacks packages the recorder had, or has different loading art. Generic, finite. |
| VoiceLines | KEEP | Viewer without an account has no voice packs. |
| FreecamHealthBars | KEEP | |
| SpectatorKeybinds | KEEP | 37 lines. |
| NativeScoreboard | KEEP | The game's own task-force lists are incomplete in a demo; rows come from PRIArray (class A). |
| AssetPrecache, AudioEmitters, WwiseStats | MERGE → AudioBudget | Section 6. |

### Class R: recorder-invisible

| Module | Verdict | Notes |
|---|---|---|
| LiveCombatFeedback::Group, RecordingChatAudio, RecordingCameraShake, `HookedFindFxPlayerController` (in RecordingHooks), RecordingAbilityTimers | MERGE → RecorderInvisibility | Five hooks, one cause: the game tests "has a demo driver" or "ControllerList[0]" to mean "is a demo client". One module with two tools (demo-driver mask, first-controller redirect) and a list of call sites. |

### Checkpoint-restore repairs (crash guards)

| Module | Verdict | Notes |
|---|---|---|
| CameraOwnership | MERGE → RestoreRepairs | |
| DecalPools | MERGE → RestoreRepairs | |
| PawnMaterials | MERGE → RestoreRepairs | |
| PawnBoneMaps | MERGE → RestoreRepairs | |
| LanePusherSync | MERGE → RestoreRepairs | |
| DeployableLinks | MERGE → RestoreRepairs (PruneBlockers) + class A relink (Relink) | Two concerns in one file. |
| SeekPresentation | MERGE → RestoreRepairs | Already the de facto `AfterSeek` pass; becomes the module's spine. |
| PawnPresentation | MERGE → RestoreRepairs | 329 lines, 14 commits, the biggest sink. Anim-node cache pruning, weapon rebuild, 1P attachment, toggle-pose sync are all "Rewind left a reference to a freed object". |
| MountPresentation | KEEP, simplify after | Class A data without a RepNotify; the creation path is fine. Its duplicate-mesh and posture-stack handling exists only because of restores and shrinks once RestoreRepairs owns that. |

Net effect if every verdict lands: 40 modules become roughly 18, with no loss
of function except the ammo guess. Line count falls less than module count,
because the crash guards keep their bodies; what disappears is the per-module
plumbing, the implicit ordering in SharedHooks, and three dead functions.

## 4. The recorder side-channel

### 4.1 What exists today

`SimulatedProjectiles` already proves the mechanism: the recorder calls
`Recording::SendReplayRpc` with a `ClientMessage` whose string is a prefixed hex
payload, written only into the demo connection; playback intercepts
`ClientMessage` in `PlaybackProcessEvent`, decodes it, and consumes the call
before it reaches chat. It survives streaming (same demo bytes), clips (frame-0
preamble replays open channels, and the recorder's controller channel is always
open) and relay delay.

What it lacks: a message type, a version, a per-type handler registry, and a
policy for fast-forward (section 4.2). Every new class B item would otherwise
copy the encode/decode/prefix boilerplate.

### 4.2 Design

One module, `Compat/SideChannel.{h,cpp}`:

```
struct Message { uint16 type; uint16 version; uint32 key; bytes payload; }
```

- **Transport**: unchanged. `ClientMessage` on the recorder's controller,
  payload hex-encoded with a fixed prefix (`wolper:1:`), one message per RPC.
  The demo's reliable sequence orders them. Keep the string form: it is
  debuggable in a hex dump of the demo and survives `FString` serialization.
- **Recording API**: `SideChannel::Send(type, key, payload)`. Callers never see
  `ClientMessage` or `SendReplayRpc`.
- **Playback API**: `SideChannel::Register(type, version, handler)`. The
  chokepoint consumes every prefixed `ClientMessage` and dispatches by type;
  unknown types are dropped with one log line, which is how a newer recorder
  degrades on an older viewer.
- **Fast-forward**: today `FastForward::BeforeScript` drops every net RPC during
  catch-up, so class B state carried as RPCs would vanish across a seek. Add
  one rule: a side-channel message is held in a map keyed by `(type, key)`,
  last writer wins, and the map is dispatched in `Finish` alongside the
  deferred ReplicatedEvents. Handlers must therefore be idempotent and carry
  full state, not deltas. Simulated projectiles are the exception: they are
  transient and are already destroyed before a restore (`BeforeSeek`), so
  their type opts out of retention.
- **Stream / clip compatibility**: no file format change. A viewer without the
  handler sees `ClientMessage` strings it does not understand and drops them,
  which is the same failure as today.

### 4.3 First clients

| Type | Key | Payload | Replaces |
|---|---|---|---|
| `SimProjectile` | event index | the ring entry | SimulatedProjectiles encode/decode |
| `OwnAmmo` | pawn id | current, maximum | AmmoHud's guess, for the recorder's pawn only |
| `OwnCooldowns` | pawn id | per-slot expiry | Nothing today; closes the recorder-pawn half of the ability model exactly |

Separately, the three "write the local value into the replicated field before
serialization" rules in RecordingHooks (`SynthesizeHealth`,
`SynthesizeSpectatorRotation`, `SynthesizeOwnStrixStealthJuice`) become a
declarative **own-pawn synthesis table** inside RecordingHooks: `{ class,
replicated field, local source, dirty flag }`. They are not side-channel
messages because they ride the actor's own channel, which is better (they
survive restores natively). StrixStealthJuice's playback half becomes a row in
a matching **property-mirror table** `{ class, replicated field, local field
}` applied on ReplicatedEvent. Each table row is one line; champion-specific
rules are allowed there and nowhere else.

## 5. RestoreRepairs

One module replacing eight. Two entry points:

- `AfterRestore(world)`: the current `SeekPresentation::AfterSeek` sequence,
  extended with the decal-pool compaction, deployable blocker pruning, camera
  ownership sweep, and the pawn weapon/anim-cache repairs that today run lazily
  from `BeforeScript`. Runs once per checkpoint restore, under
  `BeginSeekGeneration`.
- `Guard(function name → repair)`: a table for the native call sites that
  still dereference stale pointers between restores (`Tick` on an orphan
  camera, `GetPooledDecal`, replacement-material setter, parent-bone-map
  gather, the anim-node blend natives). The table replaces the hand-written
  `if (name == X) RepairY()` chains in `PawnPresentation::BeforeScript` and
  `SharedHooks`.

Open experiment worth one afternoon before building this: measure a seek
strategy that never calls native `Rewind` to an intermediate checkpoint and
instead rewinds to frame 0 and fast-forwards under `FastForward`. If seek
latency stays acceptable (the current catch-up already runs the demo at high
speed), the entire dangling-reference class disappears and RestoreRepairs is
not needed. The 2026-10 seek work found frozen-time catch-up crashed, so this
is not free, but it is the only lever that deletes the class instead of
organizing it.

## 6. AudioBudget

Three modules and four historical patches share one invariant: Wwise's default
pool must keep room for emitters, and a full pool silences players for good.
Today the policy is split: 75% / 95% thresholds in AssetPrecache, 95% in
AudioEmitters, bank ordering in AssetPrecache, object rooting in
AssetPrecache, re-registration in AudioEmitters, read-only stats in WwiseStats.
The shared SoundPool raises the pool from 16 to 64 MB before Wwise starts, and
AssetPrecache drops the last live match's cached lineup at playback start,
which the game otherwise precaches into every replay as a second lineup.

One module with one policy block:

```
reserve   = 5% of pool for emitters, always
base banks load first, then skin banks, each only while used + size < reserved - reserve
dropped emitters re-register once a pass later, only while under the same line
audio objects rooted at playback start, released at stop
```

WwiseStats stays as the read-only probe (ReplaySoundCheck uses it). The pool
spike that fills it has never been captured; the module should log pool usage
at every bank load and emitter restore so the next silent replay comes with
numbers.

## 7. Order of work

Each step is independently shippable and verifiable in game.

1. Delete dead code (AudioModel) and write the class comment on every Compat
   header. Half a day. Makes the rest reviewable.
2. SideChannel module with SimulatedProjectiles as its first client, plus the
   fast-forward retention rule. No behaviour change intended; verify with an
   existing recording and a seek across a projectile-heavy fight.
3. RecorderInvisibility: fold the five class R hooks. Verify damage numbers,
   chat sounds, camera shake and talent timers on the recorder during DEMOREC.
4. AudioBudget. Verify with the Tyra/skin-bank recording that motivated the
   last three sound fixes.
5. Ability-state model: PlaybackAbilityTimers + ReplayCooldowns +
   PlaybackUltimateIcon, Koga rule removed; AmmoHud demoted to exact-or-hidden;
   `OwnAmmo` and `OwnCooldowns` side-channel types added.
6. Synthesis and mirror tables in RecordingHooks; StrixStealthJuice becomes a
   row.
7. The Rewind-free seek experiment. Then either RestoreRepairs or deletion of
   the restore-repair modules.

Steps 1 to 4 do not change what the viewer sees. Step 5 removes the ammo guess
and is the only user-visible regression; it is the contract working as
intended.

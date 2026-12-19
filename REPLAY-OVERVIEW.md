# How Wolper Replay makes a Paladins replay work

Paladins can make a demo file, but its built-in recorder expects to run on a
server. A client-recorded match is therefore incomplete when played back: some
information was never saved, and some game presentation normally happens only
for the local player.

Wolper Replay fills in those gaps while recording and rebuilds the missing
presentation while the demo plays. It does not change the recorded match or
invent a new result; it uses the information the client and demo already have
to give the spectator a complete, watchable match.

## Recording the match

- **Safe client recording** — makes the game's demo recorder operate safely
  from a game client instead of only from its usual server environment.
- **Player state** — preserves the health, death state, and camera direction a
  spectator needs to follow each player correctly.
- **Projectiles** — records the events the server sends about each projectile
  (spawn, explosion, detonation, bounce, homing target, return) so the replay
  can fly it the way a live client does. Projectiles that are not driven by
  those events keep enough of their spawn, impact, explosion, and removal
  sequence for them not to hang in the air later.
- **Final moments** — when the server removes an object in the same moment it
  changes it, such as a detonated Bomb King bomb, records that last change
  first so the replay still shows it.
- **Game events and sounds** — keeps the relevant player events, combat
  feedback, positional sounds, and the countdown until the gates open
  available to the replay.
- **Your own Strix** — records how much stealth your Strix has left, which
  the game otherwise sends only to other players.
- **Live combat feedback** — always keeps damage and healing numbers usable on
  the live HUD while a recording is running.

## Recreating the match for the spectator

- **Player roster** — rebuilds a stable two-team player list, including
  champion, team, health, alive/dead state, and the player currently being
  watched. This keeps the spectator picker from jumping around as people die,
  respawn, or reconnect.
- **Scoreboard players and cards** — restores scoreboard rows that the demo
  misses and resolves each player's already-loaded card/loadout presentation.
- **Ammo** — reads the recorded equipped-weapon ammo and places it back in the
  centre HUD. It also follows shots and reloads between normal player-state
  updates, so the number does not look frozen.
- **Skills, cooldowns, and champion art** — rebuilds the viewed champion's
  ability display and cooldowns from recorded player events, including the
  matching ability art.
- **Health bars, names, and team colours** — restores sensible overhead
  health bars and team colours in free camera, where the base game otherwise
  treats everyone as friendly.
- **Healing and objective progress** — presents recorded incoming healing and
  repairs the capture-progress display when the spectator does not have the
  usual local-player data.
- **Objective alerts** — shows the "captured the point" banner with the
  capturing team's name, and the countdown until the gates open in recordings
  made with this version or later. The game sends both to each player
  directly, so a recording does not otherwise contain them.
- **Strix's stealth meter** — follows the stealth Strix has left instead of
  staying at one value.
- **Ability timer bars** — shows the timer bars of other players' abilities,
  such as Bomb King's King Bomb, Ying's Illusory Rift, Grover's Whirlwind,
  Imani's Frostfire Glide, Makoa's Ancient Rage and Koga's Agility. The
  replay knows when each ability was used and how long it runs, so the bar
  is rebuilt from that. Some abilities with their own kind of timer, such as
  Viktor's grenade cook, still show no bar.
- **Mounts and first-person weapons** — asks the game to recreate missing
  mounts and first-person weapon presentation after loading or jumping around
  the replay.
- **Projectiles** — simulates projectiles from the recorded server events,
  with their real speed, arc and range, and applies the server's explosions,
  detonations and returns: Drogoz's spit floats and can be shot, Tiberius's
  blade flies back. Recordings made before this version contain the projectiles
  themselves; for those, Replay finishes projectiles that have already impacted
  or exploded, preventing stuck grenades and effects after playback or a seek,
  and removes shots caught by Atlas's time wall.
- **Shields** — reconnects each deployed shield with the record the HUD uses
  to place damage numbers on it, so hits on shields show their numbers again,
  in older recordings too. It also removes destroyed shields from the game's
  list of projectile blockers, which otherwise floods the game log with
  warnings.
- **Audio** — directs recorded sounds through the live replay spectator so
  they have a valid listener and position, and plays each one on the
  champion or object that made it (older recordings find it by position).
- **Assets** — keeps the champion, weapon, mount, projectile, and audio assets
  that the replay needs ready while the demo world loads. The game would also
  load the champions of the last match played for every replay; Replay drops
  that lineup so a replay of an older match does not run out of sound memory.
  Replay also gives the game's sound engine four times its usual memory.
- **Recorder-only packages** — a recording lists every package the recorder
  had loaded, including ones that only a mod on the recorder's machine adds.
  Replay gives such a package an empty stand-in so the match still loads for
  a spectator who does not have that mod. Loading art that a mod changed on
  the recorder's or the spectator's side is matched to the spectator's own.

## Making it practical to watch

- **Spectator setup** — waits for the replay world and spectator to be ready
  before enabling controls, rather than exposing a half-loaded replay.
- **Camera and HUD controls** — provides the player picker, spectator
  reference keys, free camera support, HUD visibility, and optional nametag
  hiding. Paladins can overwrite the spectator keys, such as Q, E and Shift
  for flying, with the viewer's gameplay keybinds; Replay blocks that so the
  spectator controls keep working.
- **Seeking and transport** — jumps to any moment on the timeline, plus pause
  and speed controls. A jump back restores the game's nearest replay
  checkpoint; a jump ahead applies the recording up to that moment in one go,
  without its sounds and effects. After a jump, Replay refreshes the
  reconstructed presentation so it matches the new moment.
- **Replay library** — lists recordings, shows their duration, and supports
  favourites, rename, archive, and playback from the overlay.
- **Clips** — while watching a saved replay, mark where a clip starts and
  where it ends, and it is saved as its own replay file. A clip opens directly
  at its first moment with every player, score and HUD element as they were
  then; Replay rebuilds that moment from the recording without replaying the
  sounds and effects that led up to it.

Together, those repairs turn the client's partial demo into a dependable
spectator experience: players, HUD information, sounds, effects, and replay
navigation all agree on the same point in the match.

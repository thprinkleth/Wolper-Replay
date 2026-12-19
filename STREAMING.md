# Replay streaming

Live sharing of a recording through a relay, watched by other Wolper clients
with the game's own stream consumer. Protocol 5: anonymous public watching,
optional per-stream passwords, publisher keys for uploading, and a stream delay
chosen by the publisher.

## Parts

| Part | Where | Role |
| --- | --- | --- |
| Streamable recording | `Streaming/RecordingStream.*` | Creates the DEMOREC archive with read sharing and flushes it every 100 ms on the game thread. |
| Publisher | `Streaming/ReplayPublisher.*`, `ReplayStreamEncoder.h` | Worker that reads the growing file, validates records, cuts chunks of 0.5 to 4 seconds and uploads them with retries. |
| Relay | [paladins-replay-relay](https://github.com/thprinkleth/paladins-replay-relay) | Separate Node service holding at most 16 streams in memory. Anyone can host one. |
| Relay client | `Streaming/ReplayRelay.*`, `ReplayConnection.*` | WinHTTP requests with TLS, no redirects, bounded bodies; DPAPI-sealed publisher key. |
| Catalog | `Streaming/ReplayStreamCatalog.*` | Fetches the match list and unlocks protected streams on a thread-pool callback. |
| Viewer | `Streaming/StreamPlayback.*`, `ReplayStreamValidation.h` | Points one native stream driver at the relay and validates every chunk envelope before the engine sees it. |

The client has no built-in server. **Live** asks for the server to watch, warns
that only trusted servers should be used, and needs no key.
**Publisher setup** under **Live streaming** separately asks for the publishing
server, then the publisher key, and checks both with that server before
connecting. A bare host or IP becomes `https://<host>/replay-relay`; an address
with a scheme is used as typed. Once connected, the **Stream** button beside **Record** then records and uploads
with an optional password and a delay of 3 to 60 seconds (default 5, the last
choice is remembered). **Record** and automatic recordings stay local.

## Call chain

```
Game thread
  ReplayRuntime  PlayStream request
    -> ReplayStreamCatalog::FindReady           catalog and key snapshot
    -> StreamPlayback::Prepare                   hooks, validator, relay config, cache path
    -> StreamPlayback::Arm
    -> "DEMOPLAY stream<ID>"                     native stream driver created
         -> HookedInit                           associates only this driver, sets the placeholder endpoint
    -> StreamPlayback::FinishDispatch            duplicates the worker handle

Engine downloader thread, per start, header and data file
  native fetch -> HookedFetch
    -> ReplayStreamValidation::ParseRoute
    -> ReplayRelay::Request                      GET /<id>/… ?wait=1
    -> Validator::Accept                         envelopes only; payload bytes stay opaque
    -> engine array copy                         resumes the native consumer

Game thread
  native demo reader -> packet and bunch decoding -> actors, properties, RPCs
```

The `Validator` checks headers, chunk order, timing and record framing. It does
not decode channel payloads, so streams are only as trustworthy as their
publisher and relay. The relay enforces publisher keys, per-stream upload
secrets, quotas and rate limits; see the security review.

## Wire format

All scalars little endian, routes relative to the relay's stream root.

| Route | Content |
| --- | --- |
| `/<id>/_start.bin` | `int32 tickRate`, `int32 chunkFrames`, `int32 delayFrames` (30, chunk seconds × 30, delay seconds × 30) |
| `/<id>/<n>.hdr.bin` | `float32 startSeconds`, `float32 endSeconds`, `int32 startFrame`, `int32 endFrame`, `int32 lastChunk` |
| `/<id>/<n>.data.bin` | Raw demo bytes; chunk zero starts with the demo header, frame count normalized to `-1` |

A demo begins with four `int32`: engine version, changelist, frame count
(`-1` while growing) and metadata length, followed by the metadata. Records
are `{float delta, int32 frame, uint32 length, payload}`; a frame can hold
many records and a zero-length payload is a valid frame marker. The encoder
splits only after observing the next frame, so a partial packet never leaves
the recorder, and publishes the final flag only after the finalized header.

## Stream delay

The publisher picks the total delay, 3 to 60 whole seconds, and sends it as
`delayFrames` (90 to 1800) when it creates the stream. The delay also sets the
chunk length: 0.5 s below 10 s of delay, then 0.5 s more per 5 s, up to 4 s
(`ReplayStreamValidation::ChunkHalfSeconds`, `chunkHalfSeconds` in the relay).
`chunkFrames` is that length at 30 ticks (15 to 120); the relay rejects any
other pair.

A viewer near the live edge already trails the match by about 2 s plus the two
chunks it buffers, 3 s with half-second chunks. The relay holds each chunk for
the rest: `delay - 2 - 2 × chunk seconds` after its upload (0 s at a 3 s delay,
50 s at 60 s). Only then is it downloadable and does it count toward the two
chunks that make a stream ready. The catalog reports `delaySeconds`.

In the game, `delayFrames` belongs to the native stream producer
(`UDemoRecDriver::DelayStreamProducerThread`), which holds chunks back until the
recording is that many frames ahead. Its own internet mode used 15 s chunks and
held them for 180 s minus two chunks. Wolper replaces that producer, so the
relay does the holding, and the native viewer only stores and logs the delay.
It does use `chunkFrames`: playback pauses within 3 frames of the downloaded
data and resumes once `2 × chunkFrames` frames are buffered. Recordings run at
about 26 frames per second, so that is about 1.2 s with half-second chunks and
9 s with 4 s chunks. Longer chunks also mean fewer requests: a 19-minute match
is 2163 uploads at a 3 s delay and 283 at 60 s.

## Lifecycle notes

- Playback starts at frame zero. Map loading, late joining and buffering put a
  viewer behind the recorder; there is no catch-up.
- Streams keep their native checkpoint settings and cannot seek.
- One integrated viewer per Windows logon session. The native cleanup that
  deletes every `stream*.demo` is suppressed for the managed driver; the
  session's own cache is deleted once native playback and the worker ended.
- A rejected publisher key stops the recording as well, since it was started
  for the stream.
- Stream passwords and read tokens live in memory only.

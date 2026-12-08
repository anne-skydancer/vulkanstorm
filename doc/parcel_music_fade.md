# Parcel music fade contract

Parcel music is played by SoLoud (`LLStreamingAudio_SoLoud`, see `doc/soloud_audio.md`). VLC no longer
plays music; it plays media on a prim only. The earlier VLC PCM audio protocol (`media_audio`) and its
engine and plugin bridge were removed. This page keeps the one part of it that still binds the viewer:
how a stream fade is started and judged complete.

## Fade interface

`LLStreamingAudioInterface` (`indra/llaudio/llstreamingaudio.h`) offers an optional backend fade:
`hasAudioFade()`, `beginAudioFade(target, duration)`, `isAudioFadeComplete()`,
`getAudioFadeResult()` and `setAudioHardMute()`. A backend without it keeps the defaults and the
viewer falls back to its frame-timer fade (`LLViewerAudio::getFadeVolume`).

`getAudioFadeResult()` returns one of:

- `Pending`: the fade has not finished;
- `Complete`: the fade reached its target;
- `Failed`: the backend failed; terminal for the current stream;
- `Cancelled`: the stream was stopped or replaced; not proof of a finished fade.

## Viewer behaviour

- `LLViewerAudio::onIdleUpdate` handles `Failed` and `Cancelled` before its normal fade state machine:
  it logs the hard-stop outcome, clears the pending URL, leaves the fade state, hard-stops the stream and
  unregisters the idle listener. It does not report a successful fade and does not start the queued
  replacement; a new explicit start is required. This keeps a failed stream from holding the viewer
  and from replaying an old or replacement URL as an implicit recovery.
- `getFadeVolume` returns 1 while the backend fade runs (the fade is inside the stream voice) and
  keeps that path on `Failed` or `Cancelled` until the recovery above runs; it does not switch to the
  frame timer.
- User-requested hard stop and "fades disabled" stay immediate.
- Buffering, paused and drained states are never treated as audible silence.

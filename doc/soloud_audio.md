# SoLoud audio backend

SoLoud is the default viewer sound-effects, UI-sound and wind backend.
FMOD Studio (`--fmodstudio`) and OpenAL (`--openal`) remain optional build
selections. `--soloud` restores the default. These configure-script options
explicitly reset all three backend flags and the deprecated FMOD/OpenAL aliases,
including on reconfiguration. The last named backend option wins.

For direct CMake configuration, the default is SoLoud unless an optional backend
is enabled. When switching an existing cache, explicitly disable the previous
backend. A SoLoud/optional-backend conflict fails configuration, rather than
silently choosing a backend. `INSTALL_PROPRIETARY` does not imply FMOD.

## Dependency

The viewer uses an autobuild package, not vendored SoLoud source or `SOLOUD_ROOT`.
The standalone repository is https://github.com/anne-skydancer/3p-soloud.
Its revision 2 is based on SoLoud source
`e82fd32c1f62183922f08c14c814a02b58db1873`, with bounded 1024-frame miniaudio
mixing and device-selection/native-format-negotiation patches.

- Repository revision: `ee0970a9c85e870fb62865972e2297bf602a7766`.
- Package version: `202002.e82fd32c1f.vulkanstorm2`, build ID `2`.
- Release: `v202002-e82fd32c1f-2`.
- SHA256: `605017ece00f03e7f45f6cb13888559e053c58d515a1f8990284dc3617b532e7`.

Only a Windows x64 package is currently published. Other platforms and Windows
32-bit fail explicitly when SoLoud is selected; select an optional backend until
matching packages exist. Their builds are not validated by the Windows tests.
SoLoud is linked statically. The Windows manifest stages package-owned notices
as `licenses/soloud.txt` and `licenses/soloud-miniaudio.txt`.

## Behavior

Parcel music is played by SoLoud (`LLStreamingAudio_SoLoud`, `llmusic*.{h,cpp}`); the VLC media plugin
is for media-on-a-prim (object media and video) only. The setting `UseMediaPluginsForStreamingAudio`, the
VLC PCM music bridge and the VLC speaker-fill module were removed. Voice chat keeps its own device routing,
separate from the sound-effects output selector.

Music pipeline: a curl worker (https with normal certificate checks, `ICY 200 OK` accepted, LLProxy) feeds an ICY
metadata demultiplexer, a decoder (libvorbisfile with chained Ogg, or dr_mp3) and a resampler to the device rate
into a lock-free ring that a SoLoud voice reads on the device thread. AAC, Opus and HLS are not played (one log
line). `.pls` and `.m3u` playlists are followed. Titles go to the same places as before. The viewer makes no
per-frame SoLoud call for music: the fade envelope runs sample by sample inside the voice.
The stream voice is exempt from the progress-screen mute, so music plays through teleports; the user mute applies.

Device UUIDs use endpoint identities, not display names. WASAPI endpoint IDs
survive duplicate names and renaming; legacy WinMM numeric IDs are only stable
while Windows retains their enumeration. Device lists are refreshed periodically.
Saved device IDs from another audio backend may require selecting the endpoint
again; the migration does not rewrite user settings.
Device changes are serialized with voice device access. A mutex timeout is
retried; an unavailable requested endpoint is reported without changing output.
If reopening fails, the previous device is explicitly restored or the engine
remains unavailable. No other audio engine is selected as a fallback.
Restart stops callbacks, invalidates channel handles, detaches retained WAV source
IDs and destroys the old mixer before creating a replacement. This avoids the
pinned library's repeated-init mixer-table leak without changing the package.
Independent media-stream updates continue even when effects output is unavailable.

Wind target values cross to the callback atomically; scratch storage is bounded
and preallocated. Native output rates are negotiated by the package.

Speaker layout: `FSMusicSpatialSound` (-1 Automatic, the default; 0 Stereo, 21 2.1, 40 Quad,
41 4.1, 51 5.1, 71 7.1) is the channel count SoLoud is asked for (0, 2, 3, 4, 5, 6, 8). The
package (revision 7) picks the largest layout not larger than the request that the device has,
routes SoLoud's channels to the device's speakers by position and keeps positioned sounds off the
subwoofer; the viewer only passes the count and logs what the package opened (`Speaker layout:`).
A change restarts the backend under the device mutex exactly like a device change, with restore
on failure; the music voice is dropped first and recreated on the same stream afterwards.
SoLoud's global volume stays 1: the master gain and the mutes are applied per voice
(`getVoiceMasterGain`), so a voice can be exempt from the progress-screen mute while still obeying
the user mute (`setProgressMuteExemptVoice`; the parcel music stream uses it). The exempt voice gets only
the user-mute factor (0 or 1) from the engine: the viewer already passes master x music x fade to the
stream, so the master gain is applied once.
Listener/source velocities, Doppler settings and changing rolloff are forwarded.
The archived short PCM endpoint ramps and stop fades are retained; audible
quality, especially moving-source Doppler, still requires physical acceptance.

## Validation

On Windows/Cygwin, run `bash scripts/validate_soloud.sh` from this worktree.
The runner sources the canonical RelWithDebInfo build variables below
`LOCALAPPDATA/VulkanStorm/fs-build-variables` (override with
`FS_BUILD_VARIABLES_DIR`), configures the default without `--openal`, builds/runs
`INTEGRATION_TEST_llsoloud_adapter` (the build runs it), builds `llvk_ui_shaders`, then `vulkanstorm-bin`.
It never launches the viewer or builds an installer.

The configure-only matrix exercises the real backend CMake modules with package
installation stubbed: defaults, proprietary mode, explicit/legacy optional flags,
cache transitions, conflicting flags and unsupported platform/architecture errors.
This is selection evidence, not an FMOD/OpenAL link or runtime test.
Autobuild presets no longer inject FMOD/OpenAL selections; direct-CMake presets
reset to SoLoud. Override both `USE_SOLOUD=OFF` and the optional backend flag when
using a direct-CMake preset to select another engine.
The headless adapter test (`INTEGRATION_TEST_llsoloud_adapter`, built with `LL_TESTS`) opens only SoLoud's
null backend, at 1-6 and 8 channels.
Prior dependency callback bounds tests, including 32769 frames, remain applicable:
the published package and callback were not modified by this migration.

Physical acceptance remains required for output selection, duplicate device names,
unplug/replug and voice contention, stereo/surround directionality, motion/Doppler,
mute/category gains, wind, queued/synchronized looping, and the parcel music (starts, fades, titles,
a device change while it plays).
No physical audio device or viewer is launched by these checks.

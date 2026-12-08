# Blur High-FPS Audio & Menu Fix (`dinput8.dll`)

A lightweight 32-bit `dinput8.dll` proxy that fixes high-framerate (>60 FPS) bugs in *Blur* (2010 PC, Patch 1.2) without modifying `Blur.exe`: the warbling engine/SFX audio, AI car sounds clipping on and off in crowded packs, menus that skip several entries per key press, and the side effects of the PCGamingWiki hex edit (tiny Shock domes and more).

Tested in-game on a Patch 1.2 `Blur.exe` with the PCGamingWiki 120 FPS hex edit. See [Tested On](#tested-on) for details and how to check your own copy.

> Built with AI assistance (Claude and DeepSeek), tested by a human in-game. See [AI Disclosure](#ai-disclosure).

---

## What Caused the Audio Bug

In *Blur* Patch 1.2, the main loop (`0x00422610`) steps physics at a fixed tick rate (`60 Hz` stock, or `120 Hz` with the PCGamingWiki hex edit) without capping render frames. Whenever render FPS exceeds the physics tick rate — or even with slight frame-time jitter near the cap — many render frames run with `numTicks == 0`:

1. `CameraManager::Update` (`0x004096C0`) receives `dt = 0.0f` and overwrites `camera->dt` (`[ecx+0x9C]`) with `0.0f`.
2. Every audio subsystem queries `Camera::GetVelocity` (`0x005894B0`) for `ListenerVelocity`. When `camera->dt <= 1e-5f`, it returns `(0, 0, 0)` even while the car is moving at 50–70 m/s.
3. `DopplerShift` (`0x00573580`) therefore sees `ListenerVelocity` flip-flopping between car speed and `0 m/s` at 80–100+ Hz, rapidly frequency-modulating engine and SFX pitch (~±3 semitones) into a robotic warble while non-positional music stays mostly intact.

### What Caused the Clipping Car Sounds

The game switches an AI car's audio off when it gets far enough away and back on when it comes close. To stop that from flickering at the boundary, it waits `Audio.MessageHandler.Vehicles.DistanceScalingSuspendDelay` before switching, and that delay is counted in **rendered frames** (default `30`). At 60 FPS that's half a second; at 280 FPS it's ~107 ms. In a bunched-up pack, cars right at the cut-off distance flip in and out constantly (telemetry: 23-37 suspends per second during a race), which sounds like effects around you clipping on and off.

### What the Hex Edit Breaks

The PCGamingWiki 120 FPS hex edit changes one shared `60.0` constant in `Blur.exe`. The game also uses that same constant as the default value of several unrelated settings, so the edit silently doubles them: `Perks.Shock.SizeDenominator` (Shock domes come out half size, the "reduced Shock range" PCGamingWiki mentions), `Perks.Shunt.ConeAngle` (Shunt homing cone 60° -> 120°), both drafting kick-in speeds, a lens-flare fade distance, dirt build-up time and two camera FOV settings. Reading the running game confirmed none of them are overridden by the game's data.

### What Caused the Menu Bug

Menu auto-repeat goes through one shared check, `Input::IsRepeat` (`0x008434C0`). Each button has a hold counter that increases by one **every rendered frame**, and menus ask for "move once, again after 20 frames, then every 3 frames" (arrow keys / D-pad; other menus use similar frame counts). At 60 FPS that means a 333 ms pause and 20 moves per second. At 280 FPS it becomes 71 ms and ~93 moves per second, so a normal ~100 ms tap already registers as a press plus one or two repeats.

See [docs/analysis.md](docs/analysis.md) for the full reverse-engineering breakdown and runtime telemetry results.

---

## What the Fix Does

- **`FixCameraVelocity=1` (primary fix):** Hooks `Camera::GetVelocity` (`0x005894B0`) with a thread-safe per-camera velocity cache. On 0-tick frames (`camera->dt <= 1e-5f`), it returns the last valid velocity for up to `150 ms`, eliminating Doppler pitch oscillation while still decaying cleanly to zero when paused.
- **`FixTimerResolution=1` & `AudioSleepMs=1`:** Requests `1 ms` Windows timer resolution (`timeBeginPeriod(1)`) and lowers `Audio.PC.Engine.AudioSleep` from `5` to `1` so the DirectSound output thread keeps up cleanly at 48 kHz (`375` blocks/sec) without 15.6 ms `Sleep` stalls or buffer underruns.
- **`FixAudioClockFloat=1`:** Restores the `1/60` constant read by the audio clock/tempo node (`0x00570860`), which the PCGamingWiki 120 FPS hex edit accidentally overwrites in the shared `.rdata` float pool.
- **`FixScratchBuffer=0` (optional, off by default):** Can expand `AudioGraph::Process`'s hardcoded 7-thread DSP scratch pool (`0x00563215`) to 64 slots. Telemetry showed Blur never uses more than 7 worker slots, so it's normally not needed.
- **`FixMenuRepeat=1`:** Hooks `Input::IsRepeat` (`0x008434C0`) and evaluates the game's delay/period against real time since the press (converted to a virtual `60 Hz` count, adjustable with `MenuRepeatHz`) instead of rendered frames. The first press still registers on the exact frame; repeats land where they would at 60 FPS.
- **`FixVehicleSuspendDelay=1`:** Measures the frame rate (smoothed) once per audio frame and scales the suspend delay so it stays at the intended ~0.5 s (e.g. ~140 frames at 280 FPS). It is never set below the game's own `30`. With it, suspends dropped from 23-37/s to 0-1/s in the same kind of race.
- **`FixHexEditCollateral=1`:** Detects the hex-edited value of the shared constant and puts those settings back to their stock `60`. Only values that still equal the edited constant are touched, so it does nothing on an unedited exe and respects anything you changed on purpose. It also fixes a few spots in the game code that used the same number for something else: most noticeably the Shunt, which flew at 120+ instead of its normal 60-110 (incoming Shunts were much harder to dodge), plus the AI's top-speed estimate, a fallback speed, an RPM conversion, a 30-90 degree ramp and the days/hours/minutes time display. The tick rate itself (your higher simulation rate) is not affected.
- **`FixMotionBlur=1`:** Motion blur compares the current camera view with the previous frame's. At 60 FPS that is 1/60 s of movement; at 280 FPS it's a sliver (and on frames where the simulation doesn't advance, nothing), so the blur mostly vanished. The fix keeps a short history of camera positions and always compares against where the camera was 1/60 s ago, so blur strength matches 60 FPS at any frame rate, with or without the hex edit. Camera velocity for audio still uses the game's own data. `0` gives the game's own (mostly blur-free) look at high FPS.
- **`FixDynObjCullDistance=1`:** Sounds of physical objects (impacts, debris, power-up hits) are meant to be cut off beyond `350 m`, but one check compares a squared distance against the unsquared limit, so they were cut at about `19 m`. The fix points that check at the squared value, so it follows `Audio.MessageHandler.DynamicObjects.CullDistance` as intended.
- **`DynObjPoolSlots=32`:** The game tracks at most `8` of those object sounds at once and cuts the oldest when a ninth starts. In a race telemetry showed `39%` of new object sounds cutting off one that was still playing. The fix gives the pool `32` slots (configurable, `8` = game's own), which brought that down to about `2%`.
- **`MaxAudiblePerks=-1` (optional):** The game lets at most `4` power-up sounds play at once. Set this to `1`..`16` to change that cap; `-1` keeps the game's value.
- **Zero-overhead release mode:** `LogTelemetry=0` by default — no log file is created and telemetry-only hooks/checks are skipped unless you explicitly turn logging on.

---

## Installation

1. Download `dinput8.dll` from the [Releases](../../releases) page (or build it yourself, see below) and copy it into your *Blur* game folder, next to `Blur.exe`.
2. Launch *Blur*. On first launch, `blur_audiofix.ini` is created automatically in the same folder with recommended defaults.
3. In *Blur*'s in-game Audio settings, set **Audio Quality** to **High** (`48 kHz`) for clean, hiss-free audio (the **Low** `24 kHz` preset has audible Nyquist aliasing/hiss even when the high-FPS bug is fixed).

### Uninstall
Delete `dinput8.dll`, `blur_audiofix.ini`, and (if you enabled diagnostics) `blur_audiofix.log` from the *Blur* folder. `Blur.exe` is never touched.

---

## Configuration (`blur_audiofix.ini`)

All options live under `[AudioFix]` and take effect on the next game launch (`1` = enabled, `0` = disabled):

| Option | Default | Description |
|---|---:|---|
| `Enabled` | `1` | Master switch. `0` disables all hooks and acts as a plain pass-through `dinput8.dll` proxy. |
| `LogTelemetry` | `0` | When `1`, installs diagnostic hooks and writes live audio/camera/Doppler metrics every 2 seconds to `blur_audiofix.log`. |
| `FixCameraVelocity` | `1` | Preserves the last valid camera velocity across 0-tick high-FPS frames (`150 ms` freshness window). |
| `FixMenuRepeat` | `1` | Makes menu auto-repeat time-based so tapping/holding arrows or the D-pad behaves like at 60 FPS. |
| `MenuRepeatHz` | `60` | Reference rate for menu repeat timing (`20`..`240`). Lower = slower repeats. |
| `FixVehicleSuspendDelay` | `1` | Keeps the AI-car audio suspend/resume debounce at ~0.5 s at any frame rate instead of 30 rendered frames. |
| `FixHexEditCollateral` | `1` | Restores settings the PCGamingWiki hex edit doubles by accident (Shock size, Shunt speed and cone, drafting speeds, flare fade, dirt build-up, camera FOV settings, AI top-speed estimate and a few unit conversions). No effect on an unedited exe. |
| `FixMotionBlur` | `1` | Keeps camera motion blur at its 60 FPS strength at any frame rate. `0` = game's own behaviour. |
| `FixDynObjCullDistance` | `1` | Cuts physical-object sounds at the intended `350 m` instead of ~`19 m` (game bug). |
| `DynObjPoolSlots` | `32` | How many physical-object sounds (impacts, debris, power-up hits) can play at once (`8`..`128`, game: `8`). |
| `MaxAudiblePerks` | `-1` | Maximum power-up sounds audible at once (`1`..`16`, game default `4`). `-1` leaves the game's value untouched. |
| `FixTimerResolution` | `1` | Calls `timeBeginPeriod(1)` while the game runs to prevent 15.6 ms `Sleep` stalls on the DirectSound thread. |
| `AudioSleepMs` | `1` | Value written to `Audio.PC.Engine.AudioSleep` (game default is `5`; range `-1`..`10`, `-1` leaves the game's value untouched). |
| `FixAudioClockFloat` | `1` | Restores `1/60` for the audio clock node at `0x00570860` (fixes hex-edit collateral). |
| `FixScratchBuffer` | `0` | Optional safety net: replaces the 7-slot DSP scratch buffer lookup at `0x00563215` with a 64-slot pool. Normally not needed. |

---

## Building from Source

Requires **Visual Studio 2019 or 2022** (Community/Professional/Enterprise or Build Tools) with the **Desktop development with C++** workload. `build.bat` finds it automatically via `vswhere.exe`; run it from a plain Command Prompt or an x86 Developer Command Prompt (an x64 prompt is rejected).

From a Command Prompt in the repository folder:
```bat
build.bat
```

This produces:
- `build\dinput8.dll` — 32-bit x86 release proxy DLL (statically linked `/MT`, zero external runtime DLL dependencies beyond Windows system DLLs).
- `build\verify_sigs.exe` — offline byte-signature verifier.

To verify all 35 hook/patch signatures against your `Blur.exe`:
```bat
build\verify_sigs.exe "C:\path\to\Blur\Blur.exe"
```

---

## Tested On

*Blur* is no longer sold anywhere, physically or digitally, so there is no official version left to test against, and copies in circulation differ. This fix was developed and tested on:

- **Game version:** Patch 1.2, `Blur.exe` = `28,898,304` bytes (32-bit).
- **Variant:** the PCGamingWiki 120 FPS hex edit applied. The hex edit only changes float constants, not the code this fix hooks, so an unedited exe passes the same signature checks; it has not been play-tested unedited, though.
- **Other hex-edit values:** PCGamingWiki also lists 144, 240 and 360 FPS values. Nothing in this fix is tied to 120: the hex-edit side-effect restore reads whatever tick rate you entered (30-1000), and the other fixes work from real time, not the tick rate. Only 120 has been play-tested, though. Skip PCGamingWiki's optional step 5 ("replace all instances of `00 00 70 42`"): there is only one real `60.0` value (the one step 4 changes), and the other two matches are unrelated bytes inside the game's copy-protection section.
- **Settings:** Audio Quality **High** (48 kHz), roughly 170-280 FPS, Windows 11, both native Direct3D 9 and [DXVK](https://github.com/doitsujin/dxvk) v3.2.

Other builds may behave differently. Before patching, the DLL checks every spot it hooks against the expected bytes; if your exe differs, it **skips** the affected fix instead of patching, so the game still runs, just without that part of the fix. To see what applied on your copy, set `LogTelemetry=1`, start the game once, and look for `[sig] MISMATCH` lines in `blur_audiofix.log` (all `[sig] OK` = everything matched). If you build from source, `build\verify_sigs.exe` does the same check offline. Reports from other versions are welcome in the Issues tab.

### Notes
- The proxy only patches the game's audio/camera code in `.text`; it never touches the copy-protection section.
- It does not chain-load another `dinput8.dll`, so it can't be combined with other mods that also ship as `dinput8.dll`. Works alongside DXVK: DXVK replaces `d3d9.dll`, a different file, and the two were tested together (DXVK v3.2, ~280 FPS in races, clean audio).
- Prebuilt DLLs are published on the GitHub Releases page; the repository itself contains source only.

---

## Known Issues

- Rotating the showroom camera by hand with the right stick is too fast at high FPS (auto-spin is fine). Investigated but not fixed; see [docs/analysis.md](docs/analysis.md) section 10.
- Thumbstick-driven menu scrolling uses a separate input path and was not changed. Report it in Issues if stick navigation still feels too fast at high FPS.

---

## Credits
- **Ad1FPS**: project owner. Found the problems, set the direction, did all the in-game testing and decided what ships.
- **Claude (Anthropic), via Claude Code**: reverse engineering of `Blur.exe`, analysis, fix design, code review, builds and verification, documentation.
- **DeepSeek**: wrote the C++ code from Claude's task specifications.

## AI Disclosure
This project was built with heavy use of AI, openly. The reverse engineering, the analysis in [docs/analysis.md](docs/analysis.md), the code and most of this README were produced by AI models (listed above), working under the direction of a human who tested every change in the actual game before it was released. Each fix was checked with the game's own telemetry and hands-on play, not just by reading the code. Review the source yourself if you want to; it's all here, and every code location the DLL patches is listed in `src/signatures.h` and checked against the expected bytes before patching.

## License
MIT, see [LICENSE](LICENSE).

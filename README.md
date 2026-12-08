# Blur High-FPS Audio Fix (`dinput8.dll`)

A lightweight 32-bit `dinput8.dll` proxy that fixes the *Blur* (2010 PC, Patch 1.2) high-framerate (>60 FPS) engine/SFX audio distortion bug without modifying `Blur.exe`.

Tested on a Patch 1.2 `Blur.exe`, both unmodified and with the PCGamingWiki 120 FPS hex edit. See [Tested On](#tested-on) for details and how to check your own copy.

---

## What Caused the Bug

In *Blur* Patch 1.2, the main loop (`0x00422610`) steps physics at a fixed tick rate (`60 Hz` stock, or `120 Hz` with the PCGamingWiki hex edit) without capping render frames. Whenever render FPS exceeds the physics tick rate — or even with slight frame-time jitter near the cap — many render frames run with `numTicks == 0`:

1. `CameraManager::Update` (`0x004096C0`) receives `dt = 0.0f` and overwrites `camera->dt` (`[ecx+0x9C]`) with `0.0f`.
2. Every audio subsystem queries `Camera::GetVelocity` (`0x005894B0`) for `ListenerVelocity`. When `camera->dt <= 1e-5f`, it returns `(0, 0, 0)` even while the car is moving at 50–70 m/s.
3. `DopplerShift` (`0x00573580`) therefore sees `ListenerVelocity` flip-flopping between car speed and `0 m/s` at 80–100+ Hz, rapidly frequency-modulating engine and SFX pitch (~±3 semitones) into a robotic warble while non-positional music stays mostly intact.

See [docs/analysis.md](docs/analysis.md) for the full reverse-engineering breakdown and runtime telemetry results.

---

## What the Fix Does

- **`FixCameraVelocity=1` (primary fix):** Hooks `Camera::GetVelocity` (`0x005894B0`) with a thread-safe per-camera velocity cache. On 0-tick frames (`camera->dt <= 1e-5f`), it returns the last valid velocity for up to `150 ms`, eliminating Doppler pitch oscillation while still decaying cleanly to zero when paused.
- **`FixTimerResolution=1` & `AudioSleepMs=1`:** Requests `1 ms` Windows timer resolution (`timeBeginPeriod(1)`) and lowers `Audio.PC.Engine.AudioSleep` from `5` to `1` so the DirectSound output thread keeps up cleanly at 48 kHz (`375` blocks/sec) without 15.6 ms `Sleep` stalls or buffer underruns.
- **`FixAudioClockFloat=1`:** Restores the `1/60` constant read by the audio clock/tempo node (`0x00570860`), which the PCGamingWiki 120 FPS hex edit accidentally overwrites in the shared `.rdata` float pool.
- **`FixScratchBuffer=0` (optional, off by default):** Can expand `AudioGraph::Process`'s hardcoded 7-thread DSP scratch pool (`0x00563215`) to 64 slots. Telemetry showed Blur never uses more than 7 worker slots, so it's normally not needed.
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

To verify all 17 hook/patch signatures against your `Blur.exe`:
```bat
build\verify_sigs.exe "C:\path\to\Blur\Blur.exe"
```

---

## Tested On

*Blur* is no longer sold anywhere, physically or digitally, so there is no official version left to test against, and copies in circulation differ. This fix was developed and tested on:

- **Game version:** Patch 1.2, `Blur.exe` = `28,898,304` bytes (32-bit).
- **Variants:** the same exe unmodified (60 Hz) and with the PCGamingWiki 120 FPS hex edit.
- **Settings:** Audio Quality **High** (48 kHz), roughly 170-280 FPS, Windows 11, both native Direct3D 9 and [DXVK](https://github.com/doitsujin/dxvk) v3.2.

Other builds may behave differently. To check your copy, run the bundled signature checker (included in the release zip, or build it yourself):

```bat
verify_sigs.exe "C:\path\to\Blur\Blur.exe"
```

`RESULT: PASS` (17/17) means your exe has exactly the code this fix expects. If some signatures fail, the DLL detects the mismatch at runtime and **skips** the affected fix instead of patching, so the game still runs, just without that part of the fix. Reports from other versions are welcome in the Issues tab.

### Notes
- The proxy only patches the game's audio/camera code in `.text`; it never touches the copy-protection section.
- It does not chain-load another `dinput8.dll`, so it can't be combined with other mods that also ship as `dinput8.dll`. Works alongside DXVK: DXVK replaces `d3d9.dll`, a different file, and the two were tested together (DXVK v3.2, ~280 FPS in races, clean audio).
- Prebuilt DLLs are published on the GitHub Releases page; the repository itself contains source only.

---

## Known Issues

- **Menu navigation is too sensitive at high frame rates (not fixed yet).** Blur's menu input repeat also seems to be tied to the frame rate, so at very high FPS a single press or stick nudge can skip several menu entries. This is a separate bug from the audio one and is not addressed by this release. Lowering or capping the frame rate makes menus easier to use until it's fixed.

---

## Credits
Created by **Ad1FPS**.

## License
MIT, see [LICENSE](LICENSE).

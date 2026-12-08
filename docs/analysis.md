# Blur (2010 PC, Patch 1.2) Audio Engine & High-FPS Bug Analysis

## 1. Binary & Hex-Edit Verification
- **Executable:** `Blur.exe` (32-bit x86 PE, `ImageBase = 0x00400000`, unpacked `.text` `0x00401000..0x00E52873`, `.rdata` `0x00E53000..0x00F6B0D4`, `.data` `0x00F6C000..0x01258CF0`).
- **Hex edit confirmed (120 FPS):**
  - `1/60` (`89 88 88 3C`) -> `1/120` (`89 88 08 3C`) at file offsets `0x00A64E2C` (`VA 0x00E65A2C`, 26 `.text` xrefs), `0x00A67080` (`VA 0x00E67C80`, 2 xrefs), `0x00CD9370` (`VA 0x010D9F70`, 1 xref).
  - `60.0` (`00 00 70 42`) -> `120.0` (`00 00 F0 42`) at `0x00A63CB8` (`VA 0x00E648B8`, 49 `.text` xrefs), plus two unreferenced occurrences in `.8thSin` (`0x01A5BD57`, `0x01A8148F`).
- **Collateral `.rdata` float-pool damage:**
  - `0x00570860` (`mulss xmm0, dword ptr [0x00E65A2C]`): Audio clock/tempo node divides BPM by 60 (`* 1/60`) — hex-editing `0x00E65A2C` halves its rate.
  - `0x00E37E05`, `0x00E39CC2`, `0x00E39EA2`: `Perks.Shock.*` defaults load `60.0` from `0x00E648B8`, explaining PCGamingWiki's Shock power-up range bug.

## 2. Audio Engine Architecture
`Blur.exe` uses Bizarre Creations' custom DSP graph engine (`Mercury\Library\Audio`, `XtAudio.cpp`) outputting via **DirectSound (`DSOUND.dll`)**, with 209 internal `Audio.*` debug/config CVars preserved in `.rdata`.

### End-to-End Pipeline
1. **Main Game Thread (`C_GameAudioLayer::0x00C90A60`):**
   - Calls `AudioManager::Update` (`0x0053A150`) every game frame (60 Hz at 60 FPS; **120 Hz at 120 FPS**).
   - Iterates 11 subsystems (Vehicles, Wheels, Collisions, Pickups, Music, UI, Dialogue, DynamicObjects, Camera, System, etc.), each pushing audio parameter updates and triggers into the 512 KB lock-guarded command queue (`AudioSystem + 0x29b28`) via `CmdQueue::Push` (`0x00554210`).
   - Calls `AudioSystem::Update` (`0x0054BE20`) to drain the 128 KB audio-to-game reply queue (`+0x29be0`).
2. **Audio Render Thread (`Renderer::Thread 0x00560000`, `THREAD_PRIORITY_TIME_CRITICAL`):**
   - Produces fixed **128-sample** blocks at the configured sample rate (`187.5 Hz` at 24 kHz Low, `281.25 Hz` at 36 kHz Medium, `375.0 Hz` at 48 kHz High).
   - Calls `AudioSystem::Render` (`0x0054E770`): acquires `m_mutex` (`+0x29c98`), drains `m_cmdQueue` (`0x00550DC0`), updates file streamer (`0x00554F80`), and executes all active DSP graphs via `AudioGraphRunner::ProcessAll` (`0x0054DB60`).
   - `AudioGraphRunner::ProcessAll` dispatches audio graph work onto the engine's **shared worker thread pool** (`0x0114021C` -> `0x0056D6D0` -> `0x00506CB0`) and waits for completion.
   - Copies the 4 rendered mix busses (1ch mono, 2ch stereo x2, 6ch surround) into the Renderer ring buffer, increments `writeCursor` (`[ebx+0x44]`), and spin-yields (`SwitchToThread`) while the ring buffer is full.
3. **PC DirectSound Output Thread (`0x00547630`, `THREAD_PRIORITY_TIME_CRITICAL`):**
   - Calls `PC Mixer` (`0x00547250`) -> `RingBufDequeue` (`0x0055F980`). If the ring buffer is empty, calls `Sleep(1)`.
   - Mixes the 4 busses, clamps to `[-1, 1]`, converts float -> PCM16 (`0x00547500`), and calls `DirectSound Write` (`0x00546D00`) with `128 * channels * (bits/8)` bytes.
   - DirectSound circular buffer size (`0x00546A90`): `NumberOfBuffers * 256 * channels * (bits/8)` where `NumberOfBuffers = sampleRate / 1500` (`16` at 24 kHz, `24` at 36 kHz, `32` at 48 kHz; always ~170.7 ms).
4. **Audio Quality Preset (`0x00C8C6B0`):**
   - `Audio.System.AudioDetailLevel` / in-game Quality dropdown maps strictly to sample rate:
     - **Low (0):** `24000 Hz` (`0x5DC0`)
     - **Medium (1):** `36000 Hz` (`0x8CA0`)
     - **High (2):** `48000 Hz` (`0xBB80`)
   - Calls `SetAudioSampleRate` (`0x00535AB0` -> `0x0053AAD0` -> `0x00547910`).

## 3. Concrete Bugs & Root-Cause Candidates Identified

### Finding A (High Severity): Hardcoded 7-Thread Audio Scratch Buffer Limit (`0x00563210` / `0x0054C267`)
- `AudioGraphRunner::Init` (`0x0054C267`) allocates exactly **7** scratch buffers (`7 * 64 KB`, stored in `g_scratchPool 0x0113FBD0`, `g_scratchSize 0x0113FBCC`).
- `AudioGraph::Process` (`0x00563210`), executed concurrently by worker threads processing engine/SFX audio graphs, indexes `g_scratchPool` by `GetWorkerThreadIndex()` (`0x005112C0`):
  ```c
  int tid = GetWorkerThreadIndex();
  void* scratch = (tid < 7) ? (g_scratchPool + tid * g_scratchSize) : g_scratchPool;
  ```
- Meanwhile, `0x00506A44` calls `GetSystemInfo()` and sets `g_numCpuMinus1` (`0x01136520`) = `dwNumberOfProcessors - 1` (**15** on this 16-thread CPU).
- Any worker thread with `threadIdx >= 7` falls back to `g_scratchPool[0]`, **concurrently clobbering Thread 0's DSP mixing scratch buffer** while processing engine/SFX graphs — causing severe distortion and audio cutting in and out on game-generated audio graphs while simple streaming playback is less affected, and worsening at higher sample rates (375 blocks/sec at 48 kHz) and higher FPS (more concurrent job-pool scheduling).

### Finding B (High Severity): `UpdateAudioTimingGlobals` (`0x0053F6D0`) Leaves DSP Sample Rate Globals Stuck at 24 kHz
- `0x0053F6D0(uint32 newSampleRate)` computes `g_sampleRateRatio` (`0x01028C3C`) = `g_baseSampleRate / newSampleRate` (`24000 / 48000 = 0.5`), keeping wave playback pitch correct at 48 kHz.
- However, it writes `eax = [0x01028C38]` (`24000`, never updated anywhere in `.text`) instead of `newSampleRate` into `g_sampleRate` (`0x0113F7AC`), `g_sampleRateF` (`0x0113F7B0`), `g_halfSampleRate` (`0x0113F7B4`), and `g_invSampleRate` (`0x0113F7B8`), which are read by **95 DSP filter, reverb, envelope, LFO, and timing sites**.
- Because `0x00547910` (`SetSampleRate_PC`) jumps through an `.8thSin` runtime pointer (`[0x01EF7F48]`), runtime telemetry is needed to verify whether `0x00547910` updates `0x01028C38` or leaves `0x0113F7AC` stuck at 24000 Hz on Medium/High presets.

### Finding C (Medium-High Severity): DirectSound Write Hazard & Windows Timer Resolution (`0x00546D00`, `0x005472CE`)
- `Blur.exe` does not import `winmm.dll` (`timeBeginPeriod(1)`). On modern Windows (default 15.6 ms timer tick), `Sleep(1)` on ring-buffer underrun (`0x005472D9`) and `Sleep(AudioSleep = 5)` in `DirectSound Write` (`0x00546DD2`) can stall for ~15.6 ms per call — nearly 6 audio blocks at 48 kHz.
- `DirectSound Write` (`0x00546D83..0x00546E13`) only checks `playCursor`, never `writeCursor`. If `ourWritePos` (`[esi+0x9c]`) ever falls behind `writeCursor` during a stall or format change, writes can land inside the `[playCursor..writeCursor]` DMA hazard window, producing sustained crackling until resynced.

### Finding D (Medium Severity): Command Queue Drops / Shared JobQueue Starvation at 120 FPS + 48 kHz
- `CmdQueue::Push` (`0x00554210`) silently returns `false` (dropping audio updates) if the 512 KB queue fills.
- At 120 FPS + 48 kHz, the Audio Render Thread (`0x0054E770`) runs at 375 Hz while sharing the engine worker pool (`0x00506CB0`) with 2x game/render/physics workload. Any stall causes `RingBufDequeue` (`0x0055F980`) underruns.

### Finding E (Low-Medium Severity): Hex-Edit Collateral & Frame-Counted Suspend Delays
- `0x00570860` uses the hex-edited `1/60 -> 1/120` constant (`0x00E65A2C`) in an audio clock/tempo node.
- `VehicleAudio` (`0x00C7F4D8..0x00C7F580`) counts `DistanceScalingSuspendDelay` in raw game frames (halved duration at 120 FPS).

## 4. Opaque Runtime Thunks (`.8thSin`)
Eight audio-related functions redirect via `[0x01EFxxxx]` pointers initialized at runtime:
`0x00547910` (`SetSampleRate_PC`), `0x00547800` (`DirectSound startup`), `0x0055F980` (`RingBufDequeue`), `0x0055F720` (`Renderer::Init`), `0x0053F760` (`CreateRenderer`), `0x00563F20` (`AudioGraph::BatchDispatch`), `0x00550DE0` (`CmdQueue::Init`), and `0x004A73A0` (`VehicleAudioDeferredUpdate`).
The proxy DLL hooks only clean `.text` sites and verifies exact byte signatures before patching.

## 5. Final Root Cause & Runtime Verification (Rounds 1–4)

### 5.1 True Primary Root Cause: 0-Tick `Camera::GetVelocity` Doppler Pitch Oscillation
Live telemetry from Round 1 ruled out Findings A, B, and D as the cause of the broken engine audio:
- **Worker scratch pool (Finding A):** `Blur.exe` caps its worker pool at `workers=6` (`tidMax=6`, `ge7/s=0`), so scratch slot collisions never triggered on this system (the optional 64-slot pool, `FixScratchBuffer`, is therefore off by default).
- **Sample-rate globals (Finding B):** `SetAudioSampleRate(48000)` intentionally keeps `gSR=24000` and sets `g_sampleRateRatio` (`0x01028C3C`) = `0.500000`, which the resampler loops (`0x541F94..0x5439DD`) multiply by. No sample-rate fix is needed (an experimental `FixTimingGlobals` option was removed before release).
- **Command queue & ring buffer (Finding D):** Even at 170–280 FPS and 48 kHz (`375` blocks/sec), telemetry recorded `drop/s=0`, `under/s=0`, `wave/s=0`, and `maxblk=448us` (well under the `2667us` block budget).

However, telemetry showed `upd/s=175..285` while the engine sound warbled continuously up and down in pitch ("artificial / computer-like"). Disassembling the main game loop and camera/Doppler pipeline revealed the exact bug:

1. **Fixed-timestep accumulator without a render cap (`0x00422610`):**
   - Computes `numTicks = (int)(accum * tickRate + 0.5f)` (`tickRate = 60.0` stock, `120.0` with the PCGW hex edit at `0x00E648B8`).
   - Whenever render FPS exceeds `tickRate` (any >60 FPS on stock, or 170–280 FPS with the 120 Hz hex edit — and even near-cap frame jitter), 35–75% of render frames execute with `numTicks == 0`.
2. **Zero-dt camera overwrite (`0x00422841` -> `CameraManager::Update 0x004096C0` -> `Camera::BeginUpdate 0x00589D00`):**
   - `0x00422841` passes `dt = numTicks * tickDt = 0.0f` to `CameraManager::Update`.
   - `Camera::BeginUpdate` unconditionally overwrites `camera->dt` (`[ecx+0x9C]`) with `0.0f` and sets `camera->pos_prev = camera->pos_now`.
3. **Zero `ListenerVelocity` on 0-tick frames (`Camera::GetVelocity 0x005894B0`):**
   - All 26 audio systems call `Camera::GetVelocity(Vec3* out)` to fetch `ListenerVelocity`.
   - `Camera::GetVelocity` checks `if (camera->dt > 1e-5f)` (`[0x00E646C0]`); on every 0-tick frame it returns `(0, 0, 0)` while the player's car velocity is still ~50–70 m/s.
4. **High-frequency Doppler FM warble (`DopplerShift 0x00573580`):**
   - Because `ListenerVelocity` alternates between `~60 m/s` and `0 m/s` at ~80–100 Hz while `SourceVelocity` stays `~60 m/s`, `DopplerShift` frequency-modulates engine pitch by roughly ±3 semitones every other frame, producing the characteristic robotic/warbling engine distortion.
   - Non-positional music playback does not pass through `DopplerShift`, explaining why music remained unaffected.

### 5.2 The Fix & Verified 48 kHz Telemetry
- **`FixCameraVelocity=1` (`0x005894B0`):** Hooks `Camera::GetVelocity` with a thread-safe 16-slot per-camera velocity cache. When `camera->dt > 1e-5f`, the computed velocity and `GetTickCount()` timestamp are cached; when `camera->dt <= 1e-5f`, the cached velocity is returned as long as it is `< 150 ms` old (so pausing the game cleanly decays velocity back to zero).
- **Write-cursor resync (lesson learned in Round 2, removed before release):** Advancing `self->writePos` (`self+0x9C`) inside `DirectSound::Write` broke Blur's circular-buffer pacing loop, making it think `playCursor` had wrapped and blast 937–2008 blocks/sec (~5x audio speedup + crackling). That experimental `FixDirectSoundWrite` option was removed; `FixTimerResolution=1` (`timeBeginPeriod(1)`) and `AudioSleepMs=1` keeps DirectSound completely clean with zero hazards.
- **High (48 kHz) Audio Quality Preset:** Low (`24000 Hz`) exhibits audible 12 kHz Nyquist aliasing/hissing. Switching to **High (`48000 Hz`)** with `FixCameraVelocity=1`, `FixTimerResolution=1`, `AudioSleepMs=1`, and `FixAudioClockFloat=1` produced completely clean audio across ~2 minutes of racing at **170–205 FPS**:
  - `dsSR=48000`, `cvarSR=48000`, `numBufs=32`, `dsBufSz=32768`, `ratio=0.5000`
  - `blk/s=375`, `deq/s=375`, `ds/s=375`, `maxblk=448us`
  - `under/s=0`, `hz/s=0`, `resync/s=0`, `drop/s=0`, `wave/s=0`, `ge7/s=0`
  - `cuN/s=120`, `cuZ/s=48..81` (up to `344` at race start), `camZ/s=3288..20505/s`, **`camFix/s == camZ/s` (100% caught)**
  - Pause/unpause cleanly dropped to `cuZ=0, cuN=0, camZ=0, camFix=0`.

## 6. Menu Navigation Sensitivity at High FPS

### 6.1 Root Cause: Frame-Counted Auto-Repeat in `Input::IsRepeat` (`0x008434C0`)
- Each input device keeps an array of 16-byte button records (`*(device + 8) + idx * 16`). The per-frame update (`0x008431B0`, called from `0x008435A0`) sets the record's `uint16` hold counter (`+6`) to `0` on release and adds `1` every rendered frame while held, so it is `1` on the press frame.
- `Input::IsRepeat(device, idx, delay, period)` (`__thiscall`, `ret 0xC`) returns `true` when `count == 1`, `false` while `count < delay`, `true` when `period == 0`, otherwise `(count - delay) % period == 0`.
- The gamepad/keyboard-to-UI translator (`0x00C34B00..0x00C35500`) calls it with `delay = 20`, `period = 3` for the four directions (button indices `0x4D..0x50`) before posting `ButtonUp/Down/Left/Right` messages (`0xA219300F..0xA2193012`) to the Lua screens via `0x0074AD00`. Other callers use e.g. `16/4` and `16/0`.
- Because the counter counts frames, at 280 FPS the first repeat comes after `71 ms` instead of `333 ms` and repeats run at `~93/s` instead of `20/s`. A normal ~100 ms tap registers as press + 1-2 repeats.
- Thumbstick axes (`StickLeftX/Y`, `0xA2193023/24`) are posted every frame with their analog value; that path was not changed.

### 6.2 The Fix (`FixMenuRepeat=1`, `MenuRepeatHz=60`)
- Entry hook on `0x008434C0` (7 stolen bytes: `mov eax,[esp+4]; mov ecx,[ecx+8]`). Per button record a side table stores the press time (QPC) and a time-based virtual count `1 + floor(elapsed * 60 Hz)`, updated once per frame (detected by a change in the raw counter, a new press on `count == 1`, or a >50 ms gap).
- `count == 1` still returns `true` on the exact press frame. For `period > 0` the hook returns `true` only on frames where the virtual count crosses a repeat point (`v >= delay`, `(v - delay) % period == 0`), so repeats happen exactly where they would at 60 FPS. `period == 0` ("held long enough") stays a continuous check (`virtual >= delay`). The game's raw counter is never modified.
- Hands-on verification at ~280 FPS (DXVK): one tap = one entry, holding gives the 60 FPS cadence, audio unaffected, clean quit.

## 7. AI Car Audio Clipping in Crowded Packs

### 7.1 Root Cause: Frame-Counted Suspend/Resume Debounce
- The vehicle audio message handler (state machine around `0x00C7F491`) keeps a per-car state at `[idx*8 + 0x012449F8]` (`1` = should suspend, `2` = should resume, `3` = suspended, `4` = resumed) and a countdown at `+4`. The countdown is decremented once per call (once per rendered frame) and reloaded from `[0x0124740C]`, the current value of the int CVar `Audio.MessageHandler.Vehicles.DistanceScalingSuspendDelay` (object `0x012473E8`, registered with default `30`). When it reaches zero the car's audio is suspended (`0x00536440`) or resumed (`0x00536470`).
- `30` frames = 500 ms at 60 FPS but ~107 ms at 280 FPS, so cars near the distance threshold toggle rapidly. Telemetry on the call sites: 23-37 suspends/s (and similar resumes) during races at ~280 FPS.
- Related caps found: `Audio.Subsystem.Pickups.MaxAudiblePerks` (value `0x01247810`, default `4`, compared against a live counter, safe to raise) and `Audio.Subsystem.Collisions.MaxNoCollisions` (`10`, appears to size a pool; left alone).

### 7.2 The Fix (`FixVehicleSuspendDelay=1`, `MaxAudiblePerks`)
- Runs at the start of the existing `AudioManager::Update` entry hook (`0x0053A150`, once per frame on the game thread). Frame time is smoothed with an EMA (`alpha = 0.1`, samples outside 0.2-250 ms ignored); the CVar value is set to `round(30 * fps / 60)` clamped to `30..600`, rewritten only when it drifts more than 5% from the target.
- `MaxAudiblePerks` (`1..16`) is written to `0x01247810` whenever the game's value differs; `-1` (default) leaves it alone.
- Verification at ~280 FPS (DXVK): suspends dropped from 23-37/s to 0-1/s; hands-on: the on/off clipping of nearby cars is gone. Some sounds can still drop out in a 20-car pack with many power-ups (likely the engine's global voice limit).

## 8. PCGamingWiki Hex-Edit Collateral

### 8.1 Shared `60.0` constant seeds unrelated CVar defaults
- The PCGW edit changes the `.rdata` float at `0x00E648B8` (49 code refs). Besides the tick rate in the main loop, static initializers load it as the default of 8 float CVars (registered by `0x004F6BA0`/`0x004F6BE0`; value at `+0x24`, default at `+0x28`): `Perks.Shock.SizeDenominator` (`0x0123C27C`), `Perks.Shunt.ConeAngle` (`0x0123C4B4`), `Vehicle.Components.Drafting.KickInSpeed` (`0x0112C894`) and `.VehicleAheadKickInSpeed` (`0x0112C8CC`), `Amax.Views.ReflectionAuxFlaresNearFade` (`0x0111EA70`), `Vehicle.Effects.DirtLayer.Detail.Duration` (`0x0115DFE0`), `Camera2.Chase2.Fov` (`0x01142850`), `Camera2.OrbitCamera.Fov` (`0x01142C78`). Five more uses are slider-range maxima (harmless).
- A read-only memory reader on a running game confirmed all 8 stay at `120` for the whole session (no data override). Shock domes being half size matches PCGW's "reduced Shock range".
- `Camera2.Chase2.Fov` turned out not to drive the race chase camera (screenshots identical either way; the rendered view is a normal ~60 deg vertical FOV).

### 8.2 The Fix (`FixHexEditCollateral=1`)
- Reads the live constant; if it is not `60.0` (and within 30..1000), every CVar value/default that still equals it exactly is set to `60.0`, at install time and re-checked once per frame from the `AudioManager::Update` hook. No-op on a stock exe; deliberate overrides are left alone.
- Verified: log shows all 8 restored at load; live reads show `60` throughout; in-game testing confirmed Shocks back to normal size, handling unchanged.
- **Shunt minimum speed:** the Shunt launch code (`0x00BEB97E`, `movss xmm6,[0x00E648B8]`) stores the projectile's minimum speed from the shared constant. The movement code (`0x00BF2270`) clamps speed to at least that minimum, and the minimum beats `Perks.Shunt.MaxSpeed` (110), so hex-edited Shunts always flew at >= 120 instead of 60..110 (cruise 80). The fix redirects that load to a private `60.0`. Verified in game: incoming Shunts slow down and are dodgeable again. Integration is dt-based (`0x00BF27A0` sub-steps of 1/60, which become 1/120: harmless); acceleration is +0.25 per tick (2x per second at 120 ticks, minor, left alone).

### 8.3 Full audit of the shared constants
All 78 code references to `60.0` (`0x00E648B8`) and the `1/60` floats (`0x00E65A2C`, `0x00E67C80`) were classified (tick-rate use vs. unrelated "magic" 60). `0x010D9F70` is the runtime dt global, not a constant.
- **Tick-rate uses (correct to follow the edit):** seconds <-> ticks quantisation (`0x00418FF7`, `0x0042261F`, `0x00422816`, `0x0042CB6E`, `0x00422B3F`), fixed-step dt arguments (`0x0041AE9C`, `0x007CF318`..`0x007CF3A0`, `0x007F6C48`, `0x007F6CB0`, `0x00C70A54`), dt clamps (`0x0084F5D6`, `0x0042E4AF`), sub-step counts (`0x007E23DE`), microseconds -> ticks (`0x007BA7A9`), spring/decay `dt*60` terms (`0x00CA09E8`, `0x00CA2768`, `0x00CA80D0`..`0x00CA8662`).
- **Fixed (operand redirected to a private constant):** `0x004C01AD` km/min -> km/h in vehicle setup (result `+0x33c` caps the AI speed planner's corner-speed profile `sqrt(r*mu*9.81)`), `0x004C2B13` fallback 60 mph, `0x008DDBD8` rev/min -> rev/s rotation step, `0x0073B294` seconds -> minutes for the days/hours/minutes display, `0x00B06E77` 1/(90-30) degree ramp. The 1/60 redirects are gated on the 1/60 cell itself (it can be edited independently of the 60).
- **Not changed:** construction-time stores that may run before the DLL installs (blob-shadow LOD distance `0x004231CB`/`0x00731196`, camera constructor params `0x0058D53B`/`0x0058DBC9`/`0x0058DD61`); `0x008C8663` (rad/s -> RPM, consumer not traced); unclassified (`0x00414A7F`/`0x0041554F`, `0x0043F837`, `0x00592DF1`, `0x00673073`, `0x00705EE9`, `0x00C0ECBB`, `0x00BB02A7`, `0x00C60986`/`0x00C61A16`, `+0x24` component defaults at `0x008A24C0`/`0x00B4E765`/`0x00B62470`); `0x007C1895` (slip * 60 in the vehicle physics step, likely a genuine 1/dt). Debug/UI coordinates (`0x005B5845`, `0x0088A0AC`) and console slider ranges are cosmetic.
- Per-tick logic without dt (runs 2x per second at 120 ticks) exists in places, e.g. the random tick delays in the state machine at `0x00B11530` and the Shunt acceleration; not addressed.

## 9. Motion Blur at High FPS

### 9.1 Root Cause
- `Camera::BeginUpdate` (`0x00589D00`, `__thiscall(float dt)`, `ret 4`) runs every rendered frame and copies the current camera position/rotation/FOV into the previous-view slot (`+0x70..+0x8C`). Motion blur compares the current view with that slot. On 0-tick frames (most frames at high FPS) nothing moved, so previous == current and the blur disappears; only tick frames show any blur.
- With the 120 Hz hex edit each tick moves the camera half as far, so even tick frames get half the blur length.
- `Game.UpdateMotionBlurOnFrameSkip` (bool CVar `0x0113315C`, default 1) is registered but its value is never read in code.
- The shader blur constant is `taps_step * MotionBlurDoF.ShutterAngle` (`0x00657F7E`; `[obj+0x40] = 1/(taps-1)` is the quality setting, not frame-dependent).

### 9.2 The Fix (`FixMotionBlur=1`)
- First attempt: keep the previous view on 0-tick frames and scale `ShutterAngle` by tick/60. Blur appeared, but its strength varied from frame to frame (the gap to the frozen view depended on where a frame fell between ticks, and the camera also moves on 0-tick frames).
- Final version: entry hook on `0x00589D00` (6 stolen bytes) keeps a short per-camera history of the view at each call (pos, rotation quaternion, total FOV, timestamped with QPC) and writes the pose from **1/60 s ago** (linear position/FOV, normalised-lerp rotation) into the previous-view slot. That is exactly what the previous view holds at stock 60 FPS, so blur strength matches 60 FPS at any frame rate and any tick rate. The shutter angle is no longer touched. At <= 60 FPS the game's own value is kept.
- `Camera::GetVelocity` (`0x005894B0`) computes `(pos - prevPos) / dt` from the same slot, so the velocity hook recomputes it from the game's own previous position (saved right after the original `BeginUpdate`); audio Doppler is unaffected.
- Verified in game at ~280 FPS: blur consistent across screenshots in a race; engine audio still clean.

## 10. Showroom Camera (not fixed)
- Auto-spin is correct at high FPS; manual right-stick rotation is too fast. Dropped after three attempts (rarely used feature); documented as a known issue.
- Findings: the showroom camera reads the right stick itself through `Input_GetAxisRaw` (`0x00843590`) at `0x00B6B533`/`0x00B6B546` (axes 6/7, ~1 call per rendered frame, silent in races). Neither the menu stick messages (`0xA2193025/26`, posted at `0x00C35454`/`0x00C354B7`) nor the front-end raw reader (`0x00C333F0`) are involved.
- In manual mode `0x00B68D70` turns the stick into a target heading/elevation (`x * pi * scale + offset`, clamped), and `0x00B6B5B6` eases toward it per frame with `heading = heading * a + target * (1 - a)`, `a = params[+0x3C]` (`params = cam+0xD8`). Rewriting `a` to `a^(60*dt)` before the easing made no noticeable difference, so the frame-rate-dependent part is elsewhere (possibly the target itself or a downstream accumulation); not pursued further.

## 11. Dense-Pack Sound Dropouts

### 11.1 Findings
- No global voice cap: the mixer's active voice list (`0x0054DB60`, linked via `+0x44`) peaked at ~100 voices in a 20-car pack.
- **Cull-distance bug:** the dynamic-object update path at `0x00C7CC3E` (`comiss xmm0, [0x01246FD4]`) compares the squared listener distance with the raw `Audio.MessageHandler.DynamicObjects.CullDistance` (`350.0`), so object sounds were suspended at `sqrt(350)` ≈ 19 m. The start path (`0x00C7C2B0`) squares it correctly.
- **8-slot dynamic-object pool:** static object at `0x01246A88` (`int` statistic + 8 slots of `0x1C`). `Find` `0x00C78D60`, `Alloc` `0x00C78DB0` (first free slot, else steals the busy slot with the oldest start time at `+0x0C`), `Free` `0x00C78ED0`; a cleanup loop at `0x00C8A38A` stops all slots. Only message type 5 uses it (gated by `UsePool` at `0x0124696C`). Telemetry: 109 of 281 allocations in one race stole a still-playing sound. The pool's counter is only a statistic and drifts negative (frees match empty slots); the allocator never reads it.
- Ruled out: `MaxNoCollisions` (never read), command-queue drops (0), `MaxAudiblePerks` overflow (rare at 8).

### 11.2 The Fix
- `FixDynObjCullDistance=1`: redirects the compare's memory operand to a float holding `CullDistance²`, refreshed every frame.
- `DynObjPoolSlots=32`: replaces the three pool functions with equivalents on our own buffer (`8`..`128` slots, identical slot layout and steal rule) and redirects the cleanup loop's start/end addresses. Result: 8 of 348 allocations stole (one start-line burst), occupancy drains normally between races.

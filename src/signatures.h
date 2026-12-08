#pragma once

// Shared hook/patch signature table.
//
// This header is included by BOTH hooks.cpp (the live proxy) and verify_sigs.cpp
// (the offline verifier), so the bytes used at runtime and the bytes checked on
// disk can never drift apart.

#include <stddef.h>
#include <stdint.h>

struct PatchSignature
{
    const char* name;
    uintptr_t va;
    const uint8_t* bytes;
    size_t len;
};

// 0x00563215 - AudioGraph::Process scratch-buffer index.
static const uint8_t SIG_AUDIOGRAPH_SCRATCH_BYTES[16] = {
    0xE8, 0xA6, 0xE0, 0xFA, 0xFF, 0x83, 0xF8, 0x07,
    0x7D, 0x1A, 0xE8, 0x9C, 0xE0, 0xFA, 0xFF, 0x0F
};

// 0x00546D00 - DirectSound::Write entry (sub esp, 0x20; push esi; mov esi, ecx).
static const uint8_t SIG_DSOUND_WRITE_BYTES[6] = {
    0x83, 0xEC, 0x20, 0x56, 0x8B, 0xF1
};

// 0x00570860 - mulss xmm0, dword ptr [0x00E65A2C] (audio clock 1/60 constant).
static const uint8_t SIG_AUDIOCLOCK_FLOAT_BYTES[8] = {
    0xF3, 0x0F, 0x59, 0x05, 0x2C, 0x5A, 0xE6, 0x00
};

// 0x0053F6D0 - UpdateAudioTimingGlobals (push ecx; mov eax, [0x01028C38]).
static const uint8_t SIG_UPDATE_TIMING_GLOBALS_BYTES[6] = {
    0x51, 0xA1, 0x38, 0x8C, 0x02, 0x01
};

// 0x0053AAD0 - SetAudioSampleRate body (cmp dword ptr [0x0113F7E4], 0).
static const uint8_t SIG_SET_SAMPLE_RATE_BODY_BYTES[7] = {
    0x83, 0x3D, 0xE4, 0xF7, 0x13, 0x01, 0x00
};

// 0x0053A150 - AudioManager::Update entry.
static const uint8_t SIG_AUDIOMANAGER_UPDATE_BYTES[7] = {
    0x83, 0xEC, 0x0C, 0x53, 0x55, 0x56, 0x57
};

// 0x0054E770 - AudioSystem::Render entry.
static const uint8_t SIG_AUDIOSYSTEM_RENDER_BYTES[10] = {
    0x56, 0x8B, 0xF1, 0x80, 0xBE, 0xD0, 0x9D, 0x02, 0x00, 0x00
};

// 0x00554210 - CmdQueue::Push entry.
static const uint8_t SIG_CMDQUEUE_PUSH_BYTES[5] = {
    0x53, 0x8B, 0x5C, 0x24, 0x10
};

// 0x005472CE - PC Mixer -> RingBufDequeue call site.
static const uint8_t SIG_RINGBUF_DEQUEUE_CALL_BYTES[5] = {
    0xE8, 0xAD, 0x86, 0x01, 0x00
};

// 0x00542032 - MonoLoopingSound -> WaveReadyCheck call site.
static const uint8_t SIG_WAVE_READY_CALL_BYTES[5] = {
    0xE8, 0x09, 0xFE, 0xFF, 0xFF
};

// 0x00C7F4D2 - VehicleAudio suspend call site.
static const uint8_t SIG_VEH_SUSPEND_CALL_BYTES[5] = {
    0xE8, 0x69, 0x6F, 0x8B, 0xFF
};

// 0x00C7F52E - VehicleAudio resume call site.
static const uint8_t SIG_VEH_RESUME_CALL_BYTES[5] = {
    0xE8, 0x3D, 0x6F, 0x8B, 0xFF
};

// 0x005894B0 - Camera::GetVelocity entry (movss xmm0, [ecx+0x9C]).
static const uint8_t SIG_CAMERA_GET_VELOCITY_BYTES[8] = {
    0xF3, 0x0F, 0x10, 0x81, 0x9C, 0x00, 0x00, 0x00
};

// 0x004096C0 - CameraManager::Update entry.
static const uint8_t SIG_CAMERA_MGR_UPDATE_BYTES[6] = {
    0x55, 0x57, 0x8B, 0xF9, 0x33, 0xED
};

// 0x00540040 - Voice1::SetPitch entry.
static const uint8_t SIG_VOICE1_SETPITCH_BYTES[5] = {
    0xD9, 0x44, 0x24, 0x04, 0x51
};

// 0x00540080 - Voice2::SetPitch entry.
static const uint8_t SIG_VOICE2_SETPITCH_BYTES[7] = {
    0x51, 0x8B, 0x41, 0x18, 0xDB, 0x41, 0x18
};

// 0x00C8492F - VehicleAudio SetDynamicsRPM call site.
static const uint8_t SIG_VEH_SET_RPM_CALL_BYTES[5] = {
    0xE8, 0x3C, 0x1E, 0x8B, 0xFF
};

// 0x008434C0 - Input::IsRepeat entry (mov eax, [esp+4]; mov ecx, [ecx+8]; shl eax, 4).
static const uint8_t SIG_INPUT_ISREPEAT_BYTES[10] = {
    0x8B, 0x44, 0x24, 0x04, 0x8B, 0x49, 0x08, 0xC1, 0xE0, 0x04
};

// 0x00589D00 - Camera::BeginUpdate entry (movss xmm0, [esp+4]; movss [ecx+0x9C], xmm0).
static const uint8_t SIG_CAMERA_BEGIN_UPDATE_BYTES[14] = {
    0xF3, 0x0F, 0x10, 0x44, 0x24, 0x04, 0xF3, 0x0F, 0x11, 0x81, 0x9C, 0x00, 0x00, 0x00
};

static const PatchSignature SIG_AUDIOGRAPH_SCRATCH = {
    "AudioGraph::GetAudioScratchBuf", 0x00563215u, SIG_AUDIOGRAPH_SCRATCH_BYTES, 16
};

static const PatchSignature SIG_DSOUND_WRITE = {
    "DirectSound::Write", 0x00546D00u, SIG_DSOUND_WRITE_BYTES, 6
};

static const PatchSignature SIG_AUDIOCLOCK_FLOAT = {
    "AudioClock 1/60 float", 0x00570860u, SIG_AUDIOCLOCK_FLOAT_BYTES, 8
};

static const PatchSignature SIG_UPDATE_TIMING_GLOBALS = {
    "UpdateAudioTimingGlobals", 0x0053F6D0u, SIG_UPDATE_TIMING_GLOBALS_BYTES, 6
};

static const PatchSignature SIG_SET_SAMPLE_RATE_BODY = {
    "SetAudioSampleRate body", 0x0053AAD0u, SIG_SET_SAMPLE_RATE_BODY_BYTES, 7
};

static const PatchSignature SIG_AUDIOMANAGER_UPDATE = {
    "AudioManager::Update", 0x0053A150u, SIG_AUDIOMANAGER_UPDATE_BYTES, 7
};

static const PatchSignature SIG_AUDIOSYSTEM_RENDER = {
    "AudioSystem::Render", 0x0054E770u, SIG_AUDIOSYSTEM_RENDER_BYTES, 10
};

static const PatchSignature SIG_CMDQUEUE_PUSH = {
    "CmdQueue::Push", 0x00554210u, SIG_CMDQUEUE_PUSH_BYTES, 5
};

static const PatchSignature SIG_RINGBUF_DEQUEUE_CALL = {
    "RingBufDequeue call site", 0x005472CEu, SIG_RINGBUF_DEQUEUE_CALL_BYTES, 5
};

static const PatchSignature SIG_WAVE_READY_CALL = {
    "WaveReadyCheck call site", 0x00542032u, SIG_WAVE_READY_CALL_BYTES, 5
};

static const PatchSignature SIG_VEH_SUSPEND_CALL = {
    "VehicleAudio suspend call", 0x00C7F4D2u, SIG_VEH_SUSPEND_CALL_BYTES, 5
};

static const PatchSignature SIG_VEH_RESUME_CALL = {
    "VehicleAudio resume call", 0x00C7F52Eu, SIG_VEH_RESUME_CALL_BYTES, 5
};

static const PatchSignature SIG_CAMERA_GET_VELOCITY = {
    "Camera::GetVelocity", 0x005894B0u, SIG_CAMERA_GET_VELOCITY_BYTES, 8
};

static const PatchSignature SIG_CAMERA_MGR_UPDATE = {
    "CameraManager::Update", 0x004096C0u, SIG_CAMERA_MGR_UPDATE_BYTES, 6
};

static const PatchSignature SIG_VOICE1_SETPITCH = {
    "Voice1::SetPitch", 0x00540040u, SIG_VOICE1_SETPITCH_BYTES, 5
};

static const PatchSignature SIG_VOICE2_SETPITCH = {
    "Voice2::SetPitch", 0x00540080u, SIG_VOICE2_SETPITCH_BYTES, 7
};

static const PatchSignature SIG_VEH_SET_RPM_CALL = {
    "VehicleAudio SetDynamicsRPM call", 0x00C8492Fu, SIG_VEH_SET_RPM_CALL_BYTES, 5
};

static const PatchSignature SIG_INPUT_ISREPEAT = {
    "Input::IsRepeat", 0x008434C0u, SIG_INPUT_ISREPEAT_BYTES, 10
};

static const PatchSignature SIG_CAMERA_BEGIN_UPDATE = {
    "Camera::BeginUpdate", 0x00589D00u, SIG_CAMERA_BEGIN_UPDATE_BYTES, 14
};

static const PatchSignature kAllSignatures[] = {
    SIG_AUDIOGRAPH_SCRATCH,
    SIG_DSOUND_WRITE,
    SIG_AUDIOCLOCK_FLOAT,
    SIG_UPDATE_TIMING_GLOBALS,
    SIG_SET_SAMPLE_RATE_BODY,
    SIG_AUDIOMANAGER_UPDATE,
    SIG_AUDIOSYSTEM_RENDER,
    SIG_CMDQUEUE_PUSH,
    SIG_RINGBUF_DEQUEUE_CALL,
    SIG_WAVE_READY_CALL,
    SIG_VEH_SUSPEND_CALL,
    SIG_VEH_RESUME_CALL,
    SIG_CAMERA_GET_VELOCITY,
    SIG_CAMERA_MGR_UPDATE,
    SIG_VOICE1_SETPITCH,
    SIG_VOICE2_SETPITCH,
    SIG_VEH_SET_RPM_CALL,
    SIG_INPUT_ISREPEAT,
    SIG_CAMERA_BEGIN_UPDATE
};

static const size_t kAllSignaturesCount = sizeof(kAllSignatures) / sizeof(kAllSignatures[0]);

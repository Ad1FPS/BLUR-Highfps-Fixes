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

// 0x00C7A402 - DynObjPool_Alloc call site (ecx = 0x01246A88).
static const uint8_t SIG_DYNOBJ_ALLOC_CALL_BYTES[5] = {
    0xE8, 0xA9, 0xE9, 0xFF, 0xFF
};

// 0x00C7CC5E - dynamic-object cull suspend call site (Audio_SuspendEntity).
static const uint8_t SIG_DYNOBJ_CULL_SUSPEND_CALL_BYTES[5] = {
    0xE8, 0xDD, 0x97, 0x8B, 0xFF
};

// 0x00C8E248 - pickup overflow suspend call site (Audio_SuspendEntity).
static const uint8_t SIG_PICKUP_OVERFLOW_SUSPEND_CALL_BYTES[5] = {
    0xE8, 0xF3, 0x81, 0x8A, 0xFF
};

// 0x00C7CC3E - comiss xmm0, dword ptr [0x01246FD4] (unsquared cull distance).
static const uint8_t SIG_DYNOBJ_CULL_COMPARE_BYTES[7] = {
    0x0F, 0x2F, 0x05, 0xD4, 0x6F, 0x24, 0x01
};

// 0x0054DB60 - VoiceList::Render entry (sub esp, 0x18; mov al, [0x0113FC38]; push...).
static const uint8_t SIG_VOICELIST_RENDER_BYTES[12] = {
    0x83, 0xEC, 0x18, 0xA0, 0x38, 0xFC, 0x13, 0x01, 0x53, 0x55, 0x56, 0x57
};

// 0x00C78D60 - DynObj pool find entry (push ebx; push esi; mov esi, [esp+0xC]).
static const uint8_t SIG_DYNOBJ_POOL_FIND_BYTES[9] = {
    0x53, 0x56, 0x8B, 0x74, 0x24, 0x0C, 0x57, 0x8B, 0x3E
};

// 0x00C78DB0 - DynObj pool alloc entry (push esi; lea esi, [ecx+8]; xor eax, eax).
static const uint8_t SIG_DYNOBJ_POOL_ALLOC_BYTES[8] = {
    0x56, 0x8D, 0x71, 0x08, 0x33, 0xC0, 0x8B, 0xD6
};

// 0x00C78ED0 - DynObj pool free entry (mov eax, [esp+4]; push eax; call find).
static const uint8_t SIG_DYNOBJ_POOL_FREE_BYTES[10] = {
    0x8B, 0x44, 0x24, 0x04, 0x50, 0xE8, 0x86, 0xFE, 0xFF, 0xFF
};

// 0x00C8A38A - DynObj pool cleanup loop start (mov esi, 0x01246A90).
static const uint8_t SIG_DYNOBJ_POOL_LOOP_START_BYTES[5] = {
    0xBE, 0x90, 0x6A, 0x24, 0x01
};

// 0x00C8A3AD - DynObj pool cleanup loop end (cmp esi, 0x01246B70).
static const uint8_t SIG_DYNOBJ_POOL_LOOP_END_BYTES[6] = {
    0x81, 0xFE, 0x70, 0x6B, 0x24, 0x01
};

// 0x00BEB97E - Shunt min speed load (movss xmm6, dword ptr [0x00E648B8]).
static const uint8_t SIG_SHUNT_MIN_SPEED_LOAD_BYTES[8] = {
    0xF3, 0x0F, 0x10, 0x35, 0xB8, 0x48, 0xE6, 0x00
};

// 0x004C01AD - vehicle top speed (mulss xmm0, dword ptr [0x00E648B8]).
static const uint8_t SIG_COLL_VEH_TOPSPEED_BYTES[8] = {
    0xF3, 0x0F, 0x59, 0x05, 0xB8, 0x48, 0xE6, 0x00
};

// 0x004C2B13 - fallback mph speed (movss xmm0, dword ptr [0x00E648B8]).
static const uint8_t SIG_COLL_FALLBACK_MPH_BYTES[8] = {
    0xF3, 0x0F, 0x10, 0x05, 0xB8, 0x48, 0xE6, 0x00
};

// 0x008DDBD8 - rpm rotation step (mulss xmm0, dword ptr [0x00E65A2C]).
static const uint8_t SIG_COLL_RPM_ROTATION_BYTES[8] = {
    0xF3, 0x0F, 0x59, 0x05, 0x2C, 0x5A, 0xE6, 0x00
};

// 0x0073B294 - days/hours/minutes time display (mulss xmm0, dword ptr [0x00E65A2C]).
static const uint8_t SIG_COLL_TIME_DISPLAY_BYTES[8] = {
    0xF3, 0x0F, 0x59, 0x05, 0x2C, 0x5A, 0xE6, 0x00
};

// 0x00B06E77 - 30..90 degree ramp (movss xmm2, dword ptr [0x00E65A2C]).
static const uint8_t SIG_COLL_DEGREE_RAMP_BYTES[8] = {
    0xF3, 0x0F, 0x10, 0x15, 0x2C, 0x5A, 0xE6, 0x00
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

static const PatchSignature SIG_DYNOBJ_ALLOC_CALL = {
    "DynObj pool alloc call", 0x00C7A402u, SIG_DYNOBJ_ALLOC_CALL_BYTES, 5
};

static const PatchSignature SIG_DYNOBJ_CULL_SUSPEND_CALL = {
    "DynObj cull suspend call", 0x00C7CC5Eu, SIG_DYNOBJ_CULL_SUSPEND_CALL_BYTES, 5
};

static const PatchSignature SIG_PICKUP_OVERFLOW_SUSPEND_CALL = {
    "Pickup overflow suspend call", 0x00C8E248u, SIG_PICKUP_OVERFLOW_SUSPEND_CALL_BYTES, 5
};

static const PatchSignature SIG_DYNOBJ_CULL_COMPARE = {
    "DynObj cull distance compare", 0x00C7CC3Eu, SIG_DYNOBJ_CULL_COMPARE_BYTES, 7
};

static const PatchSignature SIG_VOICELIST_RENDER = {
    "VoiceList render", 0x0054DB60u, SIG_VOICELIST_RENDER_BYTES, 12
};

static const PatchSignature SIG_DYNOBJ_POOL_FIND = {
    "DynObj pool find", 0x00C78D60u, SIG_DYNOBJ_POOL_FIND_BYTES, 9
};

static const PatchSignature SIG_DYNOBJ_POOL_ALLOC = {
    "DynObj pool alloc", 0x00C78DB0u, SIG_DYNOBJ_POOL_ALLOC_BYTES, 8
};

static const PatchSignature SIG_DYNOBJ_POOL_FREE = {
    "DynObj pool free", 0x00C78ED0u, SIG_DYNOBJ_POOL_FREE_BYTES, 10
};

static const PatchSignature SIG_DYNOBJ_POOL_LOOP_START = {
    "DynObj pool loop start", 0x00C8A38Au, SIG_DYNOBJ_POOL_LOOP_START_BYTES, 5
};

static const PatchSignature SIG_DYNOBJ_POOL_LOOP_END = {
    "DynObj pool loop end", 0x00C8A3ADu, SIG_DYNOBJ_POOL_LOOP_END_BYTES, 6
};

static const PatchSignature SIG_SHUNT_MIN_SPEED_LOAD = {
    "Shunt min speed load", 0x00BEB97Eu, SIG_SHUNT_MIN_SPEED_LOAD_BYTES, 8
};

static const PatchSignature SIG_COLL_VEH_TOPSPEED = {
    "Collateral 60: vehicle top speed", 0x004C01ADu, SIG_COLL_VEH_TOPSPEED_BYTES, 8
};

static const PatchSignature SIG_COLL_FALLBACK_MPH = {
    "Collateral 60: fallback mph", 0x004C2B13u, SIG_COLL_FALLBACK_MPH_BYTES, 8
};

static const PatchSignature SIG_COLL_RPM_ROTATION = {
    "Collateral 1/60: rpm rotation", 0x008DDBD8u, SIG_COLL_RPM_ROTATION_BYTES, 8
};

static const PatchSignature SIG_COLL_TIME_DISPLAY = {
    "Collateral 1/60: time display", 0x0073B294u, SIG_COLL_TIME_DISPLAY_BYTES, 8
};

static const PatchSignature SIG_COLL_DEGREE_RAMP = {
    "Collateral 1/60: degree ramp", 0x00B06E77u, SIG_COLL_DEGREE_RAMP_BYTES, 8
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
    SIG_CAMERA_BEGIN_UPDATE,
    SIG_DYNOBJ_ALLOC_CALL,
    SIG_DYNOBJ_CULL_SUSPEND_CALL,
    SIG_PICKUP_OVERFLOW_SUSPEND_CALL,
    SIG_DYNOBJ_CULL_COMPARE,
    SIG_VOICELIST_RENDER,
    SIG_DYNOBJ_POOL_FIND,
    SIG_DYNOBJ_POOL_ALLOC,
    SIG_DYNOBJ_POOL_FREE,
    SIG_DYNOBJ_POOL_LOOP_START,
    SIG_DYNOBJ_POOL_LOOP_END,
    SIG_SHUNT_MIN_SPEED_LOAD,
    SIG_COLL_VEH_TOPSPEED,
    SIG_COLL_FALLBACK_MPH,
    SIG_COLL_RPM_ROTATION,
    SIG_COLL_TIME_DISPLAY,
    SIG_COLL_DEGREE_RAMP
};

static const size_t kAllSignaturesCount = sizeof(kAllSignatures) / sizeof(kAllSignatures[0]);

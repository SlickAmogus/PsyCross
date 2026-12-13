#define PSYX_SPUAL_BACKEND_PREFIX PsyX_SPUSoftware
#include "PsyX_SPUBackendRename.h"
#include "PsyX_SPUAL_ext.h"
#include "PsyX_SPUCore.h"
#include "PsyX_XAStream.h"
#include "PsyX_ReferenceXA.h"
#include "PsyX_SPUSpatial.h"
#include "PsyX/PsyX_audio.h"

#include "../PsyX_main.h"

#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#if defined(__GNUC__) && !defined(_WIN32)
#define PSX_API_EXPORT __attribute__((visibility("default")))
#else
#define PSX_API_EXPORT
#endif

namespace
{
/* Constructed on first use, not at static init: SPUCore embeds 512 KiB of SPU
 * RAM (with Ideal/Reference reverb and sinc resamplers allocated lazily only
 * when those renderers are chosen). */
PsyX::SPUCore& g_spu()
{
	static PsyX::SPUCore instance;
	return instance;
}
PsyX_XAStream* g_xa = nullptr;
PsyX_ReferenceXA* g_referenceXa = nullptr;
std::vector<int16_t> g_xaScratchS16;
std::vector<double> g_xaScratchF64;
SDL_mutex* g_spuMutex = nullptr;
std::atomic<bool> g_initialized{false};

/* Lightweight command queue decoupling hot fire-and-forget SPU register writes
 * (SetVoiceAttr, SetCommonAttr, SetKey, SetReverbDepthMasked) from g_spuMutex
 * while the audio callback renders a block.
 *
 * Lock ordering invariant: ALWAYS acquire g_spuMutex BEFORE g_cmdMutex, never
 * the reverse. Synchronous reads/allocs/writes and audio render callbacks call
 * FlushPendingCommandsLocked() immediately after acquiring g_spuMutex to
 * preserve strict FIFO ordering. */
struct SpuWriteCmd
{
    enum class Type : uint8_t
    {
        SetVoiceAttr,
        SetCommonAttr,
        SetKey,
        SetReverbModeParam
    };
    Type type;
    int onOff;
    u_int voiceBits;
    bool exempt;
    union
    {
        SpuVoiceAttr voiceAttr;
        SpuCommonAttr commonAttr;
        SpuReverbAttr reverbAttr;
    };
};

std::mutex g_cmdMutex;
std::vector<SpuWriteCmd> g_cmdQueue;
std::vector<SpuWriteCmd> g_cmdDrain;
constexpr size_t kCmdQueueReserve = 256u;
constexpr size_t kCmdQueueFlushWatermark = 4096u;

void ApplyWriteCmdLocked(const SpuWriteCmd& cmd)
{
    switch (cmd.type)
    {
    case SpuWriteCmd::Type::SetVoiceAttr:
        g_spu().SetVoiceAttr(cmd.voiceAttr);
        break;
    case SpuWriteCmd::Type::SetCommonAttr:
        g_spu().SetCommonAttr(cmd.commonAttr);
        break;
    case SpuWriteCmd::Type::SetKey:
        if (cmd.onOff == SPU_ON)
            g_spu().SetVoiceMasterExempt(cmd.voiceBits, cmd.exempt);
        g_spu().SetKey(cmd.onOff, cmd.voiceBits);
        break;
    case SpuWriteCmd::Type::SetReverbModeParam:
        g_spu().SetReverbModeParam(cmd.reverbAttr);
        break;
    }
}

void FlushPendingCommandsLocked()
{
    {
        std::lock_guard<std::mutex> cmdLock(g_cmdMutex);
        if (g_cmdQueue.empty())
            return;
        g_cmdDrain.swap(g_cmdQueue);
    }
    for (const SpuWriteCmd& cmd : g_cmdDrain)
        ApplyWriteCmdLocked(cmd);
    g_cmdDrain.clear();
}

void ClearPendingCommandsLocked()
{
    {
        std::lock_guard<std::mutex> cmdLock(g_cmdMutex);
        g_cmdQueue.clear();
    }
    g_cmdDrain.clear();
}

void EnqueueWriteCmd(const SpuWriteCmd& cmd)
{
    if (!g_initialized.load(std::memory_order_acquire))
    {
        if (g_spuMutex)
            SDL_LockMutex(g_spuMutex);
        FlushPendingCommandsLocked();
        ApplyWriteCmdLocked(cmd);
        if (g_spuMutex)
            SDL_UnlockMutex(g_spuMutex);
        return;
    }

    bool shouldFlush = false;
    {
        std::lock_guard<std::mutex> cmdLock(g_cmdMutex);
        g_cmdQueue.push_back(cmd);
        shouldFlush = g_cmdQueue.size() >= kCmdQueueFlushWatermark;
    }
    if (shouldFlush && g_spuMutex)
    {
        SDL_LockMutex(g_spuMutex);
        FlushPendingCommandsLocked();
        SDL_UnlockMutex(g_spuMutex);
    }
}
PsyXAudioConfig g_audioConfig{};
bool g_audioConfigured = false;
int  g_requestedRate = 0;
bool g_requestedBitPerfect = false;
bool g_xaPaused = false;
/* The aux mix (PsyX_AudioSetAuxMix): added to each rendered block under the
 * SPU mutex, so a change of hook never races a block in progress. */
void (*g_auxMix)(void*, short*, u_int, u_int) = nullptr;
void* g_auxUser = nullptr;
uint32_t g_nativeRate = 44100;
PsyX::RendererMode g_renderer = PsyX::RendererMode::Exact;
PsyX::ClipMode g_clipMode = PsyX::ClipMode::None;
PsyXAudioDither g_dither = PSYX_AUDIO_DITHER_NONE;
bool g_rendererConfigValid = true;
/* Spatial output: the core still synthesises and reverbs exactly as it does
 * for the stereo sink, but its per-voice taps are placed in a speaker field
 * by OpenAL instead of being downmixed here. Opt-in via audio_spatial. */
/* 0 off, 1 on, 2 on only if the device turns out to have surround channels
 * (an Xbox on auto: the console's own audio setting is the only layout
 * choice there, and a stereo endpoint should keep the plain stereo sink). */
int  g_spatialRequested = 0;
int  g_spatialSpeakers = 0;
bool g_spatialActive = false;

/* Protects the azimuth and master-exempt side channels shared across the main
 * thread, psyX_intr timer thread, and the spatial pump thread. Separate from
 * g_spuMutex so side-channel updates never stall on DSP rendering and work
 * safely even before InitSound() creates g_spuMutex. */
std::mutex g_sideStateMutex;

/* Emitter azimuth side-channel (PSX Q12 angle: 0 = dead ahead, positive =
 * right, 4096 = full circle). The game recovers each emitter true bearing
 * before collapsing it to an L/R balance, and hands it over here. These were
 * empty stubs, so the software SPU threw the whole thing away and the spatial
 * sink had nothing to place voices by except the L/R balance -- which only
 * spans the front arc, so nothing could ever come from behind and anything
 * near-centred collapsed into one speaker. Reported as "positional audio does
 * not work" on 5.1, 2026-10-01.
 *
 * Same claim contract as the legacy renderer: a key-on is accompanied by a
 * start-address write, and the stash is claimed there only by the thread that
 * armed it and within a short TTL. Sequencer note-ons run on another thread,
 * so they can neither steal an in-flight azimuth nor inherit an orphan. */
#define AZIMUTH_STASH_TTL_MS 100

int    g_voiceAzQ12[PsyX::kNumVoices];
int    g_voiceElQ12[PsyX::kNumVoices];
int    g_voiceAzValid[PsyX::kNumVoices];
int    s_nextAzQ12    = 0;
int    s_nextElQ12    = 0;
int    s_nextAzValid  = 0;
Uint32 s_nextAzThread = 0;
Uint32 s_nextAzMs     = 0;

/* Master-exempt key-ons (SPUCore::SetVoiceMasterExempt), armed around the PC
 * pause menu's cue. Same thread contract as the azimuth stash: a sequencer
 * note-on keyed while it is armed must stay under the game's master mute. */
int    s_keyOnExempt       = 0;
Uint32 s_keyOnExemptThread = 0;

/* Host-side XA de-click micro-fade (~2.9 ms) applied on abrupt ResetXa() and
 * SetXaPaused() transitions so skipping dialogue or toggling console pause
 * never pops, without modifying bit-exact SPUCore playback during normal audio. */
constexpr int kXaDeclickFrames44100 = 128;
double g_xaLastOutL = 0.0;
double g_xaLastOutR = 0.0;
int    g_xaFadeOutRemaining = 0;
int    g_xaFadeOutTotal = 0;
int    g_xaFadeInRemaining = 0;
int    g_xaFadeInTotal = 0;

int XaDeclickLengthForCurrentMode()
{
    if (g_renderer == PsyX::RendererMode::Exact)
        return kXaDeclickFrames44100;
    return g_renderer == PsyX::RendererMode::Reference
        ? (kXaDeclickFrames44100 * 8) : (kXaDeclickFrames44100 * 4);
}

void ResetXaDeclickLocked()
{
    g_xaLastOutL = 0.0;
    g_xaLastOutR = 0.0;
    g_xaFadeOutRemaining = 0;
    g_xaFadeOutTotal = 0;
    g_xaFadeInRemaining = 0;
    g_xaFadeInTotal = 0;
}

void TriggerXaFadeOutLocked()
{
    if (std::fabs(g_xaLastOutL) > 1.0 || std::fabs(g_xaLastOutR) > 1.0)
    {
        const int len = XaDeclickLengthForCurrentMode();
        g_xaFadeOutTotal = len;
        g_xaFadeOutRemaining = len;
    }
    g_xaFadeInRemaining = 0;
    g_xaFadeInTotal = 0;
}

void TriggerXaFadeInLocked()
{
    const int len = XaDeclickLengthForCurrentMode();
    g_xaFadeInTotal = len;
    g_xaFadeInRemaining = len;
    g_xaFadeOutRemaining = 0;
    g_xaFadeOutTotal = 0;
}

void PushXaBlockS16Locked(uint32_t frames)
{
    const size_t needed = static_cast<size_t>(frames) * 2u;
    if (g_xaScratchS16.size() < needed)
        g_xaScratchS16.resize(needed);

    uint32_t pushed = 0;
    if (g_xaFadeOutRemaining > 0)
    {
        const double invTotal = 1.0 / static_cast<double>(g_xaFadeOutTotal);
        while (pushed < frames && g_xaFadeOutRemaining > 0)
        {
            --g_xaFadeOutRemaining;
            const double scale = static_cast<double>(g_xaFadeOutRemaining) * invTotal;
            const int16_t l = static_cast<int16_t>(std::lrint(g_xaLastOutL * scale));
            const int16_t r = static_cast<int16_t>(std::lrint(g_xaLastOutR * scale));
            g_spu().PushCdStereoFrame(l, r);
            ++pushed;
        }
        if (g_xaFadeOutRemaining == 0)
            g_xaLastOutL = g_xaLastOutR = 0.0;
        if (g_xaPaused || pushed >= frames)
            return;
    }

    const uint32_t remain = frames - pushed;
    const uint32_t xaFrames = g_xa && !g_xaPaused
        ? PsyX_XAStream_Pop44100Stereo(g_xa, g_xaScratchS16.data(), remain) : 0;
    for (uint32_t i = 0; i < xaFrames; ++i)
    {
        double l = static_cast<double>(g_xaScratchS16[i * 2]);
        double r = static_cast<double>(g_xaScratchS16[i * 2 + 1]);
        if (g_xaFadeInRemaining > 0)
        {
            const double scale = 1.0 -
                static_cast<double>(g_xaFadeInRemaining) / static_cast<double>(g_xaFadeInTotal);
            l *= scale;
            r *= scale;
            --g_xaFadeInRemaining;
        }
        g_xaLastOutL = l;
        g_xaLastOutR = r;
        g_spu().PushCdStereoFrame(
            static_cast<int16_t>(std::lrint(l)),
            static_cast<int16_t>(std::lrint(r)));
    }
    if (xaFrames == 0)
        g_xaLastOutL = g_xaLastOutR = 0.0;
}

void PushXaBlockF64Locked(uint32_t frames)
{
    const size_t needed = static_cast<size_t>(frames) * 2u;
    if (g_xaScratchF64.size() < needed)
        g_xaScratchF64.resize(needed);

    uint32_t pushed = 0;
    if (g_xaFadeOutRemaining > 0)
    {
        const double invTotal = 1.0 / static_cast<double>(g_xaFadeOutTotal);
        while (pushed < frames && g_xaFadeOutRemaining > 0)
        {
            --g_xaFadeOutRemaining;
            const double scale = static_cast<double>(g_xaFadeOutRemaining) * invTotal;
            g_spu().PushCdStereoFrameDouble(g_xaLastOutL * scale, g_xaLastOutR * scale);
            ++pushed;
        }
        if (g_xaFadeOutRemaining == 0)
            g_xaLastOutL = g_xaLastOutR = 0.0;
        if (g_xaPaused || pushed >= frames)
            return;
    }

    const uint32_t remain = frames - pushed;
    const size_t xaFrames = g_referenceXa && !g_xaPaused
        ? PsyX_ReferenceXA_PullStereo(g_referenceXa, g_xaScratchF64.data(), remain) : 0;
    for (size_t i = 0; i < xaFrames; ++i)
    {
        double l = g_xaScratchF64[i * 2];
        double r = g_xaScratchF64[i * 2 + 1];
        if (g_xaFadeInRemaining > 0)
        {
            const double scale = 1.0 -
                static_cast<double>(g_xaFadeInRemaining) / static_cast<double>(g_xaFadeInTotal);
            l *= scale;
            r *= scale;
            --g_xaFadeInRemaining;
        }
        g_xaLastOutL = l;
        g_xaLastOutR = r;
        g_spu().PushCdStereoFrameDouble(l, r);
    }
    if (xaFrames == 0)
        g_xaLastOutL = g_xaLastOutR = 0.0;
}

/* Both High Precision (176.4 kHz) and Modern (352.8 kHz) renderers use the
 * high-rate rational sinc XA path in both stereo and spatial modes. */
bool UseReferenceXa()
{
    return g_renderer != PsyX::RendererMode::Exact;
}

void EnsureConfig()
{
    if (!g_audioConfigured)
    {
        PsyX_AudioDefaultConfig(&g_audioConfig);
        g_audioConfigured = true;
    }
}

/* Feeds the core the XA/CD frames a block is about to consume. The stereo
 * sink does this inline in its callback; the spatial pump has no callback of
 * its own, so it calls this first and the core mixes CD exactly as before. */
void SpatialXaPump(void*, int frames)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    if (g_renderer == PsyX::RendererMode::Exact)
    {
        PushXaBlockS16Locked(static_cast<uint32_t>(frames));
    }
    else
    {
        const uint32_t oversample =
            g_renderer == PsyX::RendererMode::Reference ? 8u : 4u;
        PushXaBlockF64Locked(static_cast<uint32_t>(frames) * oversample);
    }
    SDL_UnlockMutex(g_spuMutex);
}

/* A one-shot UI cue (the achievement chime), mixed into the finished buffer.
 *
 * Android has no OpenAL and SDL hands out a single output device, which this
 * SPU already holds, so the cue's own device was refused every time and it
 * played silent: "[UISND] SDL audio ...: Audio device already open". Mixing it
 * here needs no second device.
 *
 * Deliberately NOT the XA stream. That is what voice lines and movies use, so
 * a cue pushed through it would cut a line of dialogue short. This is its own
 * buffer, added AFTER the SPU has rendered, so no SPU state is touched and a
 * cue cannot disturb a single voice. Both render paths carry int16-scale
 * samples (PsyX_audio_convert.h quantises the doubles against the same range),
 * so one buffer serves both. Guarded by the mutex that protects every other
 * push in this file; while nothing is queued the cost is one empty() test. */
static std::vector<int16_t> g_cue;           /* interleaved stereo, cue rate */
static uint64_t             g_cuePos  = 0;   /* 32.32 fixed-point frame cursor */
static uint64_t             g_cueStep = 0;   /* cue frames per output frame */
static float                g_cueGain = 1.0f;

static inline int16_t CueMixSat(int32_t a, int32_t b)
{
    const int32_t v = a + b;
    return static_cast<int16_t>(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
}

/* Called with g_spuMutex held, by both render paths. */
template <typename T>
static void MixUiCue(T* out, uint32_t frames, bool saturate)
{
    if (g_cue.empty() || g_cueStep == 0)
        return;

    const uint64_t total = static_cast<uint64_t>(g_cue.size() / 2u) << 32;

    for (uint32_t i = 0; i < frames && g_cuePos < total; ++i)
    {
        const size_t  f = static_cast<size_t>(g_cuePos >> 32) * 2u;
        const int32_t l = static_cast<int32_t>(static_cast<float>(g_cue[f])     * g_cueGain);
        const int32_t r = static_cast<int32_t>(static_cast<float>(g_cue[f + 1]) * g_cueGain);

        if (saturate)
        {
            out[i * 2]     = static_cast<T>(CueMixSat(static_cast<int32_t>(out[i * 2]), l));
            out[i * 2 + 1] = static_cast<T>(CueMixSat(static_cast<int32_t>(out[i * 2 + 1]), r));
        }
        else
        {
            /* The packer clamps the doubles on the way out. */
            out[i * 2]     = out[i * 2]     + static_cast<T>(l);
            out[i * 2 + 1] = out[i * 2 + 1] + static_cast<T>(r);
        }
        g_cuePos += g_cueStep;
    }

    if (g_cuePos >= total)
        g_cue.clear();
}

uint32_t RenderAudio(void*, int16_t* output, uint32_t frames)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    PushXaBlockS16Locked(frames);
    g_spu().RenderFrames(output, static_cast<int>(frames));
    MixUiCue<int16_t>(output, frames, true);
    if (g_auxMix)
        g_auxMix(g_auxUser, output, frames, 44100u);
    SDL_UnlockMutex(g_spuMutex);
    return frames;
}

uint32_t RenderAudioFloat64(void*, double* output, uint32_t frames)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    PushXaBlockF64Locked(frames);
    g_spu().RenderFramesDouble(output, static_cast<int>(frames));
    MixUiCue<double>(output, frames, false);
    if (g_auxMix)
    {
        /* The doubles carry int16 scale (RenderFramesDouble copies int16 as is). */
        static std::vector<int16_t> aux;
        aux.assign(static_cast<size_t>(frames) * 2u, 0);
        g_auxMix(g_auxUser, aux.data(), frames, g_nativeRate);
        for (uint32_t i = 0; i < frames * 2u; ++i)
            output[i] += aux[i];
    }
    SDL_UnlockMutex(g_spuMutex);
    return frames;
}

PsyX::TransferMode ToTransferMode(int mode)
{
    return mode == SPU_TRANSFER_BY_IO ? PsyX::TransferMode::ManualWrite : PsyX::TransferMode::DmaWrite;
}

bool ApplyOutputAndRendererConfig()
{
    EnsureConfig();
    if (g_renderer != PsyX::RendererMode::Exact && g_requestedBitPerfect)
    {
        g_rendererConfigValid = false;
        return false;
    }
    if (g_renderer != PsyX::RendererMode::Reference && g_requestedRate == 352800)
    {
        g_rendererConfigValid = false;
        return false;
    }

    if (g_requestedRate == 0)
    {
        if (g_renderer == PsyX::RendererMode::Exact)
        {
            g_audioConfig.allowed_rate_mask = PSYX_AUDIO_RATE_44100;
            g_audioConfig.flags = 0u;
        }
        else if (g_renderer == PsyX::RendererMode::Ideal)
        {
            g_audioConfig.allowed_rate_mask =
                PSYX_AUDIO_RATE_44100 | PSYX_AUDIO_RATE_88200 | PSYX_AUDIO_RATE_176400;
            g_audioConfig.flags = PSYX_AUDIO_FLAG_ALLOW_FAMILY_RATE_EXPANSION;
        }
        else
        {
            g_audioConfig.allowed_rate_mask =
                PSYX_AUDIO_RATE_44100 | PSYX_AUDIO_RATE_88200 |
                PSYX_AUDIO_RATE_176400 | PSYX_AUDIO_RATE_352800;
            g_audioConfig.flags = PSYX_AUDIO_FLAG_ALLOW_FAMILY_RATE_EXPANSION;
        }
    }
    else
    {
        g_audioConfig.allowed_rate_mask =
            g_requestedRate == 88200 ? PSYX_AUDIO_RATE_88200 :
            g_requestedRate == 352800 ? PSYX_AUDIO_RATE_352800 :
            g_requestedRate == 176400 ? PSYX_AUDIO_RATE_176400 : PSYX_AUDIO_RATE_44100;
        g_audioConfig.flags = g_requestedRate == 44100 ? 0u :
            static_cast<uint32_t>(PSYX_AUDIO_FLAG_ALLOW_FAMILY_RATE_EXPANSION);
    }

    if (g_requestedBitPerfect)
        g_audioConfig.flags |= PSYX_AUDIO_FLAG_REQUIRE_BIT_PERFECT;

    if (g_renderer != PsyX::RendererMode::Exact)
    {
        g_audioConfig.flags |= PSYX_AUDIO_FLAG_ALLOW_FAMILY_RATE_EXPANSION |
            PSYX_AUDIO_FLAG_ALLOW_SHARED_FLOAT;
        g_audioConfig.allowed_container_mask =
            PSYX_AUDIO_CONTAINER_S16 | PSYX_AUDIO_CONTAINER_S24 |
            PSYX_AUDIO_CONTAINER_S24_IN_32 | PSYX_AUDIO_CONTAINER_S32 |
            PSYX_AUDIO_CONTAINER_F32;
    }
    else
    {
        g_audioConfig.allowed_container_mask =
            PSYX_AUDIO_CONTAINER_S16 | PSYX_AUDIO_CONTAINER_S24 |
            PSYX_AUDIO_CONTAINER_S24_IN_32 | PSYX_AUDIO_CONTAINER_S32;
    }

    g_rendererConfigValid = true;
    return true;
}
}

extern "C"
{

PSX_API_EXPORT void PsyX_SPUAL_ConfigureOutput(int backend, int mode, int rate, int bitPerfect)
{
    EnsureConfig();
    g_audioConfig.backend = static_cast<PsyXAudioBackend>(backend);
    g_audioConfig.mode = static_cast<PsyXAudioMode>(mode);
    g_requestedRate =
        (rate == 44100 || rate == 88200 || rate == 176400 || rate == 352800) ? rate : 0;
    g_requestedBitPerfect = bitPerfect != 0;
    ApplyOutputAndRendererConfig();
}

/* Spatial output opt-in, set before SpuInit. speakers mirrors
 * PsyX_SPUAL_SetOutputMode: 0 auto, 1 stereo, 2 quad, 3 5.1, 4 7.1, 5 HRTF.
 * Ignored by the legacy backend, which already has its own layout handling. */
PSX_API_EXPORT void PsyX_SPUAL_ConfigureSpatial(int enable, int speakers)
{
    g_spatialRequested = (enable >= 0 && enable <= 2) ? enable : 1;
    g_spatialSpeakers  = speakers;
}

PSX_API_EXPORT void PsyX_SPUAL_ConfigureSpatialTuning(float lfeGain, float reverbFront)
{
    PsyX_SPUSpatial_SetTuning(lfeGain, reverbFront);
}

PSX_API_EXPORT int PsyX_SPUAL_ConfigureRenderer(
    int renderer, int idealClip, int referenceClip, int referenceDither)
{
    if (renderer < 0 || renderer > 2 || idealClip < 0 || idealClip > 2 ||
        referenceClip < 0 || referenceClip > 2 ||
        referenceDither < 0 || referenceDither > 1)
    {
        g_rendererConfigValid = false;
        return 0;
    }
    const PsyX::RendererMode previousRenderer = g_renderer;
    g_renderer = static_cast<PsyX::RendererMode>(renderer);
    if (!ApplyOutputAndRendererConfig())
    {
        g_renderer = previousRenderer;
        return 0;
    }
    g_clipMode = static_cast<PsyX::ClipMode>(
        renderer == 1 ? idealClip : renderer == 2 ? referenceClip : 1);
    g_dither = referenceDither ? PSYX_AUDIO_DITHER_TPDF : PSYX_AUDIO_DITHER_NONE;
    g_spu().SetRenderer(g_renderer, g_clipMode);
    return 1;
}

/* Opens whichever output the spatial request asks for: the OpenAL placed
 * field, or the plain stereo sink. Shared by InitSound and the live layout
 * switch, which only swaps this part and leaves the SPU core running. */
static bool StartSink()
{
    g_spatialActive = false;
    if (g_spatialRequested)
    {
        PsyX_SPUSpatial_SetXaPump(SpatialXaPump, nullptr);
        if (PsyX_SPUSpatial_Start(&g_spu(), g_spuMutex, g_spatialSpeakers))
        {
            if (g_spatialRequested == 2 && !PsyX_SPUSpatial_SurroundActive())
            {
                PsyX_SPUSpatial_Stop();
                eprintinfo("[SPATIAL] auto: the device is stereo; using the stereo sink\n");
            }
            else
            {
                g_spatialActive = true;
                return true;
            }
        }
        else
        {
            /* Fall through to the ordinary stereo sink rather than losing audio. */
            eprintwarn("Spatial output unavailable; using the stereo sink\n");
        }
    }

    const uint32_t nativeRate = g_spu().GetNativeSampleRate();
    g_nativeRate = nativeRate;
    PsyXAudioResult result = g_renderer == PsyX::RendererMode::Exact
        ? PsyX_AudioStart(&g_audioConfig, RenderAudio, nullptr)
        : PsyX_AudioStartFloat64(
            &g_audioConfig, RenderAudioFloat64, nullptr, nativeRate, g_dither);
    const bool ok = result == PSYX_AUDIO_OK || result == PSYX_AUDIO_OK_FALLBACK;
    if (!ok)
    {
        eprinterr("Software SPU output failed to start (%d)\n", static_cast<int>(result));
    }
    else
    {
        PsyXAudioStatus status{};
        PsyX_AudioGetStatus(&status);
        eprintinfo("Software SPU output: backend=%d mode=%d rate=%u format=%d bit-perfect=%u\n",
                   static_cast<int>(status.active_backend), static_cast<int>(status.active_mode),
                   status.active_rate, static_cast<int>(status.active_format), status.bit_perfect);
    }
    return ok;
}

int PsyX_SPUAL_InitSound()
{
    if (g_initialized.load(std::memory_order_acquire))
        return 1;
    if (!g_rendererConfigValid)
    {
        eprinterr("Software SPU renderer configuration is unsupported\n");
        return 0;
    }

    if (!g_spuMutex)
        g_spuMutex = SDL_CreateMutex();
    if (!g_spuMutex)
        return 0;
    if (!g_xa)
        g_xa = PsyX_XAStream_Create();
    if (!g_xa)
        return 0;
    if (g_renderer != PsyX::RendererMode::Exact)
    {
        const uint32_t wantXaRate = g_spu().GetNativeSampleRate();
        if (g_referenceXa && PsyX_ReferenceXA_OutputRate(g_referenceXa) != wantXaRate)
        {
            PsyX_ReferenceXA_Destroy(g_referenceXa);
            g_referenceXa = nullptr;
        }
        if (!g_referenceXa)
        {
            g_referenceXa = PsyX_ReferenceXA_CreateForRate(wantXaRate);
            if (!g_referenceXa)
                return 0;
        }
    }
    /* Pre-size callback scratch buffers and command queue outside the real-time audio path. */
    g_xaScratchS16.resize(4096u * 2u);
    if (g_renderer != PsyX::RendererMode::Exact)
        g_xaScratchF64.resize(4096u * 2u);

    SDL_LockMutex(g_spuMutex);
    {
        std::lock_guard<std::mutex> cmdLock(g_cmdMutex);
        g_cmdQueue.clear();
        if (g_cmdQueue.capacity() < kCmdQueueReserve)
            g_cmdQueue.reserve(kCmdQueueReserve);
    }
    g_cmdDrain.clear();
    if (g_cmdDrain.capacity() < kCmdQueueReserve)
        g_cmdDrain.reserve(kCmdQueueReserve);
    g_spu().Reset();
    g_spu().SetTransferMode(PsyX::TransferMode::DmaWrite);
    PsyX_XAStream_Reset(g_xa);
    if (g_referenceXa)
        PsyX_ReferenceXA_Reset(g_referenceXa);
    g_xaPaused = false;
    ResetXaDeclickLocked();
    g_spatialActive = false;
    SDL_UnlockMutex(g_spuMutex);

    {
        std::lock_guard<std::mutex> sideLock(g_sideStateMutex);
        std::memset(g_voiceAzQ12, 0, sizeof(g_voiceAzQ12));
        std::memset(g_voiceElQ12, 0, sizeof(g_voiceElQ12));
        std::memset(g_voiceAzValid, 0, sizeof(g_voiceAzValid));
        s_nextAzQ12 = 0;
        s_nextElQ12 = 0;
        s_nextAzValid = 0;
        s_nextAzThread = 0;
        s_nextAzMs = 0;
        s_keyOnExempt = 0;
        s_keyOnExemptThread = 0;
    }

    EnsureConfig();

    const bool ok = StartSink();
    g_initialized.store(ok, std::memory_order_release);
    return ok ? 1 : 0;
}

void PsyX_SPUAL_ShutdownSound()
{
    g_initialized.store(false, std::memory_order_release);

    /* Stop the spatial pump thread BEFORE destroying g_xa / g_spuMutex so it
     * cannot lock a freed mutex or call SpatialXaPump on freed XA state. */
    PsyX_SPUSpatial_Stop();
    PsyX_SPUSpatial_SetXaPump(nullptr, nullptr);
    g_spatialActive = false;

    PsyX_AudioStop();
    if (g_spuMutex)
        SDL_LockMutex(g_spuMutex);
    ClearPendingCommandsLocked();
    ResetXaDeclickLocked();
    if (g_xa)
    {
        PsyX_XAStream_Destroy(g_xa);
        g_xa = nullptr;
    }
    if (g_referenceXa)
    {
        PsyX_ReferenceXA_Destroy(g_referenceXa);
        g_referenceXa = nullptr;
    }
    if (g_spuMutex)
    {
        SDL_UnlockMutex(g_spuMutex);
        SDL_DestroyMutex(g_spuMutex);
        g_spuMutex = nullptr;
    }
}

int PsyX_SPUAL_Alloc(int size)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    uint32_t result = g_spu().Malloc(static_cast<uint32_t>(size));
    SDL_UnlockMutex(g_spuMutex);
    return static_cast<int>(result);
}

int PsyX_SPUAL_AllocAt(u_int addr, int size)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    uint32_t result = g_spu().MallocWithStartAddr(addr, static_cast<uint32_t>(size));
    SDL_UnlockMutex(g_spuMutex);
    return static_cast<int>(result);
}

int PsyX_SPUAL_InitAlloc(int num, char*)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().InitMalloc(num, 0x1010);
    SDL_UnlockMutex(g_spuMutex);
    return 0;
}

void PsyX_SPUAL_Free(u_int addr)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().Free(addr);
    SDL_UnlockMutex(g_spuMutex);
}

u_int PsyX_SPUAL_SetTransferStartAddr(u_int addr)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    uint32_t result = g_spu().SetTransferStartAddr(addr);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

int PsyX_SPUAL_SetTransferMode(int mode)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().SetTransferMode(ToTransferMode(mode));
    SDL_UnlockMutex(g_spuMutex);
    return mode == SPU_TRANSFER_BY_IO ? SPU_TRANSFER_BY_IO : SPU_TRANSFER_BY_DMA;
}

u_int PsyX_SPUAL_Write(u_char* addr, u_int size)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    uint32_t result = g_spu().Write(addr, size);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

u_int PsyX_SPUAL_Read(u_char* addr, u_int size)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    uint32_t result = g_spu().Read(addr, size);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_SetVoiceAttr(SpuVoiceAttr* attr)
{
    if (!attr) return;

    /* Every key-on carries a start-address write; claim or clear there so a
     * reused voice can never inherit the previous sound position. */
    if (attr->mask & SPU_VOICE_WDSA)
    {
        const Uint32 tid = static_cast<Uint32>(SDL_ThreadID());
        const Uint32 now = SDL_GetTicks();
        std::lock_guard<std::mutex> sideLock(g_sideStateMutex);
        const int claim = s_nextAzValid &&
                          s_nextAzThread == tid &&
                          (Uint32)(now - s_nextAzMs) <= AZIMUTH_STASH_TTL_MS;
        for (int v = 0; v < PsyX::kNumVoices; ++v)
        {
            if (!(attr->voice & (1u << v)))
                continue;
            g_voiceAzValid[v] = claim ? 1 : 0;
            if (claim)
            {
                g_voiceAzQ12[v] = s_nextAzQ12;
                g_voiceElQ12[v] = s_nextElQ12;
            }
            else
            {
                g_voiceElQ12[v] = 0;
            }
        }
        if (claim)
            s_nextAzValid = 0;
    }

    SpuWriteCmd cmd{};
    cmd.type = SpuWriteCmd::Type::SetVoiceAttr;
    cmd.voiceAttr = *attr;
    EnqueueWriteCmd(cmd);
}

void PsyX_SPUAL_GetVoiceAttr(SpuVoiceAttr* attr)
{
    if (!attr) return;
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().GetVoiceAttr(*attr);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_SetCommonAttr(SpuCommonAttr* attr)
{
    if (!attr) return;
    SpuWriteCmd cmd{};
    cmd.type = SpuWriteCmd::Type::SetCommonAttr;
    cmd.commonAttr = *attr;
    EnqueueWriteCmd(cmd);
}

void PsyX_SPUAL_GetCommonAttr(SpuCommonAttr* attr)
{
    if (!attr) return;
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().GetCommonAttr(*attr);
    SDL_UnlockMutex(g_spuMutex);
}

int PsyX_SPUAL_SetNoiseClock(int nClock)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().SetNoiseClock(nClock);
    const int result = g_spu().GetNoiseClock();
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

int PsyX_SPUAL_GetNoiseClock(void)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    const int result = g_spu().GetNoiseClock();
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

u_int PsyX_SPUAL_SetNoiseVoice(int onOff, u_int voiceBits)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().SetVoiceNoiseMode(voiceBits, onOff != 0);
    const u_int result = g_spu().GetVoiceNoiseModeMask();
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

u_int PsyX_SPUAL_GetNoiseVoice(void)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    const u_int result = g_spu().GetVoiceNoiseModeMask();
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

u_int PsyX_SPUAL_SetPitchLFOVoice(int onOff, u_int voiceBits)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().SetVoicePitchModEnable(voiceBits, onOff != 0);
    const u_int result = g_spu().GetVoicePitchModEnableMask();
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

u_int PsyX_SPUAL_GetPitchLFOVoice(void)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    const u_int result = g_spu().GetVoicePitchModEnableMask();
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_SetKey(int onOff, u_int voiceBits)
{
    bool exempt = false;
    if (onOff == SPU_ON)
    {
        const Uint32 tid = static_cast<Uint32>(SDL_ThreadID());
        std::lock_guard<std::mutex> sideLock(g_sideStateMutex);
        exempt = s_keyOnExempt && s_keyOnExemptThread == tid;
    }
    SpuWriteCmd cmd{};
    cmd.type = SpuWriteCmd::Type::SetKey;
    cmd.onOff = onOff;
    cmd.voiceBits = voiceBits;
    cmd.exempt = exempt;
    EnqueueWriteCmd(cmd);
}

int PsyX_SPUAL_GetKeyStatus(u_int voiceBit)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    int result = g_spu().GetKeyStatus(voiceBit);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_GetAllKeysStatus(char* status)
{
    if (!status) return;
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().GetAllKeysStatus(status);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_GetVoiceVolume(int voice, short* left, short* right)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().GetVoiceVolume(voice, left, right);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_GetVoicePitch(int voice, u_short* pitch)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().GetVoicePitch(voice, pitch);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_Update() {}

PSX_API_EXPORT void PsyX_SPUAL_SetAdsrEnabled(int) {}
PSX_API_EXPORT int PsyX_SPUAL_GetAdsrEnabled(void) { return 1; }

PSX_API_EXPORT void PsyX_SPUAL_SetOutputMode(int) {}
/* The spatial sink negotiates its layout when the OpenAL context is created,
 * so a live switch closes the current sink and opens a new one with the new
 * layout. The SPU core keeps running underneath, so nothing the game has
 * playing is lost. Callers set the spatial request first (ConfigureSpatial). */
PSX_API_EXPORT int PsyX_SPUAL_ApplyOutputMode(int mode)
{
    g_spatialSpeakers = mode;
    if (!g_initialized.load(std::memory_order_acquire))
        return 1;

    if (g_spatialActive)
        PsyX_SPUSpatial_Stop();
    else
        PsyX_AudioStop();
    const bool ok = StartSink();
    g_initialized.store(ok, std::memory_order_release);
    return ok ? 1 : 0;
}

/* Report the spatial sink's measured layout rather than a hardcoded stereo.
 * These two fed the AUDIOOUT console readout, so it used to answer "stereo
 * active" even with 5.1 genuinely running -- which reads as the setting having
 * failed and was half of why the layout being ignored went unnoticed. With no
 * spatial sink the output really is the plain stereo one. */
PSX_API_EXPORT int PsyX_SPUAL_GetOutputMode(void)
{
    return PsyX_SPUSpatial_Active() ? PsyX_SPUSpatial_AchievedSpeakers() : 1;
}

PSX_API_EXPORT int PsyX_SPUAL_GetSurroundActive(void)
{
    return PsyX_SPUSpatial_Active() ? PsyX_SPUSpatial_SurroundActive() : 0;
}

PSX_API_EXPORT void PsyX_SPUAL_SetNextKeyOnBearing(int azimuthQ12, int elevationQ12)
{
    const Uint32 tid = static_cast<Uint32>(SDL_ThreadID());
    const Uint32 now = SDL_GetTicks();
    std::lock_guard<std::mutex> sideLock(g_sideStateMutex);
    s_nextAzQ12    = azimuthQ12;
    s_nextElQ12    = elevationQ12;
    s_nextAzValid  = 1;
    s_nextAzThread = tid;
    s_nextAzMs     = now;
}

PSX_API_EXPORT void PsyX_SPUAL_SetNextKeyOnAzimuth(int azimuthQ12)
{
    PsyX_SPUAL_SetNextKeyOnBearing(azimuthQ12, 0);
}

PSX_API_EXPORT void PsyX_SPUAL_ClearNextKeyOnAzimuth(void)
{
    std::lock_guard<std::mutex> sideLock(g_sideStateMutex);
    s_nextAzValid = 0;
}

PSX_API_EXPORT void PsyX_SPUAL_SetKeyOnMasterExempt(int on)
{
    const Uint32 tid = static_cast<Uint32>(SDL_ThreadID());
    std::lock_guard<std::mutex> sideLock(g_sideStateMutex);
    s_keyOnExemptThread = tid;
    s_keyOnExempt       = on ? 1 : 0;
}

PSX_API_EXPORT void PsyX_SPUAL_SetVoiceBearing(int voiceIdx, int azimuthQ12, int elevationQ12)
{
    if (voiceIdx < 0 || voiceIdx >= PsyX::kNumVoices)
        return;
    std::lock_guard<std::mutex> sideLock(g_sideStateMutex);
    g_voiceAzQ12[voiceIdx]   = azimuthQ12;
    g_voiceElQ12[voiceIdx]   = elevationQ12;
    g_voiceAzValid[voiceIdx] = 1;
}

PSX_API_EXPORT void PsyX_SPUAL_SetVoiceAzimuth(int voiceIdx, int azimuthQ12)
{
    PsyX_SPUAL_SetVoiceBearing(voiceIdx, azimuthQ12, 0);
}

/* Read by the spatial sink when it places a voice. */
int PsyX_SPUSoftware_VoiceBearing(int voiceIdx, int* azQ12, int* elQ12)
{
    if (voiceIdx < 0 || voiceIdx >= PsyX::kNumVoices)
        return 0;
    std::lock_guard<std::mutex> sideLock(g_sideStateMutex);
    if (!g_voiceAzValid[voiceIdx])
        return 0;
    if (azQ12)
        *azQ12 = g_voiceAzQ12[voiceIdx];
    if (elQ12)
        *elQ12 = g_voiceElQ12[voiceIdx];
    return 1;
}

int PsyX_SPUSoftware_VoiceAzimuth(int voiceIdx, int* azQ12)
{
    return PsyX_SPUSoftware_VoiceBearing(voiceIdx, azQ12, nullptr);
}

int PsyX_SPUAL_SetMute(int onOff)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    int result = g_spu().SetMute(onOff);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

int PsyX_SPUAL_SetReverb(int onOff)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    int previous = g_spu().GetReverbMasterEnable() ? 1 : 0;
    g_spu().SetReverbMasterEnable(onOff != 0);
    SDL_UnlockMutex(g_spuMutex);
    return previous;
}

int PsyX_SPUAL_GetReverbState()
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    int result = g_spu().GetReverbMasterEnable() ? 1 : 0;
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

u_int PsyX_SPUAL_SetReverbVoice(int onOff, u_int voiceBits)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().SetVoiceReverbSend(voiceBits, onOff != 0);
    uint32_t result = g_spu().GetVoiceReverbSendMask();
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

u_int PsyX_SPUAL_GetReverbVoice()
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    uint32_t result = g_spu().GetVoiceReverbSendMask();
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_SetReverbDepthMasked(int maskL, int maskR, short depthL, short depthR)
{
    SpuWriteCmd cmd{};
    cmd.type = SpuWriteCmd::Type::SetReverbModeParam;
    cmd.reverbAttr.mask = (maskL ? SPU_REV_DEPTHL : 0) | (maskR ? SPU_REV_DEPTHR : 0);
    cmd.reverbAttr.depth.left = depthL;
    cmd.reverbAttr.depth.right = depthR;
    EnqueueWriteCmd(cmd);
}

int PsyX_SPUAL_SetReverbMode(int mode)
{
    SpuReverbAttr current{};
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().GetReverbModeParam(current);
    int previous = current.mode;
    SpuReverbAttr attr{};
    attr.mask = SPU_REV_MODE;
    attr.mode = mode;
    g_spu().SetReverbModeParam(attr);
    SDL_UnlockMutex(g_spuMutex);
    return previous;
}

void PsyX_SPUAL_GetReverbModeParam(SpuReverbAttr* attr)
{
    if (!attr) return;
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().GetReverbModeParam(*attr);
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_SetReverbDepthScale(float) {}
float PsyX_SPUAL_GetReverbDepthScale(void) { return 1.0f; }

int PsyX_SPUAL_ClearReverbWorkArea(void)
{
    SDL_LockMutex(g_spuMutex);
    FlushPendingCommandsLocked();
    g_spu().ClearReverbWorkArea();
    SDL_UnlockMutex(g_spuMutex);
    return 0;
}

/* Queue a stereo cue, replacing any still playing: these are one-shots and a
 * second achievement should not stack on the first. Stepped against the SPU's
 * native rate, so it plays at pitch whichever renderer is selected. */
int PsyX_SPUAL_PlayUiCue(const short* samples, u_int frames, int sourceRate, float gain)
{
    if (!samples || frames == 0 || sourceRate <= 0)
        return 0;

    SDL_LockMutex(g_spuMutex);
    {
        const uint32_t native = g_spu().GetNativeSampleRate();

        g_cue.assign(samples, samples + static_cast<size_t>(frames) * 2u);
        g_cuePos  = 0;
        g_cueStep = (static_cast<uint64_t>(sourceRate) << 32) /
                    static_cast<uint64_t>(native > 0 ? native : 44100u);
        g_cueGain = (gain > 0.0f) ? gain : 1.0f;
    }
    SDL_UnlockMutex(g_spuMutex);
    return 1;
}

int PsyX_SPUAL_SetAuxMix(void (*mix)(void*, short*, u_int, u_int), void* user)
{
    if (g_spuMutex) SDL_LockMutex(g_spuMutex);
    g_auxMix  = mix;
    g_auxUser = user;
    if (g_spuMutex) SDL_UnlockMutex(g_spuMutex);
    return 1;
}

int PsyX_SPUAL_PushXaFrames(const short* samples, u_int frames, int sourceRate, int channels)
{
    if ((!g_xa && !g_referenceXa) || !samples) return 0;
    SDL_LockMutex(g_spuMutex);
    int result = UseReferenceXa()
        ? PsyX_ReferenceXA_Push(g_referenceXa, samples, frames, sourceRate, channels)
        : PsyX_XAStream_Push(g_xa, samples, frames, sourceRate, channels);
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_ResetXa(void)
{
    if (!g_xa && !g_referenceXa) return;
    SDL_LockMutex(g_spuMutex);
    PsyX_XAStream_Reset(g_xa);
    PsyX_ReferenceXA_Reset(g_referenceXa);
    g_spu().ClearCdQueue();
    TriggerXaFadeOutLocked();
    SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_FinishXa(void)
{
    if (!g_xa && !g_referenceXa) return;
    SDL_LockMutex(g_spuMutex);
    if (UseReferenceXa())
        PsyX_ReferenceXA_Finish(g_referenceXa);
    else
        PsyX_XAStream_Drain(g_xa);
    SDL_UnlockMutex(g_spuMutex);
}

int PsyX_SPUAL_IsXaDrained(void)
{
    if (!g_xa && !g_referenceXa) return 1;
    SDL_LockMutex(g_spuMutex);
    const int result = UseReferenceXa()
        ? PsyX_ReferenceXA_IsDrained(g_referenceXa)
        : PsyX_XAStream_PeekQueuedOutputFrames(g_xa) == 0;
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

void PsyX_SPUAL_SetXaMasterGain(double gain)
{
    if (g_spuMutex)
        SDL_LockMutex(g_spuMutex);
    g_spu().SetXaMasterGain(gain);
    if (g_spuMutex)
        SDL_UnlockMutex(g_spuMutex);
}

void PsyX_SPUAL_SetXaPaused(int paused)
{
    SDL_LockMutex(g_spuMutex);
    const bool nextPaused = paused != 0;
    if (nextPaused != g_xaPaused)
    {
        g_xaPaused = nextPaused;
        if (nextPaused)
            TriggerXaFadeOutLocked();
        else
            TriggerXaFadeInLocked();
    }
    SDL_UnlockMutex(g_spuMutex);
}

u_int PsyX_SPUAL_GetQueuedXaFrames(void)
{
    if (!g_xa && !g_referenceXa) return 0;
    SDL_LockMutex(g_spuMutex);
    uint32_t result;
    if (UseReferenceXa())
    {
        const size_t highRateFrames =
            PsyX_ReferenceXA_QueuedFrames(g_referenceXa);
        const size_t oversample =
            g_renderer == PsyX::RendererMode::Reference ? 8u : 4u;
        result = static_cast<uint32_t>(std::min<size_t>(
            highRateFrames / oversample, UINT32_MAX));
    }
    else
    {
        result = PsyX_XAStream_PeekQueuedOutputFrames(g_xa);
    }
    SDL_UnlockMutex(g_spuMutex);
    return result;
}

#if defined(PSYX_NO_OPENAL)
/* Normally supplied by PsyX_SPUAL.cpp, which PSYX_NO_OPENAL leaves out of the
 * build entirely. The game calls this unconditionally (bodyprog_bgm_80087EA8.c)
 * to end ambient LOOPS on a scene teardown, so on a target with no OpenAL at
 * all it has to come from the software renderer instead -- and the bug it fixes
 * (a looping bed surviving a quickload and playing forever) is not specific to
 * the AL mixer.
 *
 * NOT part of the renamed dispatch set: this name is the same on both backends,
 * so it is guarded rather than routed, exactly like g_PsyX_SfxOverride in
 * PsyX_SPUDispatch.cpp. On a desktop build PsyX_SPUAL.cpp owns the definition. */
void Pc_SpuStopLoopingVoices(void)
{
    SDL_LockMutex(g_spuMutex);
    g_spu().StopLoopingVoices();
    SDL_UnlockMutex(g_spuMutex);
}
#endif

}

#if defined(PSYX_NO_OPENAL)
/* PsyX_SPUSpatial.cpp is out of the build on a target with no OpenAL (see
   PsyCross/CMakeLists.txt): it exists to hand the software SPU to OpenAL for
   surround placement, and includes <AL/al.h> to do it.

   Its header already contracts that Start returns false when OpenAL is
   unavailable and that the caller then keeps the ordinary stereo sink, which
   is exactly what SpuInit above does -- so this is the documented path, not a
   bypass. C++ linkage deliberately: the header is not extern "C", so these
   must sit outside the block above to match its declarations. */
bool PsyX_SPUSpatial_Start(PsyX::SPUCore* core, SDL_mutex* coreMutex, int speakerMode)
{
    (void)core; (void)coreMutex; (void)speakerMode;
    return false;
}

void PsyX_SPUSpatial_Stop(void) { }
int  PsyX_SPUSpatial_Active(void) { return 0; }
int  PsyX_SPUSpatial_AchievedSpeakers(void) { return 1; }
int  PsyX_SPUSpatial_SurroundActive(void) { return 0; }

void PsyX_SPUSpatial_SetTuning(float lfeGain, float reverbFront)
{
    (void)lfeGain; (void)reverbFront;
}

void PsyX_SPUSpatial_SetXaPump(void (*pump)(void* user, int frames), void* user)
{
    (void)pump; (void)user;
}
#endif

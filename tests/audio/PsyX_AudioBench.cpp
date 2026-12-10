#include "PsyX_SPUCore.h"
#include "PsyX_ReferenceResampler.h"
#include "PsyX_ReferenceReverb.h"
#include "PsyX_ReferenceXA.h"
#include "PsyX_XAStream.h"
#include "PsyX_audio_internal.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <vector>

using namespace PsyX;
using Clock = std::chrono::steady_clock;

static double ElapsedMs(Clock::time_point t0)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

static void WriteLoopingAdpcm(uint8_t* ram, uint32_t addr, int blocks)
{
    for (int b = 0; b < blocks; ++b)
    {
        uint8_t* blk = ram + addr + b * 16;
        blk[0] = static_cast<uint8_t>((2 << 4) | 3); /* filter 2, shift 3 */
        uint8_t flags = 0;
        if (b == 0) flags |= 0x4;              /* loop start */
        if (b == blocks - 1) flags |= 0x3;     /* loop end + repeat */
        blk[1] = flags;
        for (int i = 0; i < 14; ++i)
        {
            const uint8_t lo = static_cast<uint8_t>((b * 7 + i * 3 + 1) & 0xF);
            const uint8_t hi = static_cast<uint8_t>((b * 5 + i * 11 + 2) & 0xF);
            blk[2 + i] = static_cast<uint8_t>(lo | (hi << 4));
        }
    }
}

static void Setup24Voices(SPUCore& spu)
{
    spu.Reset();
    WriteLoopingAdpcm(spu.RamData(), 0x1000, 16);
    spu.SetMasterVolume(0x3FFF, 0x3FFF);

    SpuReverbAttr rev{};
    rev.mask = SPU_REV_MODE | SPU_REV_DEPTHL | SPU_REV_DEPTHR;
    rev.mode = 1; /* Room */
    rev.depth.left = 0x4000;
    rev.depth.right = 0x4000;
    spu.SetReverbModeParam(rev);
    spu.SetReverbMasterEnable(true);

    for (int v = 0; v < kNumVoices; ++v)
    {
        SpuVoiceAttr a{};
        a.voice = SPU_VOICECH(v);
        a.mask = 0xFFFFFFFFu;
        a.addr = 0x1000;
        a.loop_addr = 0x1000;
        a.pitch = static_cast<unsigned short>(0x0C00 + v * 0x0080); /* 0.75x..1.9x */
        a.volume.left = static_cast<short>(0x1800 + (v & 3) * 0x200);
        a.volume.right = static_cast<short>(0x1800 + ((v + 2) & 3) * 0x200);
        a.volmode.left = SPU_VOICE_DIRECT16;
        a.volmode.right = SPU_VOICE_DIRECT16;
        a.a_mode = 0;
        a.ar = 0;
        a.dr = 4;
        a.sl = 12;
        a.s_mode = 0;
        a.sr = 0x7F;
        a.r_mode = 1;
        a.rr = 14;
        spu.SetVoiceAttrIndexed(v, a);
    }
    spu.SetVoiceReverbSend(0x00FFFFFFu, true);
    spu.SetKey(KeyCmd_On, 0x00FFFFFFu);
}

int main()
{
    std::printf("sizeof(SPUCore) = %zu bytes\n", sizeof(SPUCore));

    /* 1. Exact 24-voice + Room reverb: 1 second (44100 frames) */
    {
        auto spu = std::make_unique<SPUCore>();
        Setup24Voices(*spu);
        std::vector<int16_t> out(1024 * 2);
        int64_t sink = 0;
        auto t0 = Clock::now();
        for (int b = 0; b < 44; ++b)
        {
            spu->RenderFrames(out.data(), 1024);
            sink += out[0] + out[2047];
        }
        std::printf("SPUCore Exact (24v+rev, ~1.0s):       %8.2f ms  (sink=%lld)\n",
                    ElapsedMs(t0), static_cast<long long>(sink));
    }

    /* 2. Exact 24-voice (8 active / 16 genuinely idle): typical gameplay */
    {
        auto spu = std::make_unique<SPUCore>();
        Setup24Voices(*spu);
        spu->Reset();
        WriteLoopingAdpcm(spu->RamData(), 0x1000, 16);
        spu->SetMasterVolume(0x3FFF, 0x3FFF);
        SpuReverbAttr rev{};
        rev.mask = SPU_REV_MODE | SPU_REV_DEPTHL | SPU_REV_DEPTHR;
        rev.mode = 1;
        rev.depth.left = 0x4000;
        rev.depth.right = 0x4000;
        spu->SetReverbModeParam(rev);
        spu->SetReverbMasterEnable(true);
        for (int v = 0; v < 8; ++v)
        {
            SpuVoiceAttr a{};
            a.voice = SPU_VOICECH(v);
            a.mask = 0xFFFFFFFFu;
            a.addr = 0x1000;
            a.loop_addr = 0x1000;
            a.pitch = static_cast<unsigned short>(0x0C00 + v * 0x0080);
            a.volume.left = 0x1800;
            a.volume.right = 0x1800;
            a.volmode.left = SPU_VOICE_DIRECT16;
            a.volmode.right = SPU_VOICE_DIRECT16;
            a.sl = 12;
            a.sr = 0x7F;
            spu->SetVoiceAttrIndexed(v, a);
        }
        spu->SetVoiceReverbSend(0x000000FFu, true);
        spu->SetKey(KeyCmd_On, 0x000000FFu);
        std::vector<int16_t> out(1024 * 2);
        int64_t sink = 0;
        auto t0 = Clock::now();
        for (int b = 0; b < 44; ++b)
        {
            spu->RenderFrames(out.data(), 1024);
            sink += out[0] + out[2047];
        }
        std::printf("SPUCore Exact (8 active/16 idle, 1s): %8.2f ms  (sink=%lld)\n",
                    ElapsedMs(t0), static_cast<long long>(sink));
    }

    /* 3. Ideal 24-voice + IdealReverb: 0.5 second (88200 frames @ 176.4kHz) */
    {
        auto spu = std::make_unique<SPUCore>();
        Setup24Voices(*spu);
        spu->SetRenderer(RendererMode::Ideal, ClipMode::None);
        std::vector<double> out(1024 * 2);
        double sink = 0.0;
        auto t0 = Clock::now();
        for (int b = 0; b < 86; ++b)
        {
            spu->RenderFramesDouble(out.data(), 1024);
            sink += out[0] + out[2047];
        }
        std::printf("SPUCore Ideal (24v+rev, ~0.5s):       %8.2f ms  (sink=%.1f)\n",
                    ElapsedMs(t0), sink);
    }

    /* 4. ReferenceResampler WarmUpAllBanks */
    {
        auto t0 = Clock::now();
        ReferenceResampler::WarmUpAllBanks();
        std::printf("ReferenceResampler WarmUpAllBanks:    %8.2f ms\n", ElapsedMs(t0));
    }

    /* 5. Reference 24-voice + ReferenceReverb: 0.25 second (88200 frames @ 352.8kHz) */
    {
        auto spu = std::make_unique<SPUCore>();
        Setup24Voices(*spu);
        spu->SetRenderer(RendererMode::Reference, ClipMode::None);
        std::vector<double> out(1024 * 2);
        double sink = 0.0;
        auto t0 = Clock::now();
        for (int b = 0; b < 86; ++b)
        {
            spu->RenderFramesDouble(out.data(), 1024);
            sink += out[0] + out[2047];
        }
        std::printf("SPUCore Reference (24v+rev, ~0.25s):  %8.2f ms  (sink=%.1f)\n",
                    ElapsedMs(t0), sink);
    }

    /* 6. ReferenceReverb standalone: 1 second @ 352.8kHz */
    {
        PsyX_ReferenceReverb::Reverb rev;
        PsyX_ReferenceReverb::PsyQParameters p{};
        p.mode = static_cast<int>(PsyX_ReferenceReverb::PsyQMode::Room);
        p.depthLeft = 0x6000;
        p.depthRight = 0x6000;
        rev.SetPsyQParameters(p);
        rev.Reset();
        double sink = 0.0;
        auto t0 = Clock::now();
        for (int i = 0; i < 352800; ++i)
        {
            double l = 0.0, r = 0.0;
            rev.Process(i == 0 ? 1.0 : 0.0, i == 0 ? -1.0 : 0.0, &l, &r);
            sink += l + r;
        }
        std::printf("ReferenceReverb (1.0s @ 352.8kHz):    %8.2f ms  (sink=%.4f)\n",
                    ElapsedMs(t0), sink);
    }

    /* 7. ReferenceOutputDecimator (352.8kHz -> 44.1kHz, 1 second) */
    {
        ReferenceOutputDecimator dec;
        dec.Reset(3);
        double sink = 0.0;
        auto t0 = Clock::now();
        for (int i = 0; i < 352800; ++i)
        {
            double l = 0.0, r = 0.0;
            if (dec.Process(static_cast<double>(i & 255), -static_cast<double>(i & 255), &l, &r))
                sink += l + r;
        }
        std::printf("OutputDecimator 8:1 (1.0s @ 352.8k):  %8.2f ms  (sink=%.1f)\n",
                    ElapsedMs(t0), sink);
    }

    /* 8. ReferenceXA reset + 1 second pull @ 352.8kHz */
    {
        PsyX_ReferenceXA* xa = PsyX_ReferenceXA_Create();
        std::vector<int16_t> src(37800 * 2, 1234);
        std::vector<double> dst(1024 * 2);
        double sink = 0.0;
        auto t0 = Clock::now();
        for (int rep = 0; rep < 5; ++rep)
        {
            PsyX_ReferenceXA_Reset(xa);
            PsyX_ReferenceXA_Push(xa, src.data(), 37800, 37800, 2);
            PsyX_ReferenceXA_Finish(xa);
            while (size_t got = PsyX_ReferenceXA_PullStereo(xa, dst.data(), 1024))
                sink += dst[0] + dst[got * 2 - 1];
        }
        PsyX_ReferenceXA_Destroy(xa);
        std::printf("ReferenceXA (5x reset+1.0s @ 352.8k): %8.2f ms  (sink=%.1f)\n",
                    ElapsedMs(t0), sink);
    }

    return 0;
}

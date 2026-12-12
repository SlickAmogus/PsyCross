#include "PsyX_SPUCore.h"
#include "PsyX_audio_convert.h"
#include "PsyX/PsyX_public.h"

#include "PsyX_AudioTestCheck.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

using namespace PsyX;

static void WriteBlock(uint8_t* ram, uint32_t addr, int nibble)
{
    ram[addr] = 0;
    ram[addr + 1] = 7;
    const uint8_t packed = static_cast<uint8_t>((nibble & 15) | ((nibble & 15) << 4));
    for (int i = 0; i < 14; ++i)
        ram[addr + 2 + i] = packed;
}

static void ConfigureVoice(SPUCore& spu, uint16_t pitch)
{
    const uint32_t addr = 0x1000;
    WriteBlock(spu.RamData(), addr, 3);
    SpuVoiceAttr attr{};
    attr.voice = SPU_VOICECH(0);
    attr.mask = 0xFFFFFFFFu;
    attr.addr = addr;
    attr.loop_addr = addr;
    attr.pitch = pitch;
    attr.volume.left = 0x3001;
    attr.volume.right = 0x2801;
    attr.volmode.left = SPU_VOICE_DIRECT16;
    attr.volmode.right = SPU_VOICE_DIRECT16;
    spu.SetVoiceAttrIndexed(0, attr);
    spu.SetMasterVolume(0x3FFF, 0x3FFF);
    spu.SetKey(KeyCmd_OnEnvOff, SPU_VOICECH(0));
}

static void CheckStateParity(RendererMode renderer, int oversample)
{
    auto exact = std::make_unique<SPUCore>();
    auto enhanced = std::make_unique<SPUCore>();
    ConfigureVoice(*exact, 0x1235);
    ConfigureVoice(*enhanced, 0x1235);
    PSYX_TEST_CHECK(enhanced->SetRenderer(renderer, ClipMode::None));

    int16_t exactOut[32]{};
    std::vector<double> enhancedOut(static_cast<size_t>(16 * oversample) * 2u);
    exact->RenderFrames(exactOut, 16);
    enhanced->RenderFramesDouble(enhancedOut.data(), 16 * oversample);

    const SPUVoiceState& a = exact->GetVoiceState(0);
    const SPUVoiceState& b = enhanced->GetVoiceState(0);
    PSYX_TEST_CHECK(a.curAddr == b.curAddr);
    PSYX_TEST_CHECK(a.repeatAddr == b.repeatAddr);
    PSYX_TEST_CHECK(a.blockSamplePos == b.blockSamplePos);
    PSYX_TEST_CHECK(a.pitchCounter == b.pitchCounter);
    PSYX_TEST_CHECK(a.envPhase == b.envPhase);
    PSYX_TEST_CHECK(a.envLevel == b.envLevel);
    PSYX_TEST_CHECK(a.envCounter == b.envCounter);
}

static void CheckIntegratedReverb(RendererMode renderer, int oversample)
{
    auto dry = std::make_unique<SPUCore>();
    auto wet = std::make_unique<SPUCore>();
    ConfigureVoice(*dry, 0x1000);
    ConfigureVoice(*wet, 0x1000);
    dry->SetRenderer(renderer, ClipMode::None);
    wet->SetRenderer(renderer, ClipMode::None);
    wet->SetVoiceReverbSend(SPU_VOICECH(0), true);
    wet->SetReverbMasterEnable(true);
    SpuReverbAttr attr{};
    attr.mask = SPU_REV_MODE | SPU_REV_DEPTHL | SPU_REV_DEPTHR;
    attr.mode = 1;
    attr.depth.left = 0x5000;
    attr.depth.right = 0x5000;
    wet->SetReverbModeParam(attr);

    const int frames = 2048 * oversample;
    std::vector<double> dryOut(static_cast<size_t>(frames) * 2u);
    std::vector<double> wetOut(static_cast<size_t>(frames) * 2u);
    dry->RenderFramesDouble(dryOut.data(), frames);
    wet->RenderFramesDouble(wetOut.data(), frames);
    PSYX_TEST_CHECK(wet->GetEnhancedReverbEnergy() > dry->GetEnhancedReverbEnergy());

    SpuReverbAttr before{};
    wet->GetReverbModeParam(before);
    wet->ClearReverbWorkArea();
    SpuReverbAttr after{};
    wet->GetReverbModeParam(after);
    PSYX_TEST_CHECK(after.mode == before.mode);
    PSYX_TEST_CHECK(after.depth.left == before.depth.left);
    PSYX_TEST_CHECK(after.depth.right == before.depth.right);
    PSYX_TEST_CHECK(wet->GetReverbMasterEnable());
    PSYX_TEST_CHECK(wet->GetEnhancedReverbEnergy() == 0.0);
}

static void CheckLiveXaGain(RendererMode renderer)
{
    auto spu = std::make_unique<SPUCore>();
    PSYX_TEST_CHECK(spu->SetRenderer(renderer, ClipMode::None));
    spu->SetCdAudioEnable(true);
    spu->SetCdVolume(0x4000, 0x4000);
    spu->SetMasterVolume(0x3FFF, 0x3FFF);

    if (renderer == RendererMode::Reference)
    {
        spu->PushCdStereoFrameDouble(12000.0, -8000.0);
        spu->PushCdStereoFrameDouble(12000.0, -8000.0);
        double first[2]{};
        double second[2]{};
        spu->RenderFramesDouble(first, 1);
        spu->SetXaMasterGain(0.25);
        spu->RenderFramesDouble(second, 1);
        PSYX_TEST_CHECK(std::fabs(second[0] / first[0] - 0.25) < 1.0e-9);
        PSYX_TEST_CHECK(std::fabs(second[1] / first[1] - 0.25) < 1.0e-9);
    }
    else
    {
        spu->PushCdStereoFrame(12000, -8000);
        spu->PushCdStereoFrame(12000, -8000);
        int16_t first[2]{};
        int16_t second[2]{};
        spu->RenderFrames(first, 1);
        spu->SetXaMasterGain(0.25);
        spu->RenderFrames(second, 1);
        PSYX_TEST_CHECK(std::abs(second[0] * 4 - first[0]) <= 4);
        PSYX_TEST_CHECK(std::abs(second[1] * 4 - first[1]) <= 4);
    }

    int16_t cdLeft = 0;
    int16_t cdRight = 0;
    spu->GetCdVolume(&cdLeft, &cdRight);
    PSYX_TEST_CHECK(cdLeft == 0x4000 && cdRight == 0x4000);
}

int main()
{
    {
        const int16_t taps[4] = {1234, -2345, 3456, -4567};
        const uint32_t counter = 0x7F0;
        const int i = static_cast<int>((counter >> 4) & 255u);
        const int16_t* g = SPUCore::GaussTable();
        const double direct =
            (static_cast<double>(g[0x0FF - i]) * taps[3] +
             static_cast<double>(g[0x1FF - i]) * taps[2] +
             static_cast<double>(g[0x100 + i]) * taps[1] +
             static_cast<double>(g[0x000 + i]) * taps[0]) / 32768.0;
        PSYX_TEST_CHECK(SPUCore::EvaluateIdealGaussian(taps, counter) == direct);
    }

    {
        SPUCore spu;
        SpuVoiceAttr attr{};
        attr.voice = SPU_VOICECH(0);
        attr.mask = SPU_VOICE_ADSR_ADSR1 | SPU_VOICE_ADSR_ADSR2 |
                    SPU_VOICE_ADSR_AMODE;
        attr.adsr1 = 0x1234;
        attr.adsr2 = 0x5678;
        attr.a_mode = 1;
        attr.ar = 0x7F;
        attr.dr = 0xF;
        attr.sl = 0xF;
        attr.sr = 0x7F;
        attr.rr = 0x1F;
        spu.SetVoiceAttr(attr);

        SpuVoiceAttr actual{};
        actual.voice = SPU_VOICECH(0);
        spu.GetVoiceAttr(actual);
        PSYX_TEST_CHECK(actual.adsr1 == 0x9234);
        PSYX_TEST_CHECK(actual.adsr2 == 0x5678);
        PSYX_TEST_CHECK(actual.ar == 0x12);
        PSYX_TEST_CHECK(actual.dr == 0x3);
        PSYX_TEST_CHECK(actual.sl == 0x4);
        PSYX_TEST_CHECK(actual.sr == 0x59);
        PSYX_TEST_CHECK(actual.rr == 0x18);
    }

    {
        auto a = std::make_unique<SPUCore>();
        auto b = std::make_unique<SPUCore>();
        ConfigureVoice(*a, 0x1000);
        ConfigureVoice(*b, 0x1000);
        PSYX_TEST_CHECK(b->SetRenderer(RendererMode::Exact, ClipMode::Psx));
        int16_t outA[128]{};
        int16_t outB[128]{};
        a->RenderFrames(outA, 64);
        b->RenderFrames(outB, 64);
        PSYX_TEST_CHECK(std::memcmp(outA, outB, sizeof(outA)) == 0);
    }

    CheckStateParity(RendererMode::Ideal, 4);
    CheckStateParity(RendererMode::Reference, 8);
    CheckIntegratedReverb(RendererMode::Ideal, 4);
    CheckIntegratedReverb(RendererMode::Reference, 8);
    CheckLiveXaGain(RendererMode::Exact);
    CheckLiveXaGain(RendererMode::Reference);

    {
        auto ideal = std::make_unique<SPUCore>();
        ConfigureVoice(*ideal, 0x1235);
        ideal->SetRenderer(RendererMode::Ideal, ClipMode::None);
        double out[64]{};
        ideal->RenderFramesDouble(out, 32);
        bool fractional = false;
        for (double sample : out)
            fractional |= std::fabs(sample - std::round(sample)) > 1e-9;
        PSYX_TEST_CHECK(fractional);
        PSYX_TEST_CHECK(ideal->GetReferenceSincProcessCount() == 0);
    }

    {
        auto reference = std::make_unique<SPUCore>();
        ConfigureVoice(*reference, 0x3000);
        reference->SetRenderer(RendererMode::Reference, ClipMode::None);
        double out[16]{};
        reference->RenderFramesDouble(out, 8);
        PSYX_TEST_CHECK(reference->GetReferenceSincProcessCount() == 8u);
        PSYX_TEST_CHECK(reference->GetReferenceLastBandlimitBucket(0) > 0);
    }

    {
        auto reference = std::make_unique<SPUCore>();
        reference->SetRenderer(RendererMode::Reference, ClipMode::None);
        reference->SetCdAudioEnable(true);
        reference->SetCdVolume(0x7FFF, 0x7FFF);
        reference->SetMasterVolume(0x3FFF, 0x3FFF);
        reference->PushCdStereoFrameDouble(1234.5, -2345.25);
        double out[2]{};
        reference->RenderFramesDouble(out, 1);
        PSYX_TEST_CHECK(out[0] != 0.0 && out[1] != 0.0);
    }

    {
        SPUCore exact;
        SpuReverbAttr attr{};
        attr.mask = SPU_REV_MODE | SPU_REV_DEPTHL | SPU_REV_DEPTHR;
        attr.mode = 1;
        attr.depth.left = 0x3456;
        attr.depth.right = 0x2345;
        exact.SetReverbModeParam(attr);
        const PsyX_SPUReverb::Preset& preset =
            PsyX_SPUReverb::GetPreset(PsyX_SPUReverb::PresetId::Room);
        std::memset(exact.RamData() + kSpuRamSize - preset.workAreaBytes,
                    0x5A, preset.workAreaBytes);
        exact.ClearReverbWorkArea();
        for (uint32_t i = kSpuRamSize - preset.workAreaBytes;
             i < kSpuRamSize; ++i)
            PSYX_TEST_CHECK(exact.RamData()[i] == 0);
        SpuReverbAttr preserved{};
        exact.GetReverbModeParam(preserved);
        PSYX_TEST_CHECK(preserved.mode == attr.mode);
        PSYX_TEST_CHECK(preserved.depth.left == attr.depth.left);
        PSYX_TEST_CHECK(preserved.depth.right == attr.depth.right);
    }

    {
        using namespace psyx::audio;
        const StereoFrame frame{123.25, -456.75};
        uint8_t a[8]{};
        uint8_t b[8]{};
        uint64_t stateA = 12345;
        uint64_t stateB = 12345;
        packFrame(a, PackedFormat::S32, frame, true, &stateA);
        packFrame(b, PackedFormat::S32, frame, true, &stateB);
        PSYX_TEST_CHECK(std::memcmp(a, b, sizeof(a)) == 0);
        PSYX_TEST_CHECK(ReferenceOutputDecimator::StagesForOutputRate(44100) == 3);
        PSYX_TEST_CHECK(ReferenceOutputDecimator::StagesForOutputRate(48000) == -1);
    }

    /* Regression: depth-only reverb updates (BGM fade ramps) must NOT reset
     * IdealReverb's delay line address/tail. */
    {
        auto a = std::make_unique<SPUCore>();
        auto b = std::make_unique<SPUCore>();
        ConfigureVoice(*a, 0x1000);
        ConfigureVoice(*b, 0x1000);
        a->SetRenderer(RendererMode::Ideal, ClipMode::None);
        b->SetRenderer(RendererMode::Ideal, ClipMode::None);
        a->SetVoiceReverbSend(SPU_VOICECH(0), true);
        b->SetVoiceReverbSend(SPU_VOICECH(0), true);
        a->SetReverbMasterEnable(true);
        b->SetReverbMasterEnable(true);
        SpuReverbAttr init{};
        init.mask = SPU_REV_MODE | SPU_REV_DEPTHL | SPU_REV_DEPTHR;
        init.mode = 1;
        init.depth.left = 0x5000;
        init.depth.right = 0x5000;
        a->SetReverbModeParam(init);
        b->SetReverbModeParam(init);

        std::vector<double> outA(512 * 4 * 2);
        std::vector<double> outB(512 * 4 * 2);
        a->RenderFramesDouble(outA.data(), 512 * 4);
        b->RenderFramesDouble(outB.data(), 512 * 4);

        /* Re-write the exact same depth without SPU_REV_MODE on b: output must
         * remain bit-identical to a (delay pointer was NOT reset). */
        SpuReverbAttr depthOnly{};
        depthOnly.mask = SPU_REV_DEPTHL | SPU_REV_DEPTHR;
        depthOnly.depth.left = 0x5000;
        depthOnly.depth.right = 0x5000;
        b->SetReverbModeParam(depthOnly);

        a->RenderFramesDouble(outA.data(), 512 * 4);
        b->RenderFramesDouble(outB.data(), 512 * 4);
        PSYX_TEST_CHECK(std::memcmp(outA.data(), outB.data(), outA.size() * sizeof(double)) == 0);
    }

    /* Regression: loose SFX overrides must feed ReferenceResampler in Modern mode. */
    {
        static const short kOverridePcm[64] = {
            10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000,
            10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000,
            10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000,
            10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000,
            10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000,
            10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000,
            10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000,
            10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000
        };
        g_PsyX_SfxOverride = [](int addr, const short** pcm, int* count, int* rate) -> int {
            if (addr == 0x1000)
            {
                *pcm = kOverridePcm;
                *count = 64;
                *rate = 44100;
                return 1;
            }
            return 0;
        };

        auto reference = std::make_unique<SPUCore>();
        reference->SetRenderer(RendererMode::Reference, ClipMode::None);
        WriteBlock(reference->RamData(), 0x1000, 0); /* silent original ADPCM */
        SpuVoiceAttr attr{};
        attr.voice = SPU_VOICECH(0);
        attr.mask = 0xFFFFFFFFu;
        attr.addr = 0x1000;
        attr.loop_addr = 0x1000;
        attr.pitch = 0x1000;
        attr.volume.left = 0x3FFF;
        attr.volume.right = 0x3FFF;
        attr.volmode.left = SPU_VOICE_DIRECT16;
        attr.volmode.right = SPU_VOICE_DIRECT16;
        reference->SetVoiceAttrIndexed(0, attr);
        reference->SetMasterVolume(0x3FFF, 0x3FFF);
        reference->SetKey(KeyCmd_OnEnvOff, SPU_VOICECH(0));

        std::vector<double> out(32 * 8 * 2, 0.0);
        reference->RenderFramesDouble(out.data(), 32 * 8);
        g_PsyX_SfxOverride = nullptr;

        double maxAbs = 0.0;
        for (double s : out)
            maxAbs = std::max(maxAbs, std::fabs(s));
        PSYX_TEST_CHECK(maxAbs > 1000.0);
    }

    /* Spatial float split-tap rendering across Exact, Ideal, and Reference:
     * verify dry voice, wet reverb, high-rate CD/XA, and mute silencing. */
    for (RendererMode mode : { RendererMode::Exact, RendererMode::Ideal, RendererMode::Reference })
    {
        auto spu = std::make_unique<SPUCore>();
        ConfigureVoice(*spu, 0x1000);
        spu->SetRenderer(mode, ClipMode::None);
        spu->SetVoiceReverbSend(SPU_VOICECH(0), true);
        spu->SetReverbMasterEnable(true);
        SpuReverbAttr rev{};
        rev.mask = SPU_REV_MODE | SPU_REV_DEPTHL | SPU_REV_DEPTHR;
        rev.mode = 1;
        rev.depth.left = 0x5000;
        rev.depth.right = 0x5000;
        spu->SetReverbModeParam(rev);
        spu->SetCdAudioEnable(true);
        spu->SetCdVolume(0x7FFF, 0x7FFF);

        const int kBlock = 512;
        const int oversample = mode == RendererMode::Reference ? 8 :
                               mode == RendererMode::Ideal ? 4 : 1;
        std::vector<float> voiceBuf(kBlock, 0.0f);
        std::vector<float> wetBuf(kBlock * 2, 0.0f);
        std::vector<float> cdBuf(kBlock * 2, 0.0f);
        SPUCore::SplitOutputFloat split{};
        split.voiceMono[0] = voiceBuf.data();
        split.wetLR = wetBuf.data();
        split.cdLR = cdBuf.data();

        /* Render ~139 ms (12x 512 frames) so Room reverb delay lines (~112 ms)
         * and half-band decimators produce measurable wet reflections. */
        for (int b = 0; b < 12; ++b)
        {
            if (mode == RendererMode::Exact)
            {
                for (int i = 0; i < kBlock; ++i)
                    spu->PushCdStereoFrame(8000, -8000);
            }
            else
            {
                for (int i = 0; i < kBlock * oversample; ++i)
                    spu->PushCdStereoFrameDouble(8000.0, -8000.0);
            }
            spu->RenderFramesSplitFloat(kBlock, &split);
        }

        float maxVoice = 0.0f, maxWet = 0.0f, maxCd = 0.0f;
        for (float s : voiceBuf) maxVoice = std::max(maxVoice, std::fabs(s));
        for (float s : wetBuf)   maxWet   = std::max(maxWet,   std::fabs(s));
        for (float s : cdBuf)    maxCd    = std::max(maxCd,    std::fabs(s));
        PSYX_TEST_CHECK(maxVoice > 500.0f);
        PSYX_TEST_CHECK(maxWet > 1.0f);
        PSYX_TEST_CHECK(maxCd > 2000.0f);
        PSYX_TEST_CHECK(split.masterL != 0 && split.masterR != 0);

        /* Mute must silence voice taps after decimator flush. */
        spu->SetMute(SPU_ON);
        spu->RenderFramesSplitFloat(kBlock, &split);
        float maxMuted = 0.0f;
        for (int i = 96; i < kBlock; ++i)
            maxMuted = std::max(maxMuted, std::fabs(voiceBuf[static_cast<size_t>(i)]));
        PSYX_TEST_CHECK(maxMuted == 0.0f);
    }

    std::puts("All enhanced SPU integration tests passed.");
    return 0;
}

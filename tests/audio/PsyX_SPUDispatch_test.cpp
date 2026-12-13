#include "audio/PsyX_SPUAL_ext.h"
#include "PsyX_AudioTestCheck.h"

static int g_legacyInit;
static int g_softwareInit;
static int g_softwareRenderer = -1;
static int g_legacyAdsr = -1;
static int g_noiseClock = 0;
static u_int g_noiseMask = 0;
static u_int g_pmonMask = 0;

extern "C"
{

int PsyX_SPULegacy_InitSound() { ++g_legacyInit; return 1; }
int PsyX_SPUSoftware_InitSound() { ++g_softwareInit; return 1; }
void PsyX_SPULegacy_ShutdownSound() {}
void PsyX_SPUSoftware_ShutdownSound() {}

#define BACKEND_PAIR_RETURN(type, name, params, args, value) \
	type PsyX_SPULegacy_##name params { return value; } \
	type PsyX_SPUSoftware_##name params { return value; }
#define BACKEND_PAIR_VOID(name, params, args) \
	void PsyX_SPULegacy_##name params {} \
	void PsyX_SPUSoftware_##name params {}

BACKEND_PAIR_RETURN(int, Alloc, (int), (), 0)
BACKEND_PAIR_RETURN(int, InitAlloc, (int, char*), (), 0)
BACKEND_PAIR_VOID(Free, (u_int), ())
BACKEND_PAIR_RETURN(u_int, Write, (u_char*, u_int), (), 0)
BACKEND_PAIR_RETURN(u_int, Read, (u_char*, u_int), (), 0)
BACKEND_PAIR_RETURN(u_int, SetTransferStartAddr, (u_int), (), 0)
BACKEND_PAIR_VOID(GetVoiceVolume, (int, short*, short*), ())
BACKEND_PAIR_VOID(GetVoicePitch, (int, u_short*), ())
BACKEND_PAIR_VOID(SetVoiceAttr, (SpuVoiceAttr*), ())
BACKEND_PAIR_VOID(GetVoiceAttr, (SpuVoiceAttr*), ())
BACKEND_PAIR_VOID(SetKey, (int, u_int), ())
BACKEND_PAIR_VOID(Update, (), ())
void PsyX_SPULegacy_SetAdsrEnabled(int on) { g_legacyAdsr = on; }
void PsyX_SPUSoftware_SetAdsrEnabled(int) {}
BACKEND_PAIR_RETURN(int, GetAdsrEnabled, (), (), 1)
BACKEND_PAIR_VOID(SetOutputMode, (int), ())
BACKEND_PAIR_RETURN(int, ApplyOutputMode, (int), (), 0)
BACKEND_PAIR_RETURN(int, GetOutputMode, (), (), 1)
BACKEND_PAIR_RETURN(int, GetSurroundActive, (), (), 0)
BACKEND_PAIR_VOID(SetNextKeyOnAzimuth, (int), ())
BACKEND_PAIR_VOID(SetNextKeyOnBearing, (int, int), ())
BACKEND_PAIR_VOID(ClearNextKeyOnAzimuth, (), ())
BACKEND_PAIR_VOID(SetVoiceAzimuth, (int, int), ())
BACKEND_PAIR_VOID(SetVoiceBearing, (int, int, int), ())
BACKEND_PAIR_RETURN(int, GetKeyStatus, (u_int), (), 0)
BACKEND_PAIR_VOID(GetAllKeysStatus, (char*), ())
BACKEND_PAIR_RETURN(int, SetMute, (int), (), 0)
BACKEND_PAIR_RETURN(int, SetReverb, (int), (), 0)
BACKEND_PAIR_RETURN(int, GetReverbState, (), (), 0)
BACKEND_PAIR_RETURN(u_int, SetReverbVoice, (int, u_int), (), 0)
BACKEND_PAIR_RETURN(u_int, GetReverbVoice, (), (), 0)
BACKEND_PAIR_VOID(SetReverbDepthMasked, (int, int, short, short), ())
BACKEND_PAIR_RETURN(int, SetReverbMode, (int), (), 0)
BACKEND_PAIR_VOID(SetReverbDepthScale, (float), ())
BACKEND_PAIR_RETURN(float, GetReverbDepthScale, (), (), 1.0f)

#undef BACKEND_PAIR_VOID
#undef BACKEND_PAIR_RETURN

int PsyX_SPUSoftware_AllocAt(u_int, int) { return 0; }
int PsyX_SPUSoftware_SetTransferMode(int mode) { return mode; }
void PsyX_SPUSoftware_SetCommonAttr(SpuCommonAttr*) {}
void PsyX_SPUSoftware_GetCommonAttr(SpuCommonAttr*) {}
int PsyX_SPUSoftware_SetNoiseClock(int c) { g_noiseClock = c; return g_noiseClock; }
int PsyX_SPUSoftware_GetNoiseClock() { return g_noiseClock; }
u_int PsyX_SPUSoftware_SetNoiseVoice(int onOff, u_int bits)
{
	if (onOff) g_noiseMask |= bits; else g_noiseMask &= ~bits;
	return g_noiseMask;
}
u_int PsyX_SPUSoftware_GetNoiseVoice() { return g_noiseMask; }
u_int PsyX_SPUSoftware_SetPitchLFOVoice(int onOff, u_int bits)
{
	if (onOff) g_pmonMask |= bits; else g_pmonMask &= ~bits;
	return g_pmonMask;
}
u_int PsyX_SPUSoftware_GetPitchLFOVoice() { return g_pmonMask; }
void PsyX_SPUSoftware_GetReverbModeParam(SpuReverbAttr*) {}
int PsyX_SPUSoftware_ClearReverbWorkArea() { return 0; }
void PsyX_SPUSoftware_ConfigureOutput(int, int, int, int) {}
static float g_spatialLfe = -1.0f;
static float g_spatialReverbFront = -1.0f;
void PsyX_SPUSoftware_ConfigureSpatial(int, int) {}
void PsyX_SPUSoftware_ConfigureSpatialTuning(float lfe, float revFront)
{
	g_spatialLfe = lfe;
	g_spatialReverbFront = revFront;
}
void PsyX_SPUSoftware_SetKeyOnMasterExempt(int) {}
int PsyX_SPUSoftware_ConfigureRenderer(int renderer, int, int, int)
{
	g_softwareRenderer = renderer;
	return 1;
}
int PsyX_SPUSoftware_PushXaFrames(const short*, u_int, int, int) { return 17; }
void PsyX_SPUSoftware_ResetXa() {}
void PsyX_SPUSoftware_FinishXa() {}
int PsyX_SPUSoftware_IsXaDrained() { return 0; }
void PsyX_SPUSoftware_SetXaMasterGain(double) {}
void PsyX_SPUSoftware_SetXaPaused(int) {}
u_int PsyX_SPUSoftware_GetQueuedXaFrames() { return 23; }

}

int main()
{
	PSYX_TEST_CHECK(PsyX_SPUAL_InitSound() == 1);
	PSYX_TEST_CHECK(g_legacyInit == 1 && g_softwareInit == 0);
	PSYX_TEST_CHECK(PsyX_SPUAL_ConfigureRenderer(1, 0, 0, 0) == 0);
	PsyX_SPUAL_ShutdownSound();

	PSYX_TEST_CHECK(PsyX_SPUAL_ConfigureRenderer(4, 0, 0, 0) == 0);
	PSYX_TEST_CHECK(PsyX_SPUAL_ConfigureRenderer(1, 0, 0, 0) == 1);
	PSYX_TEST_CHECK(g_softwareRenderer == 0);
	PSYX_TEST_CHECK(PsyX_SPUAL_InitSound() == 1);
	PSYX_TEST_CHECK(g_softwareInit == 1);
	PsyX_SPUAL_ShutdownSound();

	PSYX_TEST_CHECK(PsyX_SPUAL_ConfigureRenderer(0, 0, 0, 0) == 1);
	PsyX_SPUAL_SetAdsrEnabled(7);
	PSYX_TEST_CHECK(g_legacyAdsr == 7);
	PSYX_TEST_CHECK(PsyX_SPUAL_SetNoiseClock(0x15) == 0);
	PSYX_TEST_CHECK(PsyX_SPUAL_SetNoiseVoice(1, 0x05) == 0);
	PSYX_TEST_CHECK(PsyX_SPUAL_SetPitchLFOVoice(1, 0x0A) == 0);
	short sample = 0;
	PSYX_TEST_CHECK(PsyX_SPUAL_PushXaFrames(&sample, 1, 37800, 1) == 0);
	PSYX_TEST_CHECK(PsyX_SPUAL_IsXaDrained() == 1);

	PSYX_TEST_CHECK(PsyX_SPUAL_ConfigureRenderer(3, 0, 0, 0) == 1);
	PSYX_TEST_CHECK(g_softwareRenderer == 2);
	PSYX_TEST_CHECK(PsyX_SPUAL_SetNoiseClock(0x15) == 0x15);
	PSYX_TEST_CHECK(PsyX_SPUAL_GetNoiseClock() == 0x15);
	PSYX_TEST_CHECK(PsyX_SPUAL_SetNoiseVoice(1, 0x05) == 0x05);
	PSYX_TEST_CHECK(PsyX_SPUAL_GetNoiseVoice() == 0x05);
	PSYX_TEST_CHECK(PsyX_SPUAL_SetNoiseVoice(0, 0x01) == 0x04);
	PSYX_TEST_CHECK(PsyX_SPUAL_SetPitchLFOVoice(1, 0x0A) == 0x0A);
	PSYX_TEST_CHECK(PsyX_SPUAL_GetPitchLFOVoice() == 0x0A);
	PSYX_TEST_CHECK(PsyX_SPUAL_SetPitchLFOVoice(0, 0x02) == 0x08);
	PSYX_TEST_CHECK(PsyX_SPUAL_PushXaFrames(&sample, 1, 37800, 1) == 17);
	PSYX_TEST_CHECK(PsyX_SPUAL_GetQueuedXaFrames() == 23);
	PsyX_SPUAL_ConfigureSpatialTuning(0.75f, 0.35f);
	PSYX_TEST_CHECK(g_spatialLfe == 0.75f && g_spatialReverbFront == 0.35f);
	PsyX_SPUAL_SetNextKeyOnBearing(512, 256);
	PsyX_SPUAL_SetVoiceBearing(0, -512, -256);
	return 0;
}

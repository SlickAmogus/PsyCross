#ifndef PSYX_SPUAL_EXT_H
#define PSYX_SPUAL_EXT_H

#include "PsyX_SPUAL.h"

#if defined(_LANGUAGE_C_PLUS_PLUS)||defined(__cplusplus)||defined(c_plusplus)
extern "C" {
#endif

extern int PsyX_SPUAL_AllocAt(u_int addr, int size);
extern int PsyX_SPUAL_SetTransferMode(int mode);
extern void PsyX_SPUAL_SetCommonAttr(SpuCommonAttr* psxAttrib);
extern void PsyX_SPUAL_GetCommonAttr(SpuCommonAttr* psxAttrib);
extern int PsyX_SPUAL_SetNoiseClock(int nClock);
extern int PsyX_SPUAL_GetNoiseClock(void);
extern u_int PsyX_SPUAL_SetNoiseVoice(int onOff, u_int voiceBits);
extern u_int PsyX_SPUAL_GetNoiseVoice(void);
extern u_int PsyX_SPUAL_SetPitchLFOVoice(int onOff, u_int voiceBits);
extern u_int PsyX_SPUAL_GetPitchLFOVoice(void);
extern void PsyX_SPUAL_GetReverbModeParam(SpuReverbAttr* attr);
extern int PsyX_SPUAL_ClearReverbWorkArea(void);

extern void PsyX_SPUAL_ConfigureOutput(int backend, int mode, int rate, int bitPerfect);
extern int PsyX_SPUAL_ConfigureRenderer(
	int renderer, int highPrecisionClip, int modernClip, int modernDither);

/* Spatial output (software backend only): run the core through OpenAL
 * placement instead of taking its stereo downmix. */
extern void PsyX_SPUAL_ConfigureSpatial(int enable, int speakers);
extern void PsyX_SPUAL_ConfigureSpatialTuning(float lfeGain, float reverbFront);

/* Software backend only: while on, key-ons from the calling thread are mixed
 * after the master volume, so they are heard while master is held at 0. The
 * legacy backend never applies master volume, so it has nothing to exempt. */
extern void PsyX_SPUAL_SetKeyOnMasterExempt(int on);

extern int PsyX_SPUAL_PushXaFrames(
	const short* samples, u_int frames, int sourceRate, int channels);
extern void PsyX_SPUAL_ResetXa(void);
extern void PsyX_SPUAL_FinishXa(void);
extern int PsyX_SPUAL_IsXaDrained(void);
extern void PsyX_SPUAL_SetXaMasterGain(double gain);
extern void PsyX_SPUAL_SetXaPaused(int paused);
extern u_int PsyX_SPUAL_GetQueuedXaFrames(void);
extern int PsyX_SPUAL_SetAuxMix(void (*mix)(void*, short*, u_int, u_int), void* user);
extern int PsyX_SPUAL_PlayUiCue(const short* samples, u_int frames, int sourceRate, float gain);

#if defined(_LANGUAGE_C_PLUS_PLUS)||defined(__cplusplus)||defined(c_plusplus)
}
#endif

#endif

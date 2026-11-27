#ifndef PSYX_RT_H
#define PSYX_RT_H

/* Hardware ray tracing beside the OpenGL renderer.
 *
 * OpenGL has no ray tracing, and the translated backends hide their device, so
 * this owns a small Vulkan device of its own (KHR acceleration structure + ray
 * query, no vendor extension) on the same GPU as the GL context. The two share
 * images through GL_EXT_memory_object: GL rasterizes receiver positions into
 * one, Vulkan traces shadow rays and filters the result into the other, and the
 * lit shaders sample that as the flashlight's shadow term.
 *
 * Available only on the native OpenGL backend, on a driver with the interop
 * extensions and a GPU that traces rays. Everywhere else PsyX_RT_Init fails
 * with a reason and the shadow map stays in use. */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PsyXRtParams
{
	float lightPos[3];   /* view space: where shadow rays end */
	float lensRadius;    /* 0 = hard shadows */
	float conePos[3];    /* view space: apex of the lit cone */
	float outerCos;
	float coneDir[3];
	float range;
	int   spp;
	int   blurRadius;
	float bias;
	float biasRel;
	float lightNear;     /* casters nearer the light than this are ignored, like the shadow map's near plane */
} PsyXRtParams;

#define PSYX_RT_PRIM_UNTEXTURED 1u
#define PSYX_RT_PRIM_SEMI       2u

/* The GL context must be current. Returns 1 when ray tracing is usable. Safe to
 * call again after a failure: it fails fast with the same reason. */
int         PsyX_RT_Init(void* (*glGetProc)(const char* name));
const char* PsyX_RT_Status(void);
void        PsyX_RT_Shutdown(void);

/* (Re)creates the shared targets at the scene's render size. */
int         PsyX_RT_SetSize(int width, int height);
unsigned    PsyX_RT_GBufferTexture(void);
unsigned    PsyX_RT_MaskTexture(void);

void        PsyX_RT_BeginCasters(void);
int         PsyX_RT_CasterCount(void);
void        PsyX_RT_AddCaster(const float* p0, const float* p1, const float* p2,
                              const float* uv6, unsigned pageClut, unsigned flags);

/* Traces the frame's casters against the G-buffer GL has finished drawing and
 * leaves the filtered result in the mask texture. vram is the 1024x512 PSX
 * VRAM the casters' cut-out texels are read from. Returns 0 on failure, after
 * which ray tracing reports itself unavailable. */
int         PsyX_RT_Trace(const PsyXRtParams* params, const unsigned short* vram);

#ifdef __cplusplus
}
#endif

#endif

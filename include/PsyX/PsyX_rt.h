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
	int   shadows;       /* trace the flashlight's shadow rays */
	int   reflections;   /* trace mirror rays from tagged receivers */
	int   flashlightOn;  /* what a mirror shows is lit by the flashlight */
	int   lampOn;        /* a mirror shows the flashlight's own lamp */
	int   classicStyle;
	int   waveClut;      /* water in view: its clut word + 0x10000; its mirror rays ripple */
	int   aoSamples;     /* ambient occlusion rays per pixel, 0 = none */
	float aoRadius;      /* how far they look, view units */
	int   pointLight;    /* the light shines every way (a flame), not in a cone */
	float innerCos;
	float flColor[3];
	float fogColor[3];
	float fogStrength;
	float reflectReach;  /* how far a mirror ray looks, view units */
	/* View space to the traced image's pixels: x = proj[0] * vx / vz + proj[1],
	 * y = proj[2] * vy / vz + proj[3], GL rows (bottom up). projValid 0 = unknown. */
	float proj[4];
	int   projValid;
	int   denoise;       /* blend shadows and occlusion with the frames before */
	int   gi;            /* trace the flashlight's light bouncing off what it lights */
	int   giSamples;     /* bounce rays per pixel */
	float giReach;       /* how far a bounce ray looks, view units */
	float giStrength;    /* the bounce light's scale, applied before the renderer reads it */
} PsyXRtParams;

/* One triangle of the static world, beside its three positions. Colours are
 * r | g << 8 | b << 16 | fog << 24 per vertex, fog 0..127. */
typedef struct PsyXRtWorldPrim
{
	float    uv[6];
	unsigned pageClut;
	unsigned flags;
	unsigned rgbFog[3];
} PsyXRtWorldPrim;

#define PSYX_RT_PRIM_UNTEXTURED 1u
#define PSYX_RT_PRIM_SEMI       2u
#define PSYX_RT_PRIM_NOSHADOW   4u   /* shown in mirrors, casts nothing */
#define PSYX_RT_PRIM_ATLAS      8u   /* its UVs are texels of the atlas, not of VRAM */
#define PSYX_RT_PRIM_CHARA      16u  /* a character the lit shaders light per pixel: its vertex colours are not its light */
#define PSYX_RT_PRIM_GLOW       32u  /* drawn additive: a mirror adds it over what lies behind it */
#define PSYX_RT_PRIM_GLOW_QUARTER 64u /* additive at a quarter of the source */

/* The atlas holds the textures that have no texels in PSX VRAM (replacement
 * and pool textures), one square cell each, so the tracer can read them. */
#define PSYX_RT_ATLAS_SIZE      4096
#define PSYX_RT_ATLAS_CELL      256

/* The GL context must be current. Returns 1 when ray tracing is usable. Safe to
 * call again after a failure: it fails fast with the same reason. */
int         PsyX_RT_Init(void* (*glGetProc)(const char* name));
const char* PsyX_RT_Status(void);
void        PsyX_RT_Shutdown(void);
/* Whether this GPU can trace rays, without starting the tracer: loads Vulkan,
 * looks at the devices and lets go again. With glGetProc the current GL
 * context is asked for the interop extensions too (native GL only); NULL asks
 * Vulkan alone. Asked once; the answer is kept. */
int         PsyX_RT_Probe(void* (*glGetProc)(const char* name));

/* (Re)creates the shared targets at the scene's render size. */
int         PsyX_RT_SetSize(int width, int height);
unsigned    PsyX_RT_GBufferTexture(void);
unsigned    PsyX_RT_MaskTexture(void);
/* The flashlight's bounce light at each pixel (rgb), when traced. */
unsigned    PsyX_RT_GiTexture(void);
/* The atlas as a GL texture the renderer draws cells into; created on first
 * call, 0 when it cannot be. */
unsigned    PsyX_RT_AtlasTexture(void);

void        PsyX_RT_BeginCasters(void);
int         PsyX_RT_CasterCount(void);
/* The world's vertical axis in view space, as the static world was last
 * placed. 0 = not known yet. */
int         PsyX_RT_ViewUp(float up[3]);
void        PsyX_RT_AddCaster(const float* p0, const float* p1, const float* p2,
                              const float* uv6, unsigned pageClut, unsigned flags, const unsigned* rgbFog3);

/* The static world: every triangle of the loaded map cells in world space
 * (9 floats each), handed over when the set changes, and the transform that
 * takes it to this frame's view space (3x4, row major). Mirror rays see it;
 * shadow rays do not. A count of 0 removes it. */
int         PsyX_RT_SetWorld(const float* positions, const PsyXRtWorldPrim* prims, int count);
void        PsyX_RT_SetWorldToView(const float* m12);
int         PsyX_RT_WorldTriangles(void);
/* The static world carries no lighting of its own; a mirror shows it at this
 * vertex colour (0..1, 0.5 = the texture as authored), which the renderer
 * takes from the surfaces the frame did draw. */
void        PsyX_RT_SetWorldAmbient(const float* rgb);

/* Traces the frame's casters against the G-buffer GL has finished drawing and
 * leaves the result in the mask texture (rgb reflected colour, a visibility). vram is the 1024x512 PSX
 * VRAM the casters' cut-out texels are read from. Returns 0 on failure, after
 * which ray tracing reports itself unavailable. */
int         PsyX_RT_Trace(const PsyXRtParams* params, const unsigned short* vram);

#ifdef __cplusplus
}
#endif

#endif

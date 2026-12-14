/* Volumetric fog: a grid of fog around the player that the wind moves and the
 * bodies in the scene push aside, and that every 3D surface is fogged through.
 *
 * The grid is world-anchored and wraps: a texel holds the world cell whose
 * index equals its own modulo the grid size, so following the player costs
 * nothing but refilling the cells that came into range. It lives in two
 * RGBA16F 3D textures (velocity in metres per second, density), one read and
 * one written each frame, updated by a fragment pass one slice at a time.
 * Texture axes are world X, Z, Y, so the slices are heights.
 *
 * The lit world shaders march from the camera to their own fragment through
 * the grid (GPU_LIT_TAIL): extinction dims what is behind the fog, the fog's
 * own light is the map's fog colour plus the flashlight's beam where the beam
 * crosses it. Native OpenGL only; elsewhere nothing here runs. */

#include "PsyX/PsyX_public.h"
#include "PsyX/PsyX_render.h"
#include "PsyX/PsyX_backend.h"
#include "../platform.h"
#include "PsyX_volfog_post.h"

#include <math.h>
#include <string.h>

int   g_PsyX_VolFog        = 0;
float g_PsyX_VolFogDensity = 1.0f;
int   g_PsyX_VolFogTakeover = 0;
/* The setting itself (g_PsyX_VolFog follows the place as well): on OpenGL ES
 * it decides whether the scene draws into the internal target, whose depth
 * the fog pass reads, and that must not flip at every door. */
int   g_PsyX_VolFogSetting = 0;

/* OpenGL ES 3.0 (WebGL 2, phones) has everything the fog uses; the half-float
 * render target is checked at run time (GR_VolFogEsCapable). */
#if defined(RENDERER_OGL) || (defined(OGLES_VERSION) && OGLES_VERSION == 3)

extern float g_PsyX_FogColor[3];
extern int   g_PsyX_RtLampOn;
extern float g_PsyX_FlashlightPos[3];
extern float g_PsyX_FlashlightDir[3];
extern float g_PsyX_FlashlightColor[3];
extern float g_PsyX_FlashlightInnerCos;
extern float g_PsyX_FlashlightOuterCos;
extern float g_PsyX_FlashlightRange;
extern float g_PsyX_FlashlightSize;
extern float g_PsyX_FlashlightIntensity;
extern int   g_PsyX_UsePerPixelFlashlight;
extern int   g_PsyX_FlashlightActive;
extern int   g_PsyX_FlashlightPoint;
extern float g_PsyX_FlashlightPointRange;

void GR_VolFogShadowInfo(unsigned* tex, const float** matrix, float* bias);

extern ShaderID  g_PreviousShader;
extern TextureID g_lastBoundTexture;
extern int       g_PreviousBlendMode;
extern int       g_PreviousDepthMode;
extern int       g_PreviousStencilMode;
extern int       g_PreviousScissorState;

/* Quarter-metre cells: fine enough that a pair of legs moves the mist they
 * stand in, not a block of it. 32 m across, 8 m high. */
#define VF_NX    128  /* world X */
#define VF_NZ    128  /* world Z */
#define VF_NY    32   /* height */
#define VF_CELL  0.25f /* metres */
#define VF_NOISE_N 64 /* the detail noise's tile, texels a side */
#define VF_UNIT  7    /* texture unit the lit shaders read the grid on */
#define VF_SHADOW_UNIT 10 /* and the flashlight's shadow map, for the beam */
#define VF_GROUND_UNIT 11 /* the ground map, read by the simulation only */
/* How far a fragment marches, in view units (1/256 m): the grid reaches 20 m
 * each way from the player and fades out over its outer quarter. */
#define VF_MARCH (30.0f * 256.0f)
/* The fog's own light where the map fogs to black: a dim, cool grey, the
 * same everywhere, so a dark room reads as one full of dust rather than
 * empty. Lighting only the thick parts made them glow like smoke. */
#define VF_NIGHT_R    0.075f
#define VF_NIGHT_G    0.080f
#define VF_NIGHT_B    0.095f
/* Extinction a metre at density 1. The haze runs 0.35 up high to 0.6 at the
 * floor, so about a third of the light is lost over 4 m, two thirds over 10 m:
 * close and heavy, while Harry and what is near him stay clear. */
#define VF_EXTINCTION 0.35f
/* The lamp's strength in the fog. */
#define VF_POST_BEAM  1.5f

static GLuint   s_tex[2];
static GLuint   s_fbo;
static GLuint   s_vao;
static ShaderID s_prog = (ShaderID)-1;
static int      s_failed;
static int      s_cur;          /* the texture holding this frame's fog */
static int      s_haveFrame;    /* PsyX_VolFog_Frame since the last simulate */
static int      s_active;       /* the grid was stepped this frame */
static int      s_post;         /* drawn as a pass over the finished world, not by the lit shaders */
static GLuint   s_noiseTex;
static int      s_shadowOk;     /* the shadow map was drawn this frame for the beam */
static int      s_frame;
static int      s_serial;       /* bumped whenever the lit shaders' fog uniforms change */
static float    s_org[3], s_orgPrev[3];
static int      s_orgValid;
static float    s_time;

static float          s_viewToWorld[12];
static float          s_center[3];
static float          s_dt;
static PsyXVolFogBody s_bodies[PSYX_VOLFOG_MAX_BODIES];
static int            s_bodyCount;

static GLuint s_groundTex;
static float  s_ground[PSYX_VOLFOG_GROUND_N * PSYX_VOLFOG_GROUND_N];
static float  s_groundCell;
static int    s_groundDirty, s_groundOn;

static GLint s_locGround, s_locGroundOn;
static GLint s_locPrev, s_locN, s_locSlice, s_locOrg, s_locOrgPrev, s_locCell, s_locT, s_locWind,
             s_locBA, s_locBB, s_locBodies;

static const char* s_simSrc =
	"varying vec2 v_uv;\n"
	"#ifdef VERTEX\n"
	"void main() {\n"
	"	vec2 p = vec2(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0);\n"
	"	v_uv = (p + 1.0) * 0.5;\n"
	"	gl_Position = vec4(p, 0.0, 1.0);\n"
	"}\n"
	"#else\n"
	"#ifdef GL_ES\n"
	"precision highp sampler3D;\n"
	"#endif\n"
	"uniform sampler3D u_prev;\n"
	"uniform vec3 u_n;\n"        /* grid size, texture order (x, z, y) */
	"uniform float u_slice;\n"
	"uniform vec3 u_org;\n"      /* the grid's first world cell, texture order */
	"uniform vec3 u_orgPrev;\n"
	"uniform float u_cell;\n"
	"uniform vec4 u_t;\n"        /* dt, time, density, ground height where there is no ground map */
	"uniform vec3 u_wind;\n"
	"uniform vec4 u_bA[16];\n"   /* feet xyz, radius */
	"uniform vec4 u_bB[16];\n"   /* velocity xyz, height */
	"uniform int u_bodies;\n"
	"uniform sampler2D u_ground;\n"
	"uniform float u_groundOn;\n" /* 1 / the ground map's size in metres, 0 without one */
	"float Hash(vec3 p) {\n"
	"	p = fract(p * 0.3183099 + 0.1);\n"
	"	p *= 17.0;\n"
	"	return fract(p.x * p.y * p.z * (p.x + p.y + p.z));\n"
	"}\n"
	"float Noise(vec3 x) {\n"
	"	vec3 i = floor(x);\n"
	"	vec3 f = fract(x);\n"
	"	f = f * f * (3.0 - 2.0 * f);\n"
	"	return mix(mix(mix(Hash(i), Hash(i + vec3(1.0, 0.0, 0.0)), f.x),\n"
	"	               mix(Hash(i + vec3(0.0, 1.0, 0.0)), Hash(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),\n"
	"	           mix(mix(Hash(i + vec3(0.0, 0.0, 1.0)), Hash(i + vec3(1.0, 0.0, 1.0)), f.x),\n"
	"	               mix(Hash(i + vec3(0.0, 1.0, 1.0)), Hash(i + vec3(1.0, 1.0, 1.0)), f.x), f.y), f.z);\n"
	"}\n"
	/* What a cell settles back to: an even haze filling the air, a little heavier toward the floor, with only broad, slow unevenness (banks with their own shape read as smoke and came and went as they drifted by); none below the floor, which inside a solid block would stand as a wall of fog at its sides. */
	"float Base(vec3 w) {\n"
	"	float g = (u_groundOn > 0.0) ? textureLod(u_ground, w.xz * u_groundOn, 0.0).r : u_t.w;\n"
	"	float h = max(w.y - g, 0.0);\n"
	"	float n = Noise(w * 0.12 - u_wind * (u_t.y * 0.05));\n"
	"	return u_t.z * (0.35 + 0.25 * exp(-h / 1.2)) * (0.85 + 0.3 * n) * smoothstep(g - 1.0, g - 0.25, w.y);\n"
	"}\n"
	"vec3 Tc(vec3 w) { return vec3(w.x, w.z, w.y) / (u_n * u_cell); }\n"
	"void main() {\n"
	"	vec3 idx = vec3(floor(gl_FragCoord.xy), u_slice);\n"
	"	vec3 cn = u_org + mod(idx - u_org, u_n);\n"
	"	vec3 cp = u_orgPrev + mod(idx - u_orgPrev, u_n);\n"
	"	vec3 w = (vec3(cn.x, cn.z, cn.y) + 0.5) * u_cell;\n"
	"	float dt = u_t.x;\n"
	"	float base = Base(w);\n"
	"	vec3 v = u_wind;\n"
	"	float d = base;\n"
	"	if (all(equal(cn, cp))) {\n"
	"		vec3 cur = textureLod(u_prev, Tc(w), 0.0).rgb;\n"
	"		vec4 a = textureLod(u_prev, Tc(w - cur * dt), 0.0);\n"
	"		v = mix(a.rgb, u_wind, 1.0 - exp(-dt / 0.8));\n"
	"		d = a.a + (base - a.a) * (1.0 - exp(-dt / 6.0));\n"
	"	}\n"
	/* A body clears the fog it moves through and drags it along: the faster it
	 * goes, the more it clears and the further it throws the fog to its sides.
	 * Rates per second, scaled by speed: a body standing still clears nothing,
	 * so the mist settles back round its feet (a standing hollow left Harry
	 * always ringed by bare floor). The drag reaches past the body, which is
	 * what leaves a wake. */
	"	for (int i = 0; i < 16; i++) {\n"
	"		if (i >= u_bodies) break;\n"
	"		vec3 f = u_bA[i].xyz;\n"
	"		float r = u_bA[i].w;\n"
	"		vec3 c = vec3(f.x, clamp(w.y, f.y + r * 0.5, f.y + max(u_bB[i].w - r * 0.5, r * 0.5)), f.z);\n"
	"		vec3 dv = w - c;\n"
	"		float dist = length(dv);\n"
	"		float sp = length(u_bB[i].xyz);\n"
	/* The body's own radius, but never under a cell's reach: a 0.3 m body
	 * between cell centres would touch none of them and clear nothing. */
	"		float rc = max(r, u_cell * 0.8);\n"
	"		float kd = smoothstep(rc * 1.2, rc * 0.6, dist);\n"
	/* What is cleared is the body's own width; the air it moves reaches a
	 * little further, so the fog beside it stirs without being emptied. A
	 * walking body empties what it passes through (a body crosses a cell in
	 * about half a second at a walk), so the path it leaves stands open. */
	"		float kv = clamp(1.0 - dist / (rc * 2.5), 0.0, 1.0);\n"
	"		float go = clamp(sp / 0.6, 0.0, 1.0);\n"
	"		if (kd > 0.0)\n"
	"			d *= exp(-dt * kd * 30.0 * go);\n"
	/* What it clears is not lost: it bunches up just outside the body, ahead
	 * and to the sides, and the push carries it off, so the fog is seen to
	 * be shoved aside, not only to vanish. */
	"		float kr = clamp(1.0 - abs(dist - rc * 1.6) / (rc * 0.6), 0.0, 1.0);\n"
	"		if (kr > 0.0)\n"
	"			d = min(d + dt * kr * go * base * 2.5, base * 1.8);\n"
	"		if (kv > 0.0) {\n"
	"			vec3 rad = (dist > 0.001) ? dv / dist : vec3(0.0);\n"
	"			rad.y *= 0.3;\n"
	/* Outward only. Air drawn back in behind the body refilled its path in a
	 * tenth of a second at a run, so no path was ever seen. */
	"			vec3 push = u_bB[i].xyz * 0.15 + rad * sp * 1.2;\n"
	"			v = mix(v, push, 1.0 - exp(-dt * kv * kv * 4.0));\n"
	"		}\n"
	"	}\n"
	"	float vl = length(v);\n"
	"	if (vl > 6.0) v *= 6.0 / vl;\n"
	"	fragColor = vec4(v, max(d, 0.0));\n"
	"}\n"
	"#endif\n";

/* Desktop GL renders to RGBA16F always; OpenGL ES 3.0 (ANGLE, WebGL 2)
 * only with one of these extensions, which every D3D11-class GPU offers. */
int GR_VolFogEsCapable(void)
{
	static int s_caps = -1;

	if (!g_grIsGLES)
		return 1;
	if (s_caps < 0)
	{
		GLint n = 0;

		s_caps = 0;
		glGetIntegerv(GL_NUM_EXTENSIONS, &n);
		for (GLint i = 0; i < n && !s_caps; i++)
		{
			const char* e = (const char*)glGetStringi(GL_EXTENSIONS, (GLuint)i);

			if (e && (strcmp(e, "GL_EXT_color_buffer_half_float") == 0 || strcmp(e, "GL_EXT_color_buffer_float") == 0))
				s_caps = 1;
		}
		eprintf("[VOLFOG] OpenGL ES: half-float render targets %s\n", s_caps ? "available" : "missing, fog off");
	}
	return s_caps;
}

int PsyX_VolFog_Supported(void)
{
	return GR_VolFogEsCapable() && !s_failed;
}

extern "C" void PsyX_VolFog_Frame(const float viewToWorld[12], const float center[3], float dt,
                                  const PsyXVolFogBody* bodies, int count)
{
	if (count > PSYX_VOLFOG_MAX_BODIES)
		count = PSYX_VOLFOG_MAX_BODIES;
	memcpy(s_viewToWorld, viewToWorld, sizeof(s_viewToWorld));
	memcpy(s_center, center, sizeof(s_center));
	s_dt = (dt < 0.0f) ? 0.0f : ((dt > 0.1f) ? 0.1f : dt);
	if (count > 0)
		memcpy(s_bodies, bodies, sizeof(PsyXVolFogBody) * count);
	s_bodyCount = count;
	s_haveFrame = 1;
}

/* Everything written so far is dropped: the next step starts every cell from
 * the settled fog (a room change, the fog coming back on). */
extern "C" void PsyX_VolFog_Reset(void)
{
	s_orgValid = 0;
}

extern "C" void PsyX_VolFog_Ground(const float* heights, float cell)
{
	if (!heights || cell <= 0.0f)
	{
		s_groundOn = 0;
		return;
	}
	memcpy(s_ground, heights, sizeof(s_ground));
	s_groundCell  = cell;
	s_groundDirty = 1;
	s_groundOn    = 1;
}

static float VF_Lattice(int x, int y, int z, int period)
{
	unsigned h;

	x &= period - 1;
	y &= period - 1;
	z &= period - 1;
	h = (unsigned)x * 73856093u ^ (unsigned)y * 19349663u ^ (unsigned)z * 83492791u ^ (unsigned)period * 2654435761u;
	h ^= h >> 13;
	h *= 0x5bd1e995u;
	h ^= h >> 15;
	return (float)(h & 0xFFFF) / 65535.0f;
}

static float VF_ValueNoise(float x, float y, float z, int period)
{
	const int   ix = (int)floorf(x), iy = (int)floorf(y), iz = (int)floorf(z);
	float       fx = x - ix, fy = y - iy, fz = z - iz, r[2][2];
	int         j, k;

	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);
	fz = fz * fz * (3.0f - 2.0f * fz);
	for (k = 0; k < 2; k++)
		for (j = 0; j < 2; j++)
		{
			const float a = VF_Lattice(ix, iy + j, iz + k, period), b = VF_Lattice(ix + 1, iy + j, iz + k, period);
			r[k][j] = a + (b - a) * fx;
		}
	return (r[0][0] + (r[0][1] - r[0][0]) * fy) * (1.0f - fz) + (r[1][0] + (r[1][1] - r[1][0]) * fy) * fz;
}

static void VF_BuildNoise(unsigned char* out)
{
	int x, y, z;

	for (z = 0; z < VF_NOISE_N; z++)
		for (y = 0; y < VF_NOISE_N; y++)
			for (x = 0; x < VF_NOISE_N; x++)
			{
				/* Periods 8, 16, 32 lattice cells over the 64-texel tile, so
				 * every octave wraps with it. */
				float v = 0.0f, amp = 0.5f, sum = 0.0f;
				int   period;

				for (period = 8; period <= 32; period *= 2)
				{
					const float s = (float)period / VF_NOISE_N;
					v   += amp * VF_ValueNoise(x * s, y * s, z * s, period);
					sum += amp;
					amp *= 0.55f;
				}
				v /= sum;
				/* Stretch the middle out: fBm piles up around 0.5. */
				v = (v - 0.5f) * 2.2f + 0.5f;
				out[(z * VF_NOISE_N + y) * VF_NOISE_N + x] = (unsigned char)(v < 0.0f ? 0 : (v > 1.0f ? 255 : (int)(v * 255.0f + 0.5f)));
			}
}

static int VF_Init(void)
{
	int i;

	if (s_prog != (ShaderID)-1)
		return 1;
	if (s_failed)
		return 0;

	s_prog = GR_Shader_Compile(s_simSrc);
	if (s_prog == (ShaderID)-1 || s_prog == 0)
	{
		s_failed = 1;
		eprintf("[VOLFOG] the fog shader did not build: volumetric fog off\n");
		return 0;
	}
	s_locPrev    = glGetUniformLocation(s_prog, "u_prev");
	s_locN       = glGetUniformLocation(s_prog, "u_n");
	s_locSlice   = glGetUniformLocation(s_prog, "u_slice");
	s_locOrg     = glGetUniformLocation(s_prog, "u_org");
	s_locOrgPrev = glGetUniformLocation(s_prog, "u_orgPrev");
	s_locCell    = glGetUniformLocation(s_prog, "u_cell");
	s_locT       = glGetUniformLocation(s_prog, "u_t");
	s_locWind    = glGetUniformLocation(s_prog, "u_wind");
	s_locBA      = glGetUniformLocation(s_prog, "u_bA");
	s_locBB      = glGetUniformLocation(s_prog, "u_bB");
	s_locBodies  = glGetUniformLocation(s_prog, "u_bodies");
	s_locGround  = glGetUniformLocation(s_prog, "u_ground");
	s_locGroundOn = glGetUniformLocation(s_prog, "u_groundOn");

	glGenTextures(2, s_tex);
	for (i = 0; i < 2; i++)
	{
		glBindTexture(GL_TEXTURE_3D, s_tex[i]);
		glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA16F, VF_NX, VF_NZ, VF_NY, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
	}
	glBindTexture(GL_TEXTURE_3D, 0);
	glGenTextures(1, &s_groundTex);
	glBindTexture(GL_TEXTURE_2D, s_groundTex);
	/* GLES filters 32-bit float textures only with an extension; 16-bit is
	 * filterable everywhere and plenty for ground heights. */
	glTexImage2D(GL_TEXTURE_2D, 0, g_grIsGLES ? GL_R16F : GL_R32F, PSYX_VOLFOG_GROUND_N, PSYX_VOLFOG_GROUND_N, 0, GL_RED, GL_FLOAT, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glBindTexture(GL_TEXTURE_2D, 0);
	{
		/* Detail for the pass over the world: tiling value-noise fBm, finer
		 * than the grid, so the mist reads as wisps rather than 25 cm blocks. */
		static unsigned char noise[VF_NOISE_N * VF_NOISE_N * VF_NOISE_N];
		VF_BuildNoise(noise);
		glGenTextures(1, &s_noiseTex);
		glBindTexture(GL_TEXTURE_3D, s_noiseTex);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexImage3D(GL_TEXTURE_3D, 0, GL_R8, VF_NOISE_N, VF_NOISE_N, VF_NOISE_N, 0, GL_RED, GL_UNSIGNED_BYTE, noise);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
		glBindTexture(GL_TEXTURE_3D, 0);
	}
	glGenFramebuffers(1, &s_fbo);
	glGenVertexArrays(1, &s_vao);
	eprintf("[VOLFOG] grid %dx%dx%d cells of %.2f m\n", VF_NX, VF_NZ, VF_NY, VF_CELL);
	return 1;
}

/* The fog's shader is built at start-up when the fog is on, so the first
 * frame of play does not wait on the driver for it. */
extern "C" void PsyX_VolFog_WarmUp(void)
{
	if (PsyX_VolFog_Supported())
		VF_Init();
}

/* Before the frame's draws: one step of the fog, then the grid on its unit. */
void GR_VolFogSimulate(void)
{
	GLint prevFbo = 0, prevVp[4];
	float org[3], n[3] = { (float)VF_NX, (float)VF_NZ, (float)VF_NY };
	float bA[PSYX_VOLFOG_MAX_BODIES * 4], bB[PSYX_VOLFOG_MAX_BODIES * 4];
	float wind[3] = { 0.35f, 0.0f, 0.2f };
	int   i, z, dst;

	s_frame++;
	s_serial++;
	if (!g_PsyX_VolFog || !PsyX_VolFog_Supported() || !s_haveFrame)
	{
		s_active = 0;
		return;
	}
	/* With metric depth the fog is one pass over the finished world: every
	 * pixel once, the empty air in front of the sky included. Without it the
	 * lit shaders fog their own fragments, as before. */
	{
		extern int GR_VolFogPostCapable(void);
		s_post = GR_VolFogPostCapable();
	}
	s_haveFrame = 0;
	s_shadowOk  = 0;
	if (!VF_Init())
	{
		s_active = 0;
		return;
	}

	/* The grid's first cell, texture order (x, z, y), so the player sits in
	 * its middle. */
	org[0] = floorf(s_center[0] / VF_CELL) - VF_NX / 2;
	org[1] = floorf(s_center[2] / VF_CELL) - VF_NZ / 2;
	org[2] = floorf(s_center[1] / VF_CELL) - VF_NY / 4;
	if (!s_orgValid)
	{
		/* Nothing written yet: every cell starts from the settled fog. */
		s_orgPrev[0] = org[0] + 100000.0f;
		s_orgPrev[1] = org[1];
		s_orgPrev[2] = org[2];
		s_orgValid   = 1;
	}
	memcpy(s_org, org, sizeof(org));
	s_time += s_dt;

	for (i = 0; i < s_bodyCount; i++)
	{
		bA[i * 4 + 0] = s_bodies[i].pos[0];
		bA[i * 4 + 1] = s_bodies[i].pos[1];
		bA[i * 4 + 2] = s_bodies[i].pos[2];
		bA[i * 4 + 3] = s_bodies[i].radius;
		bB[i * 4 + 0] = s_bodies[i].vel[0];
		bB[i * 4 + 1] = s_bodies[i].vel[1];
		bB[i * 4 + 2] = s_bodies[i].vel[2];
		bB[i * 4 + 3] = s_bodies[i].height;
	}

	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
	glGetIntegerv(GL_VIEWPORT, prevVp);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_STENCIL_TEST);

	dst = 1 - s_cur;
	glUseProgram(s_prog);
	glUniform1i(s_locPrev, 0);
	glUniform3fv(s_locN, 1, n);
	glUniform3fv(s_locOrg, 1, s_org);
	glUniform3fv(s_locOrgPrev, 1, s_orgPrev);
	glUniform1f(s_locCell, VF_CELL);
	glUniform4f(s_locT, s_dt, s_time, g_PsyX_VolFogDensity, s_center[1]);
	glUniform3fv(s_locWind, 1, wind);
	if (s_bodyCount > 0)
	{
		glUniform4fv(s_locBA, s_bodyCount, bA);
		glUniform4fv(s_locBB, s_bodyCount, bB);
	}
	glUniform1i(s_locBodies, s_bodyCount);
	glUniform1i(s_locGround, VF_GROUND_UNIT);
	glUniform1f(s_locGroundOn, s_groundOn ? 1.0f / (PSYX_VOLFOG_GROUND_N * s_groundCell) : 0.0f);

	glActiveTexture(GL_TEXTURE0 + VF_GROUND_UNIT);
	glBindTexture(GL_TEXTURE_2D, s_groundTex);
	if (s_groundDirty)
	{
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, PSYX_VOLFOG_GROUND_N, PSYX_VOLFOG_GROUND_N, GL_RED, GL_FLOAT, s_ground);
		s_groundDirty = 0;
	}

	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_3D, s_tex[s_cur]);
	glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
	glViewport(0, 0, VF_NX, VF_NZ);
	glBindVertexArray(s_vao);
	for (z = 0; z < VF_NY; z++)
	{
		glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, s_tex[dst], 0, z);
		glUniform1f(s_locSlice, (float)z);
		glDrawArrays(GL_TRIANGLES, 0, 3);
	}
	glBindVertexArray(0);
	glBindTexture(GL_TEXTURE_3D, 0);
	glBindTexture(GL_TEXTURE_2D, 0);

	glActiveTexture(GL_TEXTURE0 + VF_UNIT);
	glBindTexture(GL_TEXTURE_3D, s_tex[dst]);
	glActiveTexture(GL_TEXTURE0);

	glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
	glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
	glEnable(GL_STENCIL_TEST);
	glUseProgram(0);
	/* Sentinels that match no real state, as after the shadow pass: the first
	 * split sets everything again. */
	g_PreviousShader       = (ShaderID)-1;
	g_lastBoundTexture     = (TextureID)-1;
	g_PreviousBlendMode    = -999;
	g_PreviousDepthMode    = -999;
	g_PreviousStencilMode  = -999;
	g_PreviousScissorState = -999;

	memcpy(s_orgPrev, s_org, sizeof(s_org));
	s_cur    = dst;
	s_active = 1;
}

/* The lit shaders fog their own fragments this frame. */
int GR_VolFogActive(void)
{
	return s_active && !s_post;
}

/* The grid was stepped this frame, by either path. */
int GR_VolFogRunning(void)
{
	return s_active;
}

/* The ray tracer's receiver pass sets the lit shaders up before the shadow
 * map is drawn, so the uniforms are sent again once it is. */
void GR_VolFogShadowDrawn(void)
{
	s_shadowOk = 1;
	s_serial++;
}

int GR_VolFogFrame(void)
{
	return s_frame;
}

/* The lit shaders' fog uniforms, in the order GR_VolFogLocations fills them. */
enum { VFL_ON = 0, VFL_M, VFL_C, VFL_P, VFL_COLOR, VFL_BPOS, VFL_BDIR, VFL_BCONE, VFL_SHM, VFL_BCOL, VFL_NIGHT, VFL_COUNT };

void GR_VolFogLocations(GLuint program, GLint* loc)
{
	static const char* const names[VFL_COUNT] = {
		"u_volOn", "u_volM", "u_volC", "u_volP", "u_volColor", "u_volBeamPos", "u_volBeamDir", "u_volBeamCone",
		"u_volShadowM", "u_volBeamColor", "u_volNight" };
	GLint t;
	int   i;

	for (i = 0; i < VFL_COUNT; i++)
		loc[i] = glGetUniformLocation(program, names[i]);
	t = glGetUniformLocation(program, "u_volTex");
	if (t != -1)
	{
		GLint prev = 0, st = glGetUniformLocation(program, "u_volShadowTex");
		glGetIntegerv(GL_CURRENT_PROGRAM, &prev);
		glUseProgram(program);
		glUniform1i(t, VF_UNIT);
		if (st != -1)
			glUniform1i(st, VF_SHADOW_UNIT);
		glUseProgram((GLuint)prev);
	}
}

/* view -> world metres is s_viewToWorld; world -> texture is (x, z, y) over
 * the grid's size in metres. */
static void VF_ViewToTex(float m[16])
{
	const float sx = 1.0f / (VF_NX * VF_CELL), sz = 1.0f / (VF_NZ * VF_CELL), sy = 1.0f / (VF_NY * VF_CELL);
	const float* w = s_viewToWorld;
	int          c;

	/* Column-major for glUniformMatrix4fv: m[c * 4 + r]. Rows: s = X, t = Z, r = Y. */
	for (c = 0; c < 4; c++)
	{
		m[c * 4 + 0] = w[0 * 4 + c] * sx;
		m[c * 4 + 1] = w[2 * 4 + c] * sz;
		m[c * 4 + 2] = w[1 * 4 + c] * sy;
		m[c * 4 + 3] = (c == 3) ? 1.0f : 0.0f;
	}
}

/* The lamp as the fog sees it: where it is, where it points, how wide, how
 * strong, its colour, and whether the shadow map is there to shade it. */
static void VF_Beam(float bpos[4], float bdir[4], float bcone[4], float bcol[3], float* bias)
{
	/* The match (g_PsyX_FlashlightPoint) shines every way: a cone that takes
	 * in every direction, its own short reach, its flame's colour, and no
	 * shadow map (that would take six, one a side). */
	const int   point = g_PsyX_UsePerPixelFlashlight && g_PsyX_FlashlightActive && g_PsyX_FlashlightPoint;
	const float size  = (g_PsyX_FlashlightSize > 0.0f) ? g_PsyX_FlashlightSize : 1.0f;
	float       inner = 1.0f - size * (1.0f - g_PsyX_FlashlightInnerCos);
	float       outer = 1.0f - size * (1.0f - g_PsyX_FlashlightOuterCos);
	const float lum   = (g_PsyX_FlashlightColor[0] + g_PsyX_FlashlightColor[1] + g_PsyX_FlashlightColor[2]) / 3.0f;
	int         k;

	bpos[0] = g_PsyX_FlashlightPos[0];
	bpos[1] = g_PsyX_FlashlightPos[1];
	bpos[2] = g_PsyX_FlashlightPos[2];
	bpos[3] = (g_PsyX_RtLampOn || point) ? 1.0f : 0.0f;
	/* The game's aim is in GTE units, thousands long: as given, every point in
	 * front of the lamp passed the cone test and the fog lit a half-space
	 * with a hard edge instead of a beam. */
	{
		const float dl = sqrtf(g_PsyX_FlashlightDir[0] * g_PsyX_FlashlightDir[0] + g_PsyX_FlashlightDir[1] * g_PsyX_FlashlightDir[1] +
		                       g_PsyX_FlashlightDir[2] * g_PsyX_FlashlightDir[2]);

		for (k = 0; k < 3; k++)
			bdir[k] = (dl > 0.0f) ? g_PsyX_FlashlightDir[k] / dl : ((k == 2) ? 1.0f : 0.0f);
	}
	bdir[3] =(g_PsyX_FlashlightRange > 1.0f) ? g_PsyX_FlashlightRange : 4096.0f;
	if (inner < 0.05f) inner = 0.05f;
	if (outer < 0.05f) outer = 0.05f;
	bcone[0] = inner;
	bcone[1] = outer;
	bcone[2] = 0.4f * lum * g_PsyX_FlashlightIntensity;
	bcone[3] = 0.0f;
	bcol[0] = bcol[1] = bcol[2] = 1.0f;
	*bias = 0.0f;
	if (point)
	{
		bcone[0] = -2.0f;
		bcone[1] = -3.0f;
		/* The flame lights a few metres of thin mist, not a long beam's
		 * worth: at the beam's strength it measured invisible (2026-12-05). */
		bcone[2] = 4.0f * lum;
		bdir[3]  = 0.6f * g_PsyX_FlashlightPointRange;
		for (k = 0; k < 3; k++)
			bcol[k] = (lum > 0.0f) ? g_PsyX_FlashlightColor[k] / lum : 1.0f;
	}
	else if (s_shadowOk && bpos[3] > 0.0f)
		bcone[3] = 1.0f;
}

/* Dark maps fog to black, and black fog only shows where a lamp crosses it:
 * no dust in the air, no path behind anyone. There the fog gets a dim cool
 * light of its own, fading out as the map's fog colour brightens toward
 * daytime grey. */
static void VF_Night(float n[4])
{
	const float fogLum = (g_PsyX_FogColor[0] + g_PsyX_FogColor[1] + g_PsyX_FogColor[2]) / 3.0f;
	float       w = 1.0f - (fogLum - 0.05f) / 0.15f;

	w = (w < 0.0f) ? 0.0f : ((w > 1.0f) ? 1.0f : w);
	n[0] = VF_NIGHT_R * w;
	n[1] = VF_NIGHT_G * w;
	n[2] = VF_NIGHT_B * w;
	/* Where the density threshold of the night light starts: below every
	 * density, so it lights all of the fog evenly. */
	n[3] = -2.0f;
}

static void VF_Center(float c[4])
{
	/* The grid's middle in texture coordinates, unwrapped, the way the march
	 * computes them, so a sample can tell how near the grid's edge it is. */
	c[0] = (s_org[0] + VF_NX * 0.5f) / VF_NX;
	c[1] = (s_org[1] + VF_NZ * 0.5f) / VF_NZ;
	c[2] = (s_org[2] + VF_NY * 0.5f) / VF_NY;
	c[3] = VF_MARCH;
}

void GR_VolFogUniforms(GLint* loc, int* uploadedFrame)
{
	float m[16], c[4], p[4], bpos[4], bdir[4], bcone[4], bcol[3], n[4];

	if (loc[VFL_ON] == -1 || *uploadedFrame == s_serial)
		return;
	*uploadedFrame = s_serial;
	glUniform1i(loc[VFL_ON], GR_VolFogActive());
	if (!GR_VolFogActive())
		return;

	VF_ViewToTex(m);
	VF_Center(c);
	p[0] = VF_EXTINCTION / 256.0f;
	p[2] = 0.0f;
	p[3] = 0.0f;
	VF_Beam(bpos, bdir, bcone, bcol, &p[1]);
	if (bcone[3] > 0.0f)
	{
		unsigned     tex;
		const float* sm;

		GR_VolFogShadowInfo(&tex, &sm, &p[1]);
		bcone[3] = 0.0f;
		if (tex != 0)
		{
			glActiveTexture(GL_TEXTURE0 + VF_SHADOW_UNIT);
			glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
			glActiveTexture(GL_TEXTURE0);
			if (loc[VFL_SHM] != -1)
				glUniformMatrix4fv(loc[VFL_SHM], 1, GL_FALSE, sm);
			bcone[3] = 1.0f;
		}
	}

	glUniformMatrix4fv(loc[VFL_M], 1, GL_FALSE, m);
	glUniform4fv(loc[VFL_C], 1, c);
	glUniform4fv(loc[VFL_P], 1, p);
	glUniform3fv(loc[VFL_COLOR], 1, g_PsyX_FogColor);
	if (loc[VFL_NIGHT] != -1)
	{
		VF_Night(n);
		glUniform4fv(loc[VFL_NIGHT], 1, n);
	}
	glUniform4fv(loc[VFL_BPOS], 1, bpos);
	glUniform4fv(loc[VFL_BDIR], 1, bdir);
	glUniform4fv(loc[VFL_BCONE], 1, bcone);
	if (loc[VFL_BCOL] != -1)
		glUniform3fv(loc[VFL_BCOL], 1, bcol);
}

/* With the whole town drawn by day the game's fog is thinned or gone; the
 * pass takes its place, the grid's haze carried on as far as the eye goes. */
int GR_VolFogTakeover(void)
{
	return g_PsyX_VolFogTakeover && s_active && s_post;
}

int GR_VolFogPostParams(PsyXVolFogPost* p)
{
	int k;

	if (!s_active || !s_post)
		return 0;
	memset(p, 0, sizeof(*p));
	p->gridTex  = s_tex[s_cur];
	p->noiseTex = s_noiseTex;
	VF_ViewToTex(p->viewToTex);
	for (k = 0; k < 4; k++)
	{
		p->viewToWorld[k * 4 + 0] = s_viewToWorld[0 * 4 + k];
		p->viewToWorld[k * 4 + 1] = s_viewToWorld[1 * 4 + k];
		p->viewToWorld[k * 4 + 2] = s_viewToWorld[2 * 4 + k];
		p->viewToWorld[k * 4 + 3] = (k == 3) ? 1.0f : 0.0f;
	}
	VF_Center(p->center);
	p->gridMetres[0] = VF_NX * VF_CELL;
	p->gridMetres[1] = VF_NZ * VF_CELL;
	p->gridMetres[2] = VF_NY * VF_CELL;
	p->gridMetres[3] = VF_CELL;
	p->extinction    = VF_EXTINCTION / 256.0f;
	/* The haze the grid settles to up high (Base), so the grid's edge does not show.
	 * Standing in for the game's fog, the fog's own intensity is the one control:
	 * the game's fog strength does not enter. */
	p->farExtinction = GR_VolFogTakeover() ? VF_EXTINCTION * 0.35f * g_PsyX_VolFogDensity / 256.0f : 0.0f;
	p->time          = s_time;
	memcpy(p->fogColor, g_PsyX_FogColor, sizeof(p->fogColor));
	VF_Night(p->night);
	p->wind[0] = 0.35f;
	p->wind[1] = 0.0f;
	p->wind[2] = 0.2f;
	VF_Beam(p->beamPos, p->beamDir, p->beamCone, p->beamColor, &p->shadowBias);
	/* The pass marches far more finely and through thicker mist than the
	 * lit shaders did: the lamp's share is set for it here. */
	p->beamCone[2] *= VF_POST_BEAM;
	if (p->beamCone[3] > 0.0f)
	{
		const float* sm;

		GR_VolFogShadowInfo(&p->shadowTex, &sm, &p->shadowBias);
		if (p->shadowTex != 0)
			memcpy(p->shadowM, sm, sizeof(p->shadowM));
		else
			p->beamCone[3] = 0.0f;
	}
	return 1;
}

#else /* no OpenGL 3 / ES 3 */

int PsyX_VolFog_Supported(void) { return 0; }
extern "C" void PsyX_VolFog_WarmUp(void) {}
extern "C" void PsyX_VolFog_Frame(const float viewToWorld[12], const float center[3], float dt,
                                  const PsyXVolFogBody* bodies, int count)
{
	(void)viewToWorld; (void)center; (void)dt; (void)bodies; (void)count;
}
extern "C" void PsyX_VolFog_Ground(const float* heights, float cell) { (void)heights; (void)cell; }
void GR_VolFogSimulate(void) {}
int  GR_VolFogActive(void) { return 0; }
int  GR_VolFogRunning(void) { return 0; }
int  GR_VolFogPostParams(PsyXVolFogPost* p) { (void)p; return 0; }
int  GR_VolFogTakeover(void) { return 0; }
extern "C" void PsyX_VolFog_Reset(void) {}
void GR_VolFogShadowDrawn(void) {}

#endif

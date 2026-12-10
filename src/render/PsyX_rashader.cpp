/* RetroArch shader presets (.slangp) through librashader.
 *
 * librashader is loaded at run time (librashader.dll / .so / .dylib next to
 * the exe), so a build without it still runs and falls back to the built-in
 * looks. Desktop OpenGL only: librashader has no OpenGL ES or WebGL runtime.
 *
 * GR_PostProcess hands the finished frame here as a texture; the chain draws
 * into a texture of our own, which is then copied to the screen. */

/* No PsyX_render.h: windows.h (pulled in by the loader) and the PSX headers
 * both define RECT. */
#include "../platform.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(_WIN32)
#include <winapifamily.h>
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#endif

/* WINAPI_FAMILY_PARTITION is a function-like macro only Windows defines, and
 * the preprocessor parses all of an #if even where && would stop. */
#define PSYX_RA_NOT_DESKTOP_WIN 0
#if defined(_WIN32)
#if !WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
#undef PSYX_RA_NOT_DESKTOP_WIN
#define PSYX_RA_NOT_DESKTOP_WIN 1
#endif
#endif

#if (defined(_WIN32) || defined(__APPLE__) || defined(__linux__)) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__) && !defined(__RPI__)     && !(defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)     && !PSYX_RA_NOT_DESKTOP_WIN

#include "PsyX/common/glad.h"

#define LIBRA_RUNTIME_OPENGL
#if !defined(_WIN32)
/* Windows searches the exe's folder first; dlopen with a bare name searches
 * only the system paths, so the library is opened by its full path. */
static void *RA_OpenLibrary(void);
#define _LIBRASHADER_LOAD RA_OpenLibrary()
#endif
#include "librashader/librashader_ld.h"

#if !defined(_WIN32)
static void *RA_OpenLibrary(void)
{
#if defined(__APPLE__)
	static const char *const name = "librashader.dylib";
	/* Beside the binary, or Contents/Frameworks from an app's Resources. */
	static const char *const rel[] = { "", "../Frameworks/" };
#else
	static const char *const name = "librashader.so";
	static const char *const rel[] = { "" };
#endif
	char *base = SDL_GetBasePath();
	void *lib = NULL;

	for (size_t i = 0; base && !lib && i < sizeof(rel) / sizeof(rel[0]); i++)
	{
		char path[1024];

		snprintf(path, sizeof(path), "%s%s%s", base, rel[i], name);
		lib = dlopen(path, RTLD_LAZY);
	}
	SDL_free(base);
	return lib ? lib : dlopen(name, RTLD_LAZY);
}
#endif

extern int g_grIsGLES;

static libra_instance_t        s_ra;
static int                     s_raTried = 0;
static libra_gl_filter_chain_t s_chain = NULL;
static char                    s_chainPath[512] = "";
static int                     s_chainFailed = 0;
static libra_preset_param_t   *s_params = NULL;
static int                     s_paramCount = 0;

/* Set by the game (GR_RaSetPreset / GR_RaSetParam); applied to the chain
 * whenever it is (re)built, so a preset change keeps the player's values. */
static char  s_wantPath[512] = "";
static int   s_wantLines = 0;
#define RA_MAX_OVERRIDES 64
static char  s_ovName[RA_MAX_OVERRIDES][64];
static float s_ovValue[RA_MAX_OVERRIDES];
static int   s_ovCount = 0;

static GLuint s_outTex = 0, s_outFbo = 0;
static int    s_outW = 0, s_outH = 0;
static GLuint s_inTex = 0, s_inFbo = 0;
static int    s_inW = 0, s_inH = 0;
static size_t s_frame = 0;
typedef void (APIENTRY *PFN_BindSampler)(GLuint unit, GLuint sampler);
static PFN_BindSampler s_bindSampler = NULL;

static void RA_LogError(const char *what, libra_error_t err)
{
	char *msg = NULL;

	if (err == NULL)
		return;
	if (s_ra.error_write && s_ra.error_write(err, &msg) == 0 && msg)
	{
		eprinterr("[SHADER] %s: %s\n", what, msg);
		s_ra.error_free_string(&msg);
	}
	else
		eprinterr("[SHADER] %s failed\n", what);
	s_ra.error_free(&err);
}

static int RA_Load(void)
{
	if (s_raTried)
		return s_ra.instance_loaded;
	s_raTried = 1;
	s_ra = librashader_load_instance();
	if (!s_ra.instance_loaded)
	{
		eprintf("[SHADER] librashader not found: RetroArch presets unavailable\n");
		return 0;
	}
	if (s_ra.instance_abi_version() != LIBRASHADER_CURRENT_ABI || s_ra.instance_api_version() < LIBRASHADER_CURRENT_VERSION)
	{
		eprinterr("[SHADER] librashader ABI %u / API %u does not match the game's (%u / %u)\n",
		          (unsigned)s_ra.instance_abi_version(), (unsigned)s_ra.instance_api_version(),
		          (unsigned)LIBRASHADER_CURRENT_ABI, (unsigned)LIBRASHADER_CURRENT_VERSION);
		s_ra.instance_loaded = false;
		return 0;
	}
	eprintf("[SHADER] librashader ABI %u API %u loaded\n",
	        (unsigned)s_ra.instance_abi_version(), (unsigned)s_ra.instance_api_version());
	return 1;
}

static void RA_FreeChain(void)
{
	if (s_chain)
		s_ra.gl_filter_chain_free(&s_chain);
	s_chain = NULL;
	for (int i = 0; i < s_paramCount; i++)
	{
		free((void *)s_params[i].name);
		free((void *)s_params[i].description);
	}
	free(s_params);
	s_params = NULL;
	s_paramCount = 0;
}

static int RA_BuildChain(const char *path)
{
	libra_shader_preset_t preset = NULL;
	libra_error_t err;
	filter_chain_gl_opt_t opt;

	RA_FreeChain();
	strncpy(s_chainPath, path, sizeof(s_chainPath) - 1);
	s_chainPath[sizeof(s_chainPath) - 1] = 0;
	s_chainFailed = 0;

	err = s_ra.preset_create(path, &preset);
	if (err)
	{
		RA_LogError(path, err);
		s_chainFailed = 1;
		return 0;
	}

	{
		libra_preset_param_list_t list;

		memset(&list, 0, sizeof(list));
		if (s_ra.preset_get_runtime_params(&preset, &list) == NULL && list.length > 0)
		{
			s_paramCount = (int)list.length;
			s_params = (libra_preset_param_t *)calloc(s_paramCount, sizeof(*s_params));
			memcpy(s_params, list.parameters, s_paramCount * sizeof(*s_params));
			/* name/description point into the list, which is freed below */
			for (int i = 0; i < s_paramCount; i++)
			{
				s_params[i].name = strdup(list.parameters[i].name ? list.parameters[i].name : "");
				s_params[i].description = strdup(list.parameters[i].description ? list.parameters[i].description : "");
			}
			s_ra.preset_free_runtime_params(list);
		}
	}

	memset(&opt, 0, sizeof(opt));
	opt.version = LIBRASHADER_CURRENT_VERSION;
	opt.glsl_version = 330;
	opt.use_dsa = false;

	s_bindSampler = (PFN_BindSampler)SDL_GL_GetProcAddress("glBindSampler");
	err = s_ra.gl_filter_chain_create(&preset, (libra_gl_loader_t)SDL_GL_GetProcAddress, &opt, &s_chain);
	if (preset)
		s_ra.preset_free(&preset);
	if (err)
	{
		RA_LogError(path, err);
		s_chain = NULL;
		s_chainFailed = 1;
		return 0;
	}
	for (int i = 0; i < s_ovCount; i++)
	{
		err = s_ra.gl_filter_chain_set_param(&s_chain, s_ovName[i], s_ovValue[i]);
		if (err)
			RA_LogError(s_ovName[i], err);
	}
	eprintf("[SHADER] preset %s ready, %d parameters\n", path, s_paramCount);
	return 1;
}

static void RA_EnsureTex(GLuint *tex, GLuint *fbo, int *cw, int *ch, int w, int h)
{
	if (*tex && *cw == w && *ch == h)
		return;
	if (!*tex)
	{
		glGenTextures(1, tex);
		glGenFramebuffers(1, fbo);
	}
	*cw = w;
	*ch = h;
	glBindTexture(GL_TEXTURE_2D, *tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
}

extern "C" int GR_RaWanted(void)
{
	return s_wantPath[0] != 0 && !g_grIsGLES;
}

/* Whether presets can run at all: desktop OpenGL with librashader present. */
extern "C" int GR_RaAvailable(void)
{
	return !g_grIsGLES && RA_Load();
}

/* `path` NULL or empty turns the presets off. `inputLines` > 0 shrinks the
 * frame to that many lines before the chain, for the shaders that draw one
 * scanline per source line. Clears the parameter overrides. */
extern "C" void GR_RaSetPreset(const char *path, int inputLines)
{
	if (!path)
		path = "";
	strncpy(s_wantPath, path, sizeof(s_wantPath) - 1);
	s_wantPath[sizeof(s_wantPath) - 1] = 0;
	s_wantLines = inputLines;
	/* Two looks can share a preset with different settings: start over from
	 * the preset's own values, the caller sets its own after this. */
	s_ovCount = 0;
	if (s_chain && strcmp(s_chainPath, s_wantPath) == 0)
		for (int i = 0; i < s_paramCount; i++)
		{
			libra_error_t err = s_ra.gl_filter_chain_set_param(&s_chain, s_params[i].name, s_params[i].initial);

			if (err)
				s_ra.error_free(&err);
		}
}

static GLuint RA_Run(GLuint srcTex, GLuint srcFbo, int w, int h)
{
	libra_image_gl_t in, out;
	libra_viewport_t vp;
	frame_gl_opt_t fo;
	libra_error_t err;
	GLuint inTex = srcTex;
	int inW = w, inH = h;

	if (!GR_RaWanted() || !RA_Load())
		return 0;
	if (strcmp(s_chainPath, s_wantPath) != 0)
		RA_BuildChain(s_wantPath);
	if (!s_chain || s_chainFailed)
		return 0;

	/* Fewer lines for the shaders that draw one scanline per source line:
	 * only the height shrinks, the width keeps its detail. */
	if (s_wantLines > 0 && s_wantLines < h)
	{
		inH = s_wantLines;
		RA_EnsureTex(&s_inTex, &s_inFbo, &s_inW, &s_inH, inW, inH);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, srcFbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_inFbo);
		glBlitFramebuffer(0, 0, w, h, 0, 0, inW, inH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
		inTex = s_inTex;
	}

	/* The chain samples through mipmap filters; a texture with one level and
	 * the default max level is incomplete under those and reads black. */
	glBindTexture(GL_TEXTURE_2D, srcTex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	RA_EnsureTex(&s_outTex, &s_outFbo, &s_outW, &s_outH, w, h);

	in.handle = inTex;
	in.format = GL_RGBA8;
	in.width = inW;
	in.height = inH;
	out.handle = s_outTex;
	out.format = GL_RGBA8;
	out.width = w;
	out.height = h;
	vp.x = 0.0f;
	vp.y = 0.0f;
	vp.width = w;
	vp.height = h;
	memset(&fo, 0, sizeof(fo));
	fo.version = LIBRASHADER_CURRENT_VERSION;
	fo.frame_direction = 1;
	fo.total_subframes = 1;
	fo.current_subframe = 1;
	fo.frames_per_second = 60.0f;
	fo.frametime_delta = 16;

	err = s_ra.gl_filter_chain_frame(&s_chain, s_frame++, in, out, &vp, NULL, &fo);

	if (err)
	{
		RA_LogError("frame", err);
		RA_FreeChain();
		s_chainFailed = 1;
		return 0;
	}

	return s_outTex;
}

/* Runs the preset on `srcTex` (the frame, srcFbo holds it). Returns the
 * texture holding the result, or 0 when no chain could run. The caller
 * presents it with a shader draw: the screen target may be multisampled, and
 * a blit from a single-sample texture into that is illegal. */
extern "C" GLuint GR_RaRun(GLuint srcTex, GLuint srcFbo, int w, int h)
{
	static const GLenum caps[] = { GL_FRAMEBUFFER_SRGB, GL_CULL_FACE, GL_SCISSOR_TEST, GL_BLEND, GL_DEPTH_TEST, GL_STENCIL_TEST };
	GLint  arrayBuf = 0;
	GLuint result;

	if (!GR_RaWanted())
		return 0;

	/* Only the array buffer is read back: the renderer never rebinds it, and
	 * every glGet waits for the threaded driver to catch up. The rest goes back
	 * to values the renderer either expects or re-establishes itself
	 * (GR_PostProcess drops its caches after this). */
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuf);
	for (int i = 0; i < 6; i++)
		glDisable(caps[i]);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

	result = RA_Run(srcTex, srcFbo, w, h);

	glBindVertexArray(0);
	glBindBuffer(GL_ARRAY_BUFFER, (GLuint)arrayBuf);
	glBindBuffer(GL_UNIFORM_BUFFER, 0);
	glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
	glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	/* The renderer sets filtering on its textures and never binds a sampler
	 * object, which would override that. */
	if (s_bindSampler)
		for (int i = 0; i < 16; i++)
			s_bindSampler(i, 0);
	glActiveTexture(GL_TEXTURE0);
	glUseProgram(0);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	glPixelStorei(GL_PACK_ALIGNMENT, 4);
	glEnable(GL_STENCIL_TEST);
	return result;
}

extern "C" void GR_RaParamSet(const char *name, float value)
{
	int i;

	for (i = 0; i < s_ovCount; i++)
		if (strcmp(s_ovName[i], name) == 0)
			break;
	if (i == s_ovCount)
	{
		if (s_ovCount == RA_MAX_OVERRIDES)
			return;
		strncpy(s_ovName[i], name, sizeof(s_ovName[i]) - 1);
		s_ovName[i][sizeof(s_ovName[i]) - 1] = 0;
		s_ovCount++;
	}
	s_ovValue[i] = value;
	if (s_chain)
	{
		libra_error_t err = s_ra.gl_filter_chain_set_param(&s_chain, name, value);

		if (err)
			s_ra.error_free(&err);
	}
}

/* Looks a parameter of the current preset up by name, for the menus. Returns
 * 0 while no chain is built (the preset loads on its first frame). */
extern "C" int GR_RaParamFind(const char *name, float *initial, float *mn, float *mx, float *step)
{
	for (int i = 0; i < s_paramCount && s_chain; i++)
		if (strcmp(s_params[i].name, name) == 0)
		{
			if (initial) *initial = s_params[i].initial;
			if (mn) *mn = s_params[i].minimum;
			if (mx) *mx = s_params[i].maximum;
			if (step) *step = s_params[i].step;
			return 1;
		}
	return 0;
}

#else

extern "C" int GR_RaWanted(void) { return 0; }
extern "C" int GR_RaAvailable(void) { return 0; }
extern "C" void GR_RaSetPreset(const char *, int) {}
extern "C" unsigned int GR_RaRun(unsigned int, unsigned int, int, int) { return 0; }
extern "C" void GR_RaParamSet(const char *, float) {}
extern "C" int GR_RaParamFind(const char *, float *, float *, float *, float *) { return 0; }

#endif

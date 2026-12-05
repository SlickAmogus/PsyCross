/* Volumetric fog as one pass over the finished world. Included by
 * PsyX_render.cpp, which owns the statics it reads (the scene target, the
 * world's projection), after PsyX_framegen.inc.
 *
 * The game calls PsyX_VolFog_Composite once the 3D ordering table has been
 * drawn and before the 2D one, the same point the frame generator captures
 * the world at, so the fog is part of the world layer it reprojects. For each
 * pixel the view position comes back from the depth buffer (metric with PGXP:
 * view Z over 262144), and a ray from the camera to it is marched through the
 * simulation's grid, at half resolution: 64 steps clipped to the grid's box.
 * Each step takes the grid's density times a finer detail noise carried along
 * by the grid's own flow, is lit by the map's fog colour, dimmed by the mist
 * above it (a sky that the mist itself shades), plus on dark maps the mist's
 * own night light, plus the lamp: its cone, its reach, the flashlight's shadow
 * map and a two-lobed phase function, so a beam seen end on glows and seen
 * from behind still shows. The result (light added, light let through) is
 * brought up to full size with a depth-aware filter and blended over the
 * world: the scene times what gets through plus what the fog adds.
 *
 * Texture units 12-15: it runs between the 3D and 2D tables, and the lower
 * units carry bindings the PSX and RT shaders cache across the frame.
 *
 * Without metric depth (PGXP off, or its depth buffer) this path stands down
 * and the lit shaders fog their own fragments, as before. */

#include "PsyX_volfog_post.h"

#if PSYX_HAS_POSTPROCESS

static GLuint   s_vfpDepthFBO = 0, s_vfpDepthTex = 0;
static GLuint   s_vfpHalfFBO = 0, s_vfpHalfTex = 0;
static int      s_vfpW = 0, s_vfpH = 0, s_vfpHW = 0, s_vfpHH = 0;
static ShaderID s_vfpMarch = (ShaderID)-1, s_vfpComp = (ShaderID)-1;
static int      s_vfpFailed = 0;

/* The mist's light against the map's fog colour: where mist lies thick above
 * a point it is shaded down to LO, where open to the sky lifted to HI. Over
 * 1 the open tops stand out against the background fog by day, which an
 * even fog-coloured mist never did. THICK scales the extinction, LAMP the
 * beam. */
#define VFP_SHADE_LO 0.65f
#define VFP_SHADE_HI 1.5f
#define VFP_THICK    1.8f
#define VFP_LAMP     1.8f

enum {
	VFP_ORTHO = 0, VFP_VP, VFP_PROJ, VFP_V2T, VFP_V2W, VFP_C, VFP_GM, VFP_P, VFP_FOG, VFP_NIGHT, VFP_WIND,
	VFP_BPOS, VFP_BDIR, VFP_BCONE, VFP_BCOL, VFP_SHM, VFP_TUNE, VFP_COUNT
};
static GLint s_vfpLoc[VFP_COUNT];
static GLint s_vfpCompVp, s_vfpCompHalf;

static const char* s_vfpMarchSrc =
	"varying vec2 v_uv;\n"
	"#ifdef VERTEX\n"
	"void main() {\n"
	"	vec2 p = vec2(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0);\n"
	"	v_uv = (p + 1.0) * 0.5;\n"
	"	gl_Position = vec4(p, 0.0, 1.0);\n"
	"}\n"
	"#else\n"
	"uniform sampler2D s_dep;\n"
	"uniform sampler3D u_grid;\n"
	"uniform sampler3D u_noise;\n"
	"uniform sampler2D u_shadow;\n"
	"uniform vec4 u_ortho;\n"
	"uniform vec4 u_vp;\n"
	"uniform vec3 u_proj;\n"
	"uniform mat4 u_v2t;\n"
	"uniform mat4 u_v2w;\n"
	"uniform vec4 u_c;\n"      /* grid middle (texture coords), w: march cap (view units) */
	"uniform vec4 u_gm;\n"     /* grid size in metres, texture order; w: cell */
	"uniform vec4 u_p;\n"      /* extinction per view unit, time, shadow bias, - */
	"uniform vec3 u_fog;\n"
	"uniform vec4 u_night;\n"
	"uniform vec3 u_wind;\n"
	"uniform vec4 u_bPos;\n"
	"uniform vec4 u_bDir;\n"
	"uniform vec4 u_bCone;\n"
	"uniform vec3 u_bCol;\n"
	"uniform mat4 u_shM;\n"
	"uniform vec4 u_tune;\n"
	"const float SZMAX = 262144.0;\n"
	"vec3 viewAt(vec2 uv, float z) {\n"
	"	vec2 f = (uv - u_vp.xy) / u_vp.zw;\n"
	"	float sx = mix(u_ortho.x, u_ortho.y, f.x);\n"
	"	float sy = mix(u_ortho.z, u_ortho.w, 1.0 - f.y);\n"
	"	return vec3((sx - u_proj.x) * z / u_proj.z, (sy - u_proj.y) * z / u_proj.z, z);\n"
	"}\n"
	/* Henyey-Greenstein, scaled so isotropic is 1. */
	"float HG(float c, float g) {\n"
	"	return (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * c, 1.5);\n"
	"}\n"
	"void main() {\n"
	"	vec2 f = (v_uv - u_vp.xy) / u_vp.zw;\n"
	"	if (any(lessThan(f, vec2(0.0))) || any(greaterThan(f, vec2(1.0)))) { fragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
	"	float d = texture2D(s_dep, v_uv).r;\n"
	/* Cleared depth is the sky: the ray runs on to the grid's far side. */
	"	bool sky = d > 0.9999;\n"
	"	float z = sky ? 4096.0 : max(d * SZMAX - 64.0, 1.0);\n"
	"	vec3 P = viewAt(v_uv, z);\n"
	"	float sd = sky ? 1e9 : length(P);\n"
	"	vec3 dir = normalize(P);\n"
	/* The ray against the grid's box, in texture space (unwrapped). */
	"	vec3 o = (u_v2t * vec4(0.0, 0.0, 0.0, 1.0)).xyz;\n"
	"	vec3 td = mat3(u_v2t) * dir;\n"
	"	vec3 inv = 1.0 / (abs(td) + 1e-9) * sign(td + 1e-12);\n"
	"	vec3 ta = (u_c.xyz - 0.5 - o) * inv, tb = (u_c.xyz + 0.5 - o) * inv;\n"
	"	vec3 tn = min(ta, tb), tx = max(ta, tb);\n"
	"	float t0 = max(max(tn.x, tn.y), max(tn.z, 0.0));\n"
	"	float t1 = min(min(tx.x, tx.y), min(tx.z, min(sd, u_c.w)));\n"
	"	if (t1 <= t0) { fragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
	"	const int N = 64;\n"
	"	float stp = (t1 - t0) / float(N);\n"
	/* Interleaved gradient noise: each pixel starts its steps somewhere else
	 * along the first one, which the filter on the way up then averages. */
	"	float j = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
	"	float T = 1.0;\n"
	"	vec3 S = vec3(0.0);\n"
	"	float up = 0.6 / u_gm.z;\n"
	"	for (int k = 0; k < N; k++) {\n"
	"		vec3 q = dir * (t0 + (float(k) + j) * stp);\n"
	"		vec3 tc = (u_v2t * vec4(q, 1.0)).xyz;\n"
	"		vec3 e = abs(tc - u_c.xyz);\n"
	"		float edge = smoothstep(0.5, 0.38, max(e.x, e.y)) * smoothstep(0.5, 0.42, e.z);\n"
	"		vec4 g = textureLod(u_grid, tc, 0.0);\n"
	"		if (g.a * edge < 0.002) continue;\n"
	"		vec3 w = (u_v2w * vec4(q, 1.0)).xyz;\n"
	/* Detail rides the grid's flow, so a body's push shows as the wisps
	 * moving, not only as the mist thinning. */
	"		vec3 nq = w - u_wind * (u_p.y * 0.6) - g.rgb * 0.35;\n"
	"		float n = textureLod(u_noise, nq * 0.25, 0.0).r * 0.62 + textureLod(u_noise, nq * 0.7 + vec3(0.37, 0.11, 0.73), 0.0).r * 0.38;\n"
	"		float den = g.a * edge * (0.15 + 1.9 * n * n);\n"
	"		float a = 1.0 - exp(-den * u_p.x * u_tune.z * stp);\n"
	"		float above = textureLod(u_grid, tc + vec3(0.0, 0.0, up), 0.0).a;\n"
	"		float occ = mix(u_tune.x, u_tune.y, exp(-above * 1.1));\n"
	"		vec3 L = (u_fog + u_night.rgb * smoothstep(u_night.w, u_night.w + 1.0, den)) * occ;\n"
	"		if (u_bPos.w > 0.0) {\n"
	"			vec3 lq = q - u_bPos.xyz;\n"
	"			float ld = max(length(lq), 64.0);\n"
	"			vec3 ln = lq / ld;\n"
	"			float cone = smoothstep(u_bCone.y, u_bCone.x, dot(ln, u_bDir.xyz));\n"
	"			float att = clamp(1.0 - ld / u_bDir.w, 0.0, 1.0);\n"
	"			cone *= att * att;\n"
	"			if (cone > 0.0 && u_bCone.w > 0.0) {\n"
	"				vec4 lp = u_shM * vec4(q, 1.0);\n"
	"				if (lp.w > 0.0) {\n"
	"					vec3 suv = lp.xyz / lp.w * 0.5 + 0.5;\n"
	"					if (suv.x > 0.0 && suv.x < 1.0 && suv.y > 0.0 && suv.y < 1.0 && suv.z < 1.0 && suv.z - u_p.z > textureLod(u_shadow, suv.xy, 0.0).r)\n"
	"						cone = 0.0;\n"
	"				}\n"
	"			}\n"
	"			if (cone > 0.0) {\n"
	"				float c = dot(ln, -dir);\n"
	"				L += u_bCol * (u_bCone.z * cone * (0.75 * HG(c, 0.6) + 0.25 * HG(c, -0.3)));\n"
	"			}\n"
	"		}\n"
	"		S += T * a * L;\n"
	"		T *= 1.0 - a;\n"
	"		if (T < 0.01) break;\n"
	"	}\n"
	"	fragColor = vec4(S, T);\n"
	"}\n"
	"#endif\n";

/* Up to full size: the four half-size texels around a pixel, each weighed by
 * how close the depth it was marched to is to this pixel's own, so the fog of
 * a near leg does not bleed onto the floor behind it. */
static const char* s_vfpCompSrc =
	"varying vec2 v_uv;\n"
	"#ifdef VERTEX\n"
	"void main() {\n"
	"	vec2 p = vec2(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0);\n"
	"	v_uv = (p + 1.0) * 0.5;\n"
	"	gl_Position = vec4(p, 0.0, 1.0);\n"
	"}\n"
	"#else\n"
	"uniform sampler2D s_dep;\n"
	"uniform sampler2D s_half;\n"
	"uniform vec4 u_vp;\n"
	"uniform vec2 u_half;\n"
	"float zAt(vec2 uv) { float d = texture2D(s_dep, uv).r; return d > 0.9999 ? 1e6 : d * 262144.0; }\n"
	"void main() {\n"
	"	vec2 f = (v_uv - u_vp.xy) / u_vp.zw;\n"
	"	if (any(lessThan(f, vec2(0.0))) || any(greaterThan(f, vec2(1.0)))) { fragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
	"	float z0 = zAt(v_uv);\n"
	"	vec2 hp = v_uv * u_half - 0.5;\n"
	"	vec2 b = floor(hp);\n"
	"	vec2 fr = hp - b;\n"
	"	vec4 acc = vec4(0.0);\n"
	"	float wsum = 0.0;\n"
	"	vec4 best = vec4(0.0, 0.0, 0.0, 1.0);\n"
	"	float bestDz = 1e30;\n"
	"	for (int i = 0; i < 4; i++) {\n"
	"		vec2 o = vec2(float(i & 1), float(i >> 1));\n"
	"		vec2 uv = (b + o + 0.5) / u_half;\n"
	"		vec4 s = texture2D(s_half, uv);\n"
	"		float dz = abs(zAt(uv) - z0);\n"
	"		float bw = (o.x > 0.5 ? fr.x : 1.0 - fr.x) * (o.y > 0.5 ? fr.y : 1.0 - fr.y);\n"
	"		float w = bw * exp(-dz / (0.04 * min(z0, 1e5) + 16.0));\n"
	"		acc += s * w;\n"
	"		wsum += w;\n"
	"		if (dz < bestDz) { bestDz = dz; best = s; }\n"
	"	}\n"
	"	fragColor = (wsum > 1e-4) ? acc / wsum : best;\n"
	"}\n"
	"#endif\n";

int GR_VolFogPostCapable(void)
{
	return !g_grIsGLES && !s_vfpFailed && g_PsxUsePgxp && g_cfg_pgxpZBuffer && !g_PcNativeRender;
}

static void GR_VfpDestroyTargets(void)
{
	if (s_vfpDepthFBO)
	{
		glDeleteFramebuffers(1, &s_vfpDepthFBO);
		glDeleteTextures(1, &s_vfpDepthTex);
		glDeleteFramebuffers(1, &s_vfpHalfFBO);
		glDeleteTextures(1, &s_vfpHalfTex);
	}
	s_vfpDepthFBO = s_vfpDepthTex = s_vfpHalfFBO = s_vfpHalfTex = 0;
	s_vfpW = s_vfpH = 0;
}

static int GR_VfpEnsure(void)
{
	static const char* const names[VFP_COUNT] = {
		"u_ortho", "u_vp", "u_proj", "u_v2t", "u_v2w", "u_c", "u_gm", "u_p", "u_fog", "u_night", "u_wind",
		"u_bPos", "u_bDir", "u_bCone", "u_bCol", "u_shM", "u_tune" };
	int i, ok = 1;

	if (g_internalFBO == 0 || s_internalW <= 0 || s_internalH <= 0)
		return 0;
	if (s_vfpMarch == (ShaderID)-1)
	{
		GR_InitPostProcess();
		s_vfpMarch = GR_Shader_Compile(s_vfpMarchSrc);
		s_vfpComp  = GR_Shader_Compile(s_vfpCompSrc);
		if (s_vfpMarch == (ShaderID)-1 || s_vfpMarch == 0 || s_vfpComp == (ShaderID)-1 || s_vfpComp == 0)
		{
			s_vfpFailed = 1;
			eprintf("[VOLFOG] the fog pass's shaders did not build: the lit shaders fog instead\n");
			return 0;
		}
		glUseProgram(s_vfpMarch);
		glUniform1i(glGetUniformLocation(s_vfpMarch, "s_dep"), 12);
		glUniform1i(glGetUniformLocation(s_vfpMarch, "u_grid"), 13);
		glUniform1i(glGetUniformLocation(s_vfpMarch, "u_noise"), 14);
		glUniform1i(glGetUniformLocation(s_vfpMarch, "u_shadow"), 15);
		for (i = 0; i < VFP_COUNT; i++)
			s_vfpLoc[i] = glGetUniformLocation(s_vfpMarch, names[i]);
		glUseProgram(s_vfpComp);
		glUniform1i(glGetUniformLocation(s_vfpComp, "s_dep"), 12);
		glUniform1i(glGetUniformLocation(s_vfpComp, "s_half"), 13);
		s_vfpCompVp   = glGetUniformLocation(s_vfpComp, "u_vp");
		s_vfpCompHalf = glGetUniformLocation(s_vfpComp, "u_half");
		glUseProgram(0);
		g_PreviousShader = (ShaderID)-1;
	}
	if (s_vfpDepthFBO != 0 && s_vfpW == s_internalW && s_vfpH == s_internalH)
		return 1;

	GR_VfpDestroyTargets();
	s_vfpW  = s_internalW;
	s_vfpH  = s_internalH;
	s_vfpHW = (s_vfpW + 1) / 2;
	s_vfpHH = (s_vfpH + 1) / 2;

	glGenFramebuffers(1, &s_vfpDepthFBO);
	glGenTextures(1, &s_vfpDepthTex);
	glBindTexture(GL_TEXTURE_2D, s_vfpDepthTex);
	/* Same format as the scene's depth, so the resolve is a legal blit. */
	glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, s_vfpW, s_vfpH, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindFramebuffer(GL_FRAMEBUFFER, s_vfpDepthFBO);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, s_vfpDepthTex, 0);
	glDrawBuffer(GL_NONE);
	glReadBuffer(GL_NONE);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		ok = 0;

	glGenFramebuffers(1, &s_vfpHalfFBO);
	glGenTextures(1, &s_vfpHalfTex);
	glBindTexture(GL_TEXTURE_2D, s_vfpHalfTex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, s_vfpHW, s_vfpHH, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindFramebuffer(GL_FRAMEBUFFER, s_vfpHalfFBO);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_vfpHalfTex, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		ok = 0;

	glBindTexture(GL_TEXTURE_2D, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	g_lastBoundTexture = (TextureID)-1;
	eprintf("[VOLFOG] pass targets %dx%d (half %dx%d) %s\n", s_vfpW, s_vfpH, s_vfpHW, s_vfpHH,
	        ok ? "ready" : "INCOMPLETE - the lit shaders fog instead");
	if (!ok)
	{
		GR_VfpDestroyTargets();
		s_vfpFailed = 1;
	}
	return ok;
}

extern "C" void PsyX_VolFog_Composite(int worldValid)
{
	PsyXVolFogPost p;
	float          ortho[4], vp[4], proj[3], pv[4], ox = 0.0f, oy = 0.0f;
	GLint          prevVp[4];

	if (!worldValid || !begin_scene_flag || !GR_VolFogPostCapable() || !GR_VolFogPostParams(&p))
		return;
	if (!g_PsxWorldOrthoValid || s_overlayToWindow || g_presentVp[2] <= 0 || g_presentVp[3] <= 0 || C2_H <= 0)
		return;
	if (!GR_VfpEnsure())
		return;

	proj[0] = (float)C2_OFX / 65536.0f;
	proj[1] = (float)C2_OFY / 65536.0f;
	proj[2] = (float)C2_H;
	PsyX_GetDrawEnvOffset(&ox, &oy);
	ortho[0] = g_PsxWorldOrtho[0] - ox;
	ortho[1] = g_PsxWorldOrtho[1] - ox;
	ortho[2] = g_PsxWorldOrtho[2] - oy;
	ortho[3] = g_PsxWorldOrtho[3] - oy;
	vp[0] = (float)g_presentVp[0] / (float)s_vfpW;
	vp[1] = (float)g_presentVp[1] / (float)s_vfpH;
	vp[2] = (float)g_presentVp[2] / (float)s_vfpW;
	vp[3] = (float)g_presentVp[3] / (float)s_vfpH;

	glGetIntegerv(GL_VIEWPORT, prevVp);
	{
		/* A blit from a multisample target resolves depth as well. */
		const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);

		if (scissor)
			glDisable(GL_SCISSOR_TEST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, g_internalFBO);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_vfpDepthFBO);
		glBlitFramebuffer(0, 0, s_vfpW, s_vfpH, 0, 0, s_vfpW, s_vfpH, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	}
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_STENCIL_TEST);

	glActiveTexture(GL_TEXTURE12); glBindTexture(GL_TEXTURE_2D, s_vfpDepthTex);
	glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_3D, p.gridTex);
	glActiveTexture(GL_TEXTURE14); glBindTexture(GL_TEXTURE_3D, p.noiseTex);
	glActiveTexture(GL_TEXTURE15); glBindTexture(GL_TEXTURE_2D, p.shadowTex);
	glActiveTexture(GL_TEXTURE0);

	glBindFramebuffer(GL_FRAMEBUFFER, s_vfpHalfFBO);
	glViewport(0, 0, s_vfpHW, s_vfpHH);
	glUseProgram(s_vfpMarch);
	glUniform4fv(s_vfpLoc[VFP_ORTHO], 1, ortho);
	glUniform4fv(s_vfpLoc[VFP_VP], 1, vp);
	glUniform3fv(s_vfpLoc[VFP_PROJ], 1, proj);
	glUniformMatrix4fv(s_vfpLoc[VFP_V2T], 1, GL_FALSE, p.viewToTex);
	glUniformMatrix4fv(s_vfpLoc[VFP_V2W], 1, GL_FALSE, p.viewToWorld);
	glUniform4fv(s_vfpLoc[VFP_C], 1, p.center);
	glUniform4fv(s_vfpLoc[VFP_GM], 1, p.gridMetres);
	pv[0] = p.extinction;
	pv[1] = p.time;
	pv[2] = p.shadowBias;
	pv[3] = 0.0f;
	glUniform4fv(s_vfpLoc[VFP_P], 1, pv);
	glUniform3fv(s_vfpLoc[VFP_FOG], 1, p.fogColor);
	glUniform4fv(s_vfpLoc[VFP_NIGHT], 1, p.night);
	glUniform3fv(s_vfpLoc[VFP_WIND], 1, p.wind);
	glUniform4fv(s_vfpLoc[VFP_BPOS], 1, p.beamPos);
	glUniform4fv(s_vfpLoc[VFP_BDIR], 1, p.beamDir);
	glUniform4fv(s_vfpLoc[VFP_BCONE], 1, p.beamCone);
	glUniform3fv(s_vfpLoc[VFP_BCOL], 1, p.beamColor);
	glUniformMatrix4fv(s_vfpLoc[VFP_SHM], 1, GL_FALSE, p.shadowM);
	{
		static const float tune[4] = { VFP_SHADE_LO, VFP_SHADE_HI, VFP_THICK, VFP_LAMP };
		float bc[4] = { p.beamCone[0], p.beamCone[1], p.beamCone[2] * tune[3], p.beamCone[3] };
		glUniform4fv(s_vfpLoc[VFP_BCONE], 1, bc);
		glUniform4fv(s_vfpLoc[VFP_TUNE], 1, tune);
	}
	glBindVertexArray(g_postVAO);
	glDrawArrays(GL_TRIANGLES, 0, 3);

	glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_2D, s_vfpHalfTex);
	glActiveTexture(GL_TEXTURE0);
	glBindFramebuffer(GL_FRAMEBUFFER, g_internalFBO);
	glViewport(0, 0, s_vfpW, s_vfpH);
	glUseProgram(s_vfpComp);
	glUniform4fv(s_vfpCompVp, 1, vp);
	glUniform2f(s_vfpCompHalf, (float)s_vfpHW, (float)s_vfpHH);
	glEnable(GL_BLEND);
	glBlendEquation(GL_FUNC_ADD);
	/* scene * (light let through) + light the fog adds; the target's alpha kept. */
	glBlendFuncSeparate(GL_ONE, GL_SRC_ALPHA, GL_ZERO, GL_ONE);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glBindVertexArray(0);
	glDisable(GL_BLEND);

	glActiveTexture(GL_TEXTURE12); glBindTexture(GL_TEXTURE_2D, 0);
	glActiveTexture(GL_TEXTURE13); glBindTexture(GL_TEXTURE_2D, 0);
	glBindTexture(GL_TEXTURE_3D, 0);
	glActiveTexture(GL_TEXTURE14); glBindTexture(GL_TEXTURE_3D, 0);
	glActiveTexture(GL_TEXTURE15); glBindTexture(GL_TEXTURE_2D, 0);
	glActiveTexture(GL_TEXTURE0);
	glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
	glEnable(GL_STENCIL_TEST);
	glUseProgram(0);
	g_PreviousShader       = (ShaderID)-1;
	g_lastBoundTexture     = (TextureID)-1;
	g_PreviousBlendMode    = -999;
	g_PreviousDepthMode    = -999;
	g_PreviousStencilMode  = -999;
	g_PreviousScissorState = -999;
}

#else

int GR_VolFogPostCapable(void) { return 0; }
extern "C" void PsyX_VolFog_Composite(int worldValid) { (void)worldValid; }

#endif

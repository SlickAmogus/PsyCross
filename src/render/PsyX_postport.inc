/* Single-pass ports of RetroArch looks, for the renderers librashader cannot
 * run on (OpenGL ES: the Xbox/UWP build through ANGLE, web, Android, iOS) and
 * desktop installs without the library. Included by PsyX_render.cpp inside
 * PSYX_HAS_POSTPROCESS. The game picks the look and its settings
 * (pc_shader_looks.c); GR_PostProcess runs it where it would run the
 * librashader chain, and draws what this returns.
 *
 * Sources, under gamedata/shaders/slang (licences in the README there):
 *   crt-lottes.slang                Timothy Lottes, public domain
 *   res-independent-scanlines.slang RiskyJumps / hunterk, public domain
 *   film-grain.slang                Martins Upitis, CC BY 3.0
 *   cheap-sharpen.slang             Copyright (C) 2011-2024 Hyllian, MIT
 *   mudlord-pal-vhs.slang           mudlord
 * Each keeps the original's maths; settings the menu does not offer are fixed
 * at the preset's values. */

enum { PORT_NONE = 0, PORT_LOTTES, PORT_SCANLINES, PORT_GRAIN, PORT_SHARPEN, PORT_PALVHS, PORT_COUNT };

static const char* s_portCommon =
	"varying vec2 v_uv;\n"
	"#ifdef VERTEX\n"
	"void main() {\n"
	"	vec2 p = vec2(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0);\n"
	"	v_uv = (p + 1.0) * 0.5;\n"
	"	gl_Position = vec4(p, 0.0, 1.0);\n"
	"}\n"
	"#else\n"
	"uniform sampler2D s_texture;\n"
	"uniform vec4  u_src;\n"   /* source w, h, 1/w, 1/h */
	"uniform vec4  u_out;\n"   /* output w, h, 1/w, 1/h */
	"uniform float u_frame;\n"
	"uniform vec4  u_pa;\n"
	"uniform vec4  u_pb;\n";

static const char* s_portBody[PORT_COUNT] = {
	NULL,

	/* crt-lottes. Fed the frame shrunk to the chosen line count. */
	"#define hardScan    u_pa.x\n"
	"#define warpX       u_pa.y\n"
	"#define warpY       u_pa.z\n"
	"#define bloomAmount u_pa.w\n"
	"#define brightBoost u_pb.x\n"
	"#define maskDark    u_pb.y\n"
	"#define maskLight   u_pb.z\n"
	"#define shadowMask  u_pb.w\n"
	"const float hardPix = -3.0;\n"
	"const float hardBloomPix = -1.5;\n"
	"const float hardBloomScan = -2.0;\n"
	"const float shape = 2.0;\n"
	"float ToLinear1(float c) { return (c <= 0.04045) ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }\n"
	"vec3 ToLinear(vec3 c) { return vec3(ToLinear1(c.r), ToLinear1(c.g), ToLinear1(c.b)); }\n"
	"float ToSrgb1(float c) { return (c < 0.0031308 ? c * 12.92 : 1.055 * pow(c, 0.41666) - 0.055); }\n"
	"vec3 ToSrgb(vec3 c) { return vec3(ToSrgb1(c.r), ToSrgb1(c.g), ToSrgb1(c.b)); }\n"
	"vec3 Fetch(vec2 pos, vec2 off) {\n"
	"	pos = (floor(pos * u_src.xy + off) + vec2(0.5)) * u_src.zw;\n"
	"	return ToLinear(brightBoost * texture2D(s_texture, pos).rgb);\n"
	"}\n"
	"vec2 Dist(vec2 pos) { pos = pos * u_src.xy; return -((pos - floor(pos)) - vec2(0.5)); }\n"
	"float Gaus(float pos, float scale) { return exp2(scale * pow(abs(pos), shape)); }\n"
	"vec3 Horz3(vec2 pos, float off) {\n"
	"	vec3 b = Fetch(pos, vec2(-1.0, off)); vec3 c = Fetch(pos, vec2(0.0, off)); vec3 d = Fetch(pos, vec2(1.0, off));\n"
	"	float dst = Dist(pos).x;\n"
	"	float wb = Gaus(dst - 1.0, hardPix); float wc = Gaus(dst, hardPix); float wd = Gaus(dst + 1.0, hardPix);\n"
	"	return (b * wb + c * wc + d * wd) / (wb + wc + wd);\n"
	"}\n"
	"vec3 Horz5(vec2 pos, float off) {\n"
	"	vec3 a = Fetch(pos, vec2(-2.0, off)); vec3 b = Fetch(pos, vec2(-1.0, off)); vec3 c = Fetch(pos, vec2(0.0, off));\n"
	"	vec3 d = Fetch(pos, vec2(1.0, off)); vec3 e = Fetch(pos, vec2(2.0, off));\n"
	"	float dst = Dist(pos).x;\n"
	"	float wa = Gaus(dst - 2.0, hardPix); float wb = Gaus(dst - 1.0, hardPix); float wc = Gaus(dst, hardPix);\n"
	"	float wd = Gaus(dst + 1.0, hardPix); float we = Gaus(dst + 2.0, hardPix);\n"
	"	return (a * wa + b * wb + c * wc + d * wd + e * we) / (wa + wb + wc + wd + we);\n"
	"}\n"
	"vec3 Horz7(vec2 pos, float off) {\n"
	"	vec3 a = Fetch(pos, vec2(-3.0, off)); vec3 b = Fetch(pos, vec2(-2.0, off)); vec3 c = Fetch(pos, vec2(-1.0, off));\n"
	"	vec3 d = Fetch(pos, vec2(0.0, off)); vec3 e = Fetch(pos, vec2(1.0, off)); vec3 f = Fetch(pos, vec2(2.0, off));\n"
	"	vec3 g = Fetch(pos, vec2(3.0, off));\n"
	"	float dst = Dist(pos).x;\n"
	"	float wa = Gaus(dst - 3.0, hardBloomPix); float wb = Gaus(dst - 2.0, hardBloomPix); float wc = Gaus(dst - 1.0, hardBloomPix);\n"
	"	float wd = Gaus(dst, hardBloomPix); float we = Gaus(dst + 1.0, hardBloomPix); float wf = Gaus(dst + 2.0, hardBloomPix);\n"
	"	float wg = Gaus(dst + 3.0, hardBloomPix);\n"
	"	return (a * wa + b * wb + c * wc + d * wd + e * we + f * wf + g * wg) / (wa + wb + wc + wd + we + wf + wg);\n"
	"}\n"
	"float Scan(vec2 pos, float off) { return Gaus(Dist(pos).y + off, hardScan); }\n"
	"float BloomScan(vec2 pos, float off) { return Gaus(Dist(pos).y + off, hardBloomScan); }\n"
	"vec3 Tri(vec2 pos) {\n"
	"	return Horz3(pos, -1.0) * Scan(pos, -1.0) + Horz5(pos, 0.0) * Scan(pos, 0.0) + Horz3(pos, 1.0) * Scan(pos, 1.0);\n"
	"}\n"
	"vec3 Bloom(vec2 pos) {\n"
	"	return Horz5(pos, -2.0) * BloomScan(pos, -2.0) + Horz7(pos, -1.0) * BloomScan(pos, -1.0)\n"
	"	     + Horz7(pos, 0.0) * BloomScan(pos, 0.0) + Horz7(pos, 1.0) * BloomScan(pos, 1.0)\n"
	"	     + Horz5(pos, 2.0) * BloomScan(pos, 2.0);\n"
	"}\n"
	"vec2 Warp(vec2 pos) {\n"
	"	pos = pos * 2.0 - 1.0;\n"
	"	pos *= vec2(1.0 + (pos.y * pos.y) * warpX, 1.0 + (pos.x * pos.x) * warpY);\n"
	"	return pos * 0.5 + 0.5;\n"
	"}\n"
	"vec3 Mask(vec2 pos) {\n"
	"	vec3 mask = vec3(maskDark);\n"
	"	if (shadowMask == 1.0) {\n"
	"		float line = maskLight; float odd = 0.0;\n"
	"		if (fract(pos.x * 0.166666666) < 0.5) odd = 1.0;\n"
	"		if (fract((pos.y + odd) * 0.5) < 0.5) line = maskDark;\n"
	"		pos.x = fract(pos.x * 0.333333333);\n"
	"		if (pos.x < 0.333) mask.r = maskLight; else if (pos.x < 0.666) mask.g = maskLight; else mask.b = maskLight;\n"
	"		mask *= line;\n"
	"	} else if (shadowMask == 2.0) {\n"
	"		pos.x = fract(pos.x * 0.333333333);\n"
	"		if (pos.x < 0.333) mask.r = maskLight; else if (pos.x < 0.666) mask.g = maskLight; else mask.b = maskLight;\n"
	"	} else if (shadowMask == 3.0) {\n"
	"		pos.x += pos.y * 3.0;\n"
	"		pos.x = fract(pos.x * 0.166666666);\n"
	"		if (pos.x < 0.333) mask.r = maskLight; else if (pos.x < 0.666) mask.g = maskLight; else mask.b = maskLight;\n"
	"	} else if (shadowMask == 4.0) {\n"
	"		pos.xy = floor(pos.xy * vec2(1.0, 0.5));\n"
	"		pos.x += pos.y * 3.0;\n"
	"		pos.x = fract(pos.x * 0.166666666);\n"
	"		if (pos.x < 0.333) mask.r = maskLight; else if (pos.x < 0.666) mask.g = maskLight; else mask.b = maskLight;\n"
	"	}\n"
	"	return mask;\n"
	"}\n"
	"void main() {\n"
	"	vec2 pos = Warp(v_uv);\n"
	"	if (pos.x <= 0.0001 || pos.x >= 0.9999 || pos.y <= 0.0001 || pos.y >= 0.9999) { fragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
	"	vec3 c = Tri(pos) + Bloom(pos) * bloomAmount;\n"
	"	if (shadowMask > 0.0) c *= Mask(floor(gl_FragCoord.xy));\n"
	"	fragColor = vec4(ToSrgb(max(c, vec3(0.0))), 1.0);\n"
	"}\n",

	/* res-independent-scanlines, mask layout 0 as the preset ships it. */
	"#define amp     u_pa.x\n"
	"#define fauxRes u_pa.y\n"
	"void main() {\n"
	"	float angle = (gl_FragCoord.y * u_out.w) * 3.141592654 * fauxRes + 0.5;\n"
	"	vec3 color = texture2D(s_texture, v_uv).rgb;\n"
	"	color *= abs(sin(angle) * amp);\n"
	"	fragColor = vec4(color, 1.0);\n"
	"}\n",

	/* film-grain */
	"#define GRAIN_AMOUNT u_pa.x\n"
	"#define GRAIN_SIZE   u_pa.y\n"
	"#define COLORED      u_pa.z\n"
	"const float COLOR_AMOUNT = 0.6;\n"
	"const float LUM_AMOUNT = 1.0;\n"
	"const float permTexUnit = 1.0 / 256.0;\n"
	"const float permTexUnitHalf = 0.5 / 256.0;\n"
	"const vec3 rotOffset = vec3(1.425, 3.892, 5.835);\n"
	"const vec3 lumcoeff = vec3(0.299, 0.587, 0.114);\n"
	"const vec4 nRGBA = vec4(1.0, 1.2154, 1.3453, 1.3647);\n"
	"float timer;\n"
	"float NOISE(vec2 x) { return sin(dot(x + vec2(timer, timer), vec2(12.9898, 78.233))) * 43758.5453; }\n"
	"float rnmA(vec2 tc) { return fract(NOISE(tc) * nRGBA.a) * 2.0 - 1.0; }\n"
	"vec2 rnmRG(vec2 tc) { return fract(NOISE(tc) * nRGBA.rg) * 2.0 - vec2(1.0); }\n"
	"vec2 fade(vec2 t) { return t * t * t * (t * (t * 6.0 - vec2(15.0)) + vec2(10.0)); }\n"
	"float noise2D_contr(vec2 pi, vec2 pf, vec2 pxy, vec2 ptu) {\n"
	"	float perm = rnmA(pi.xy + ptu);\n"
	"	vec2 grad = rnmRG(vec2(perm, 0.0)) * 4.0 - vec2(1.0);\n"
	"	return dot(grad, pf - pxy);\n"
	"}\n"
	"float pnoise2D(vec2 p) {\n"
	"	vec2 pi = permTexUnit * floor(p) + permTexUnitHalf;\n"
	"	vec2 pf = fract(p);\n"
	"	float n00 = noise2D_contr(pi, pf, vec2(0.0, 0.0), vec2(0.0, 0.0));\n"
	"	float n01 = noise2D_contr(pi, pf, vec2(0.0, 1.0), vec2(0.0, permTexUnit));\n"
	"	float n10 = noise2D_contr(pi, pf, vec2(1.0, 0.0), vec2(permTexUnit, 0.0));\n"
	"	float n11 = noise2D_contr(pi, pf, vec2(1.0, 1.0), vec2(permTexUnit, permTexUnit));\n"
	"	vec2 fd = fade(pf);\n"
	"	vec2 n_x = mix(vec2(n00, n01), vec2(n10, n11), fd.x);\n"
	"	return mix(n_x.x, n_x.y, fd.y);\n"
	"}\n"
	"vec2 coordRot(vec2 tc, float angle, float width, float height) {\n"
	"	float aspect = width / height;\n"
	"	float rotX = ((tc.x * 2.0 - 1.0) * aspect * cos(angle)) - ((tc.y * 2.0 - 1.0) * sin(angle));\n"
	"	float rotY = ((tc.x * 2.0 - 1.0) * aspect * sin(angle)) + ((tc.y * 2.0 - 1.0) * cos(angle));\n"
	"	return vec2((rotX / aspect) * 0.5 + 0.5, rotY * 0.5 + 0.5);\n"
	"}\n"
	"void main() {\n"
	"	timer = mod(u_frame, 4268.0);\n"
	"	float width = u_src.x, height = u_src.y;\n"
	"	vec2 sz = vec2(width / GRAIN_SIZE, height / GRAIN_SIZE);\n"
	"	vec3 noise = vec3(pnoise2D(coordRot(v_uv, timer + rotOffset.x, width, height) * sz));\n"
	"	if (COLORED == 1.0) {\n"
	"		noise.g = mix(noise.r, pnoise2D(coordRot(v_uv, timer + rotOffset.y, width, height) * sz), COLOR_AMOUNT);\n"
	"		noise.b = mix(noise.r, pnoise2D(coordRot(v_uv, timer + rotOffset.z, width, height) * sz), COLOR_AMOUNT);\n"
	"	}\n"
	"	vec3 col = texture2D(s_texture, v_uv).rgb;\n"
	"	float luminance = mix(0.0, dot(col, lumcoeff), LUM_AMOUNT);\n"
	"	float lum = smoothstep(0.2, 0.0, luminance) + luminance;\n"
	"	noise = mix(noise, vec3(0.0), pow(clamp(lum, 0.0, 1.0), 4.0));\n"
	"	fragColor = vec4(col + noise * GRAIN_AMOUNT, 1.0);\n"
	"}\n",

	/* cheap-sharpen */
	"#define CS_SHARPNESS u_pa.x\n"
	"void main() {\n"
	"	vec2 d = u_src.zw;\n"
	"	vec3 B = texture2D(s_texture, v_uv + vec2(0.0, -d.y)).rgb;\n"
	"	vec3 D = texture2D(s_texture, v_uv + vec2(-d.x, 0.0)).rgb;\n"
	"	vec3 E = texture2D(s_texture, v_uv).rgb;\n"
	"	vec3 F = texture2D(s_texture, v_uv + vec2(d.x, 0.0)).rgb;\n"
	"	vec3 H = texture2D(s_texture, v_uv + vec2(0.0, d.y)).rgb;\n"
	"	vec3 color = (1.0 + CS_SHARPNESS) * E - 0.25 * CS_SHARPNESS * (B + D + F + H);\n"
	"	vec3 mn = min(min(E, min(D, F)), min(B, H));\n"
	"	vec3 mx = max(max(E, max(D, F)), max(B, H));\n"
	"	vec3 aux = color;\n"
	"	color = clamp(color, mn, mx);\n"
	"	color = mix(aux, color, step(-0.00001, (E - D) * (F - E) + (E - B) * (H - E)));\n"
	"	fragColor = vec4(color, 1.0);\n"
	"}\n",

	/* mudlord-pal-vhs, border mask at the preset's shape. */
	"#define TVNoise   u_pa.x\n"
	"#define phosphors u_pa.y\n"
	"#define border    u_pa.z\n"
	"const float frameShape = 0.35;\n"
	"const float frameLimit = 0.30;\n"
	"const float frameSharpness = 1.10;\n"
	"float rand(float x) {\n"
	"	float dt = dot(vec2(x, x), vec2(12.9898, 78.233));\n"
	"	return fract(sin(mod(dt, 3.14)) * 43758.5453);\n"
	"}\n"
	"vec2 crt(vec2 s, float e) {\n"
	"	vec2 t = (s - 0.5) * 2.0 * 0.5;\n"
	"	t.x *= 1.0 + pow(abs(t.y) / e, 2.0);\n"
	"	t.y *= 1.0 + pow(abs(t.x) / e, 2.0);\n"
	"	return t + 0.5;\n"
	"}\n"
	"void main() {\n"
	"	vec2 uv = v_uv;\n"
	"	mat3 rgbtoyuv = mat3(0.299, -0.147, 0.615, 0.587, -0.289, -0.515, 0.114, 0.436, -0.100);\n"
	"	mat3 yuvtorgb = mat3(1.000, 1.000, 1.000, 0.000, -0.395, 2.032, 1.140, -0.581, 0.000);\n"
	"	float shade = 1.0;\n"
	"	float fc = u_frame;\n"
	"	if (TVNoise == 1.0) shade -= rand((uv.x * fc) * 0.1 + (uv.y * fc) * 50.0 + fc) * 0.5;\n"
	"	vec3 yuv = vec3(0.0);\n"
	"	for (int x = 10; x >= 0; x -= 1) {\n"
	"		float xx = float(x) / 10.0;\n"
	"		float x1 = (xx * -0.05) * 0.3 - 0.002;\n"
	"		float x2 = (xx * 0.1) * 0.3 - 0.002;\n"
	"		vec3 mult = (vec3(1.0) - pow(vec3(xx), vec3(0.2, 1.0, 1.0))) * 0.2;\n"
	"		yuv += (rgbtoyuv * texture2D(s_texture, uv + vec2(x1, 0.0)).rgb) * mult;\n"
	"		yuv += (rgbtoyuv * texture2D(s_texture, uv + vec2(x2, 0.0)).rgb) * mult;\n"
	"	}\n"
	"	yuv.r = yuv.r * 0.2 + (rgbtoyuv * texture2D(s_texture, uv).rgb).r * 0.8;\n"
	"	vec3 col = yuvtorgb * yuv * shade;\n"
	"	if (phosphors == 1.0)\n"
	"		col *= mix(vec3(1.0, 0.7, 1.0), vec3(0.7, 1.0, 0.7), floor(mod(uv.y * u_out.y, 2.0)));\n"
	"	if (border == 1.0) {\n"
	"		vec2 p = -1.0 + 2.0 * crt(uv, 2.0);\n"
	"		float f = (1.0 - p.x * p.x) * (1.0 - p.y * p.y);\n"
	"		col *= clamp(frameSharpness * (pow(max(f, 0.0), frameShape) - frameLimit), 0.0, 1.0);\n"
	"	}\n"
	"	fragColor = vec4(col, 1.0);\n"
	"}\n",
};

typedef struct {
	ShaderID prog;
	GLint    src, out, frame, pa, pb;
} PortProg;

static PortProg s_port[PORT_COUNT];
static int      s_portInit = 0;
static int      s_portLook = PORT_NONE;
static int      s_portLines = 0;
static float    s_portP[8];
static GLuint   s_portSmallTex = 0, s_portSmallFbo = 0, s_portOutTex = 0, s_portOutFbo = 0;
static int      s_portSmallW = 0, s_portSmallH = 0, s_portOutW = 0, s_portOutH = 0;

extern "C" void GR_PortSetLook(int look, int lines)
{
	s_portLook  = (look > PORT_NONE && look < PORT_COUNT) ? look : PORT_NONE;
	s_portLines = lines;
}

extern "C" void GR_PortParamSet(int slot, float value)
{
	if (slot >= 0 && slot < 8)
		s_portP[slot] = value;
}

extern "C" int GR_PortWanted(void)
{
	return s_portLook != PORT_NONE;
}

static PortProg* GR_PortProgram(int look)
{
	PortProg* p = &s_port[look];

	if (!s_portInit)
	{
		for (int i = 0; i < PORT_COUNT; i++)
			s_port[i].prog = (ShaderID)-1;
		s_portInit = 1;
	}
	if (p->prog == (ShaderID)-1)
	{
		static char src[16384];

		snprintf(src, sizeof(src), "%s%s#endif\n", s_portCommon, s_portBody[look]);
		p->prog = GR_Shader_Compile(src);
		if (p->prog == (ShaderID)-1 || p->prog == 0)
		{
			p->prog = 0;
			eprintwarn("[POST] built-in port %d failed to compile; look off\n", look);
			return NULL;
		}
		p->src   = glGetUniformLocation(p->prog, "u_src");
		p->out   = glGetUniformLocation(p->prog, "u_out");
		p->frame = glGetUniformLocation(p->prog, "u_frame");
		p->pa    = glGetUniformLocation(p->prog, "u_pa");
		p->pb    = glGetUniformLocation(p->prog, "u_pb");
	}
	return p->prog ? p : NULL;
}

static void GR_PortTarget(GLuint* tex, GLuint* fbo, int* cw, int* ch, int w, int h)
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
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
}

/* Runs the look on `srcTex` (w x h, attached to `srcFbo`) into a texture of
 * its own and returns it; 0 = nothing drawn. */
extern "C" GLuint GR_PortRun(GLuint srcTex, GLuint srcFbo, int w, int h)
{
	PortProg* p;
	GLuint    in = srcTex;
	int       iw = w, ih = h;

	if (s_portLook == PORT_NONE || w <= 0 || h <= 0)
		return 0;
	p = GR_PortProgram(s_portLook);
	if (!p)
		return 0;

	/* The CRT draws its scanlines from the input's own lines, so it gets the
	 * frame at the chosen line count. */
	if (s_portLines > 0 && s_portLines < h)
	{
		ih = s_portLines;
		iw = (int)((float)w * (float)ih / (float)h + 0.5f);
		if (iw < 1)
			iw = 1;
		GR_PortTarget(&s_portSmallTex, &s_portSmallFbo, &s_portSmallW, &s_portSmallH, iw, ih);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, srcFbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_portSmallFbo);
		glBlitFramebuffer(0, 0, w, h, 0, 0, iw, ih, GL_COLOR_BUFFER_BIT, GL_LINEAR);
		in = s_portSmallTex;
	}

	GR_PortTarget(&s_portOutTex, &s_portOutFbo, &s_portOutW, &s_portOutH, w, h);
	glBindFramebuffer(GL_FRAMEBUFFER, s_portOutFbo);
	glViewport(0, 0, w, h);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_STENCIL_TEST);

	glUseProgram(p->prog);
	if (p->src != -1)
		glUniform4f(p->src, (float)iw, (float)ih, 1.0f / (float)iw, 1.0f / (float)ih);
	if (p->out != -1)
		glUniform4f(p->out, (float)w, (float)h, 1.0f / (float)w, 1.0f / (float)h);
	if (p->frame != -1)
		glUniform1f(p->frame, (float)(g_postFrame % 100000));
	if (p->pa != -1)
		glUniform4f(p->pa, s_portP[0], s_portP[1], s_portP[2], s_portP[3]);
	if (p->pb != -1)
		glUniform4f(p->pb, s_portP[4], s_portP[5], s_portP[6], s_portP[7]);

	glBindTexture(GL_TEXTURE_2D, in);
	glBindVertexArray(g_postVAO);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glBindVertexArray(0);
	glEnable(GL_STENCIL_TEST);
	return s_portOutTex;
}

#ifndef EMULATOR_PUBLIC_H
#define EMULATOR_PUBLIC_H

#include <stdio.h>	/* FILE — PsyX_Log_SetStream */

#define CONTROLLER_MAP_FLAG_AXIS		0x4000
#define CONTROLLER_MAP_FLAG_INVERSE		0x8000
/* RAW joystick button, bound as "joyN". SDL_GameController only exposes buttons
 * its per-device mapping describes, so hardware with more buttons than the
 * profile lists has some that no controller name can reach -- an Arcade1Up
 * panel reports 6 buttons of which SDL names only 4. The raw device sees them
 * all, and this encoding binds one by its raw index. */
#define CONTROLLER_MAP_FLAG_RAWBTN		0x2000

typedef struct
{
	int id;

	int kc_square, kc_circle, kc_triangle, kc_cross;

	int kc_l1, kc_l2, kc_l3;
	int kc_r1, kc_r2, kc_r3;

	int kc_start, kc_select;

	int kc_dpad_left, kc_dpad_right, kc_dpad_up, kc_dpad_down;
} PsyXKeyboardMapping;

typedef struct
{
	int id;

	// you can bind axis by adding CONTROLLER_MAP_AXIS_FLAG
	int gc_square, gc_circle, gc_triangle, gc_cross;

	int gc_l1, gc_l2, gc_l3;
	int gc_r1, gc_r2, gc_r3;

	int gc_start, gc_select;

	int gc_dpad_left, gc_dpad_right, gc_dpad_up, gc_dpad_down;

	int gc_axis_left_x, gc_axis_left_y;
	int gc_axis_right_x, gc_axis_right_y;
} PsyXControllerMapping;

typedef void(*GameDebugKeysHandlerFunc)(int nKey, char down);
typedef void(*GameDebugMouseHandlerFunc)(int x, int y);
typedef void(*GameOnTextInputHandler)(const char* buf);

//------------------------------------------------------------------------

#if defined(_LANGUAGE_C_PLUS_PLUS)||defined(__cplusplus)||defined(c_plusplus)
extern "C" {
#endif

/* Mapped inputs */
extern PsyXControllerMapping		g_cfg_controllerMapping;
extern PsyXControllerMapping		g_cfg_controllerMapping2;	/* PC: secondary controller binds (second button per action, AND-combined) */
extern PsyXKeyboardMapping			g_cfg_keyboardMapping;
extern PsyXKeyboardMapping			g_cfg_keyboardMapping2;		/* PC: secondary keyboard binds (active w/ allow_mouse_secondary) */
extern int							g_cfg_controllerToSlotMapping[2];
extern char							g_cfg_preferredController[128];	/* PC: SDL joystick name; "" = every controller */
extern int							g_cfg_controllerMovement;	/* PC: 0=analog 1=dpad 2=both */
extern int							g_cfg_allowMouseSecondary;	/* PC: 1 = secondary + mouse-button binds active */
extern unsigned short				g_cfg_mouseButtonMask[8];	/* PC: [SDL button 1..5] -> PSX button bitmask */

/* Game inputs */
extern GameOnTextInputHandler		g_cfg_gameOnTextInput;

/* Graphics configuration */
extern int							g_cfg_swapInterval;
extern int							g_cfg_pgxpZBuffer;
extern int							g_cfg_bilinearFiltering;
extern int							g_cfg_menuFilter;
extern int							g_cfg_disableDpadMovement;
extern float						g_cfg_leftStickSensitivity;
extern int							g_cfg_affineTextures;
extern int							g_cfg_psxDither;
/* Texture filtering mode: 0 off, 1 bilinear, 2 trilinear, 3 anisotropic.
 * Applied per BIND (32-bit replacements, via GL state) and per FRAGMENT (PSX
 * CLUT textures, in the shader, since interpolating palette indices is
 * meaningless). g_cfg_bilinearFiltering remains as the derived "any filtering"
 * flag for callers that only need a yes/no. */
extern int							g_cfg_textureFilter;
extern int							g_cfg_anisoLevel;
extern int							g_cfg_pgxpTextureCorrection;

/* PC port: MSAA sample count for the default framebuffer (0 = off, 2/4/8). Must
 * be set BEFORE PsyX_Initialise — it drives the SDL multisample GL attributes at
 * context-creation time. */
extern int							g_cfg_msaaSamples;

/* PC port: confine the mouse pointer to the game window while it holds focus
 * (0 = never). Only ever applied in fullscreen/borderless — a windowed game
 * that traps the pointer is hostile. Runtime-settable. */
extern int							g_cfg_confineCursor;

/* PC port: full-screen post-process look (0 = off, 1.. = a built-in filter).
 * Safe to change at runtime (launcher config + F2 in-game cycle). */
extern int							g_cfg_postProcess;

/* PC port: tone-map operator on the final image (0=off,1=Reinhard,2=ACES,
 * 3=Filmic). Runtime-settable (launcher config + F3 in-game cycle). */
extern int							g_cfg_tonemap;

/* PC port: per-pixel (fragment-shader) flashlight cone. Runtime-settable
 * (launcher config + F4 in-game toggle). */
extern int							g_PsyX_UsePerPixelFlashlight;

/* PC port: real flashlight shadow mapping (depth pre-pass from the light POV;
 * requires the per-pixel flashlight on). Runtime-settable (config + `shadows`
 * console). Bias is the light-clip depth-compare epsilon (`shadowbias`). */
extern int							g_PsyX_UseFlashlightShadows;
extern float						g_PsyX_FlashlightShadowBias;
/* Ray-traced flashlight shadows in place of the shadow map: native OpenGL
 * renderer on a GPU with Vulkan ray query only, the shadow map everywhere else.
 * Softness is the lens radius in view units (0 = hard); samples are rays per
 * pixel. GR_RtShadowStatus() says "ready" or why it is not. */
extern int							g_PsyX_UseRtShadows;
extern int							g_PsyX_RtShadowSamples;
extern float						g_PsyX_RtShadowSoftness;
extern const char*					GR_RtShadowStatus(void);
/* Starts the tracer ahead of the first frame that would. 1 = usable. */
extern int							GR_RtWarmUp(void);
/* Ray-traced reflections on the surfaces PsyX_SetReflectiveTextures names.
 * Same requirements as the shadows; independent of them and of the flashlight. */
extern int							g_PsyX_UseRtReflections;
extern int							g_PsyX_UseRtAo;
/* The game says when the view is outdoors under daylight fog, where the
 * occlusion and a roughness map's reflection show next to nothing. */
extern int							g_PsyX_RtDaylight;
/* Set whenever the tracer runs; the game reads and clears it. */
extern int							g_PsyX_RtTraced;
extern int							g_PsyX_RtAoSamples;
/* Ray-traced shadows and occlusion are blended with the frames before. */
extern int							g_PsyX_RtDenoise;
/* The flashlight's (or the flame's) light bouncing off what it lights. */
extern int							g_PsyX_UseRtGi;
extern int							g_PsyX_RtGiSamples;
extern float						g_PsyX_RtGiStrength;
extern float						g_PsyX_RtAoRadius;
extern float						g_PsyX_RtAoStrength;
extern int							g_PsyX_RtScaleDiv;

/* A world texture that reflects, as the prims that use it carry it. A map
 * texture slot is the clut word's X bits and the first of its 16 palette rows
 * (see the clut encoding in Material_FsImageApply). A texture at a fixed place
 * in VRAM (byPage) is its texture page and the texel rectangle inside it. */
typedef struct PsyXReflectiveTexture
{
	unsigned short	clutX6;
	unsigned short	clutRow0;
	float			strength;	/* 0..1 */
	float			roughness;	/* 0 = mirror sharp .. 1 = widest blur */
	unsigned char	rows;		/* palette rows from clutRow0 that belong to it (16 for a map slot) */
	unsigned char	byPage;
	unsigned char	wave;		/* water: the reflection ripples */
	unsigned char	page5;		/* tpage X/Y, GrVertex page bits 0-4 */
	unsigned char	uvLo[2], uvHi[2];
	unsigned char	uvBound;	/* a palette rule kept to the prims whose texel rectangle lies inside uvLo..uvHi: one picture of a page that holds several */
} PsyXReflectiveTexture;
extern void							PsyX_SetReflectiveTextures(const PsyXReflectiveTexture* list, int count);
/* An additive sprite the game places from screen offsets alone (the match
 * flame), so its prim has no 3D corners: the game gives them in view space,
 * corners in POLY_FT4 order, and the next ray-traced frame shows it in mirrors.
 * Does nothing while ray-traced reflections are off. */
extern void							PsyX_RtAddGlowSprite(const float corners[4][3], const unsigned char uv[4][2],
										 unsigned short tpage, unsigned short clut, unsigned char rgb);
/* The tracer reads texels from PSX VRAM. A pool texture (clut bit 15) has
 * none there; the game says which GL texture a clut word draws from, the
 * pixel size its UVs are measured in, and a stamp that changes with its
 * pixels, and the renderer copies it into the tracer's atlas. */
extern int							(*g_PsyX_RtPoolTexture)(int clutWord, unsigned* glTexture, int* nativeW, int* nativeH, unsigned* stamp);
/* A skinned replacement character's mesh as this frame draws it (the modern
 * mesh handle of one of its materials): GrModernVertex array, triangle
 * indices, and its colour texture (0 before it is loaded; UVs are 0..256).
 * Set by the game; the ray tracer shows these in mirrors. */
extern int							(*g_PsyX_RtSkinMesh)(unsigned handle, const void** verts, int* vertCount, const unsigned** indices, int* indexCount, unsigned* glTexture);
/* Rewrites a triangle's UVs (3 pairs, texels of that texture) as texels of
 * the atlas cell holding it, giving it a cell if it has none. pin: the
 * caller keeps the result past this frame (the static world), so the cell
 * is not reused until PsyX_RtAtlasUnpinAll. Returns 0 when the atlas is
 * full; the triangle is then shown untextured. */
extern int							PsyX_RtAtlasMapUV(unsigned glTexture, unsigned stamp, int nativeW, int nativeH, int pin,
									                  const float* uvIn6, float* uvOut6);
extern void							PsyX_RtAtlasUnpinAll(void);

/* What is under a point of the 3D view: the front-most world triangle of the
 * next world batch drawn. Request with prim coordinates as GrVertex carries
 * them (draw offset included); take the answer a frame later. */
typedef struct PsyXPickResult
{
	int				hit;
	int				page;		/* GrVertex page: tpage X/Y bits 0-4, format bits 5-6, bit 7 untextured */
	int				clut;		/* prim clut word */
	int				blend;		/* BlendMode of the split */
	int				replaced;	/* drawn from a replacement (hi-res / pool) texture */
	int				pool;		/* its texture is a layer of the pool array: page says nothing, the clut word names it */
	unsigned char	u[3], v[3];
	unsigned char	uvLo[2], uvHi[2];
	unsigned char	rgb[3];
	int				hasView;
	float			view[3];	/* view-space point under the cursor */
	float			reflect;	/* reflectivity the triangle was tagged with */
} PsyXPickResult;
extern void							PsyX_PickRequest(float primX, float primY);
extern int							PsyX_PickTake(PsyXPickResult* out);
/* Normal-offset amount (fraction of distance-to-light) that pushes the receiver
 * off its surface toward the light before the shadow lookup — kills grazing-angle
 * self-shadow acne on flat surfaces. Tunable via `shadownormal`. */
extern float						g_PsyX_FlashlightShadowNormalOffset;
/* How much light a fully-occluded pixel loses (1 = black, 0.5 = soft half-shadow).
 * Keeps the close point light's oversized clutter umbras subtle. `shadowstrength`. */
extern float						g_PsyX_FlashlightShadowStrength;
/* Contact-shadow fade distance (view units): a receiver this far behind its
 * occluder casts no shadow, so props drop tight contact shadows instead of tall
 * silhouettes smeared onto far walls. `shadowfade`. */
extern float						g_PsyX_FlashlightShadowFadeDist;
/* First-person shadow light drop (view-space units) — offsets the shadow light
 * below the eye so FPS shadows aren't self-cancelled by a camera-coincident light. */
extern float						g_PsyX_FlashlightShadowFpsDrop;
/* Set 1 by game code around a draw whose geometry should NOT cast a flashlight
 * shadow (Harry's own body); reset to 0 after. Per-vertex, rides the view-space FIFO. */
extern int							g_PsyX_NoShadowCast;

/* 0 = lit normally, 1 = fully faded. Set by game code around a character draw
 * whose LIGHTING the game is scaling down (func_8003DA9C's `timer`, which is how
 * a Larval Stalker vanishes). The per-pixel flashlight adds its light on top of
 * the TEXTURE, not the vertex colour, so without this it happily relights a
 * character the game has already faded to nothing. Per-vertex, rides the same
 * view-space FIFO as g_PsyX_NoShadowCast. */
extern float						g_PsyX_CharaFade;

/* PC port: optional per-pixel lighting for the stock world and characters.
 * The PSX lights every vertex with the GTE and Gouraud-shades the colour
 * across the face; with this on, the game hands the renderer each lit prim's
 * view-space corner normals and the frame's light, and the shader re-runs the
 * same GTE light sum at every pixel. Off (g_PsyX_PpLitActive 0) nothing is
 * recorded, uploaded or bound, and the shader skips the branch on a uniform. */
extern int							g_PsyX_PpLitActive;
typedef struct PsyX_PpLight
{
	int		mode;			/* g_WorldEnvWork.field_0: 1 point, 2 directional, 0 none */
	float	lightPos[3];	/* view space, same units as the GTE view-space capture */
	float	lightDir[3];	/* the light row (field_74) rotated into view space, Q12 */
	float	tint[3];		/* world tint, 0..255 */
	float	lc[3];			/* colour matrix column 0, Q12 */
	float	bk[3];			/* back colour, 0..255 */
	float	ambient;		/* field_20 */
	float	cap;			/* field_3 */
	float	dqa;			/* depth-cue A the light divide runs under */
} PsyX_PpLight;
extern void PsyX_PpLitSetLight(const PsyX_PpLight* light);
/* kind 1 = world (func_80057658 / func_80057A3C), 2 = character (func_8005AA08).
 * n holds the corners' view-space normals as the game stores them (inward),
 * x0 y0 z0 x1 ..., in the prim's own corner order (3 or 4). */
extern void PsyX_PpLitPrim(const void* prim, int kind, const float* n);
/* Fill light for characters drawn per pixel, a direction in view space toward
 * the light and a 0..1 strength. 0 strength leaves the lighting untouched. */
extern float						g_PsyX_HeroLight[4];

/* Extra lights for the frame, in view space (the units of the GTE view-space
 * capture). A lamp lights what stands within its reach. A sun adds no light:
 * pos is the unit direction toward it, reach its strength (0..1), and it only
 * shows the relief and highlight of surfaces that carry PBR maps. The list is
 * kept until the next call; count 0 turns them off. */
#define PSYX_XLIGHT_MAX 8
typedef struct PsyX_XLight
{
	float	pos[3];
	float	reach;
	float	color[3];
	int		sun;
} PsyX_XLight;
extern void PsyX_SetExtraLights(const PsyX_XLight* lights, int count);

/* Debug view of the PBR maps: 0 off, 1 normal, 2 occlusion, 3 roughness, 4 metal, 5 height. */
extern void PsyX_SetPbrView(int view);

/* Optional per-sound sample replacement. A voice plays from an SPU address; the
 * host may answer that address with its own PCM (any length or rate) instead of
 * the ADPCM resident there, which is how loose-file sound mods bypass both the
 * bank container and its size ceiling. Returns non-zero on a hit. NULL by
 * default, so PsyCross on its own behaves exactly as before. */
/* outRate is the WAV's own sample rate, so the mixer can play a replacement at
 * the rate it was authored at instead of assuming the original's. 0 = unknown,
 * which keeps the old behaviour for that sample. */
typedef int (*PsyX_SfxOverrideFn)(int spuAddr, const short** outPcm, int* outSampleCount,
                                  int* outRate);
extern PsyX_SfxOverrideFn			g_PsyX_SfxOverride;

/* PC port: per-pixel flashlight cone parameters, pushed once per frame by game
 * code (bodyprog world-lighting setup). Position and direction are in VIEW
 * (camera) space — the same space as the per-vertex GrVertex.vsx/vsy/vsz the GTE
 * captures. The shader only consumes these when (g_PsyX_UsePerPixelFlashlight &&
 * g_PsyX_FlashlightActive). g_PsyX_FlashlightActive defaults 0 so nothing is lit
 * until the game pushes a valid light for the frame. */
extern int							g_PsyX_FlashlightActive;     /* 1 = push light this frame */
/* 1 = this frame's light is a flame: it shines every way from FlashlightPos,
 * out to FlashlightPointRange, and only the ray tracer can shadow it. */
extern int							g_PsyX_FlashlightPoint;
/* The flashlight is on and its place and aim are set, whatever lights the scene (the classic per-vertex light too): the ray tracer mirrors the lamp. */
extern int							g_PsyX_RtLampOn;
extern float						g_PsyX_FlashlightPointRange;
extern float						g_PsyX_FlashlightPos[3];     /* view-space xyz */
extern float						g_PsyX_FlashlightShadowPos[3]; /* view-space physical light pos for the shadow map (chest/hand); == FlashlightPos in TPS */
extern float						g_PsyX_FlashlightDir[3];     /* view-space unit dir the cone points along */
extern float						g_PsyX_FlashlightColor[3];   /* additive RGB at full strength */
extern float						g_PsyX_FlashlightInnerCos;   /* cos(inner half-angle) */
extern float						g_PsyX_FlashlightOuterCos;   /* cos(outer half-angle) */
extern float						g_PsyX_FlashlightRange;      /* distance falloff, view-space units */
/* Other players' flashlights (co-op): extra cones with no shadows, the same
 * size, colour and range as ours. View space, like g_PsyX_FlashlightPos; the
 * game sets the count every frame (0 = none). */
#define PSYX_PARTNER_LIGHTS_MAX 4
extern int							g_PsyX_PartnerLightCount;
extern float						g_PsyX_PartnerLightPos[PSYX_PARTNER_LIGHTS_MAX * 3];
extern float						g_PsyX_PartnerLightDir[PSYX_PARTNER_LIGHTS_MAX * 3];
extern float						g_PsyX_PartnerLightColor[3];

/* PC port (Silent Hill): runtime master gate for PGXP perspective correction.
 * Set this from game code AFTER PsyX_Initialise. When the binary is built with
 * USE_PGXP=1 but this is 0, the prim emitters write a_zw=0 so the shader takes
 * the 2D-ortho (affine PSX-look) branch. */
extern int							g_PsxUsePgxp;

/* PC port: PGXP shadow-memory model (DuckStation-faithful). The GTE records the
 * precise projection of each stored vertex word keyed by its native address
 * (Shadow_Store, via the gte_stsxy* macros); drawers propagate that shadow when
 * they copy a vertex word into a prim field (Shadow_Copy); the GPU resolves each
 * prim vertex by address at draw. Entirely inside PsyCross; no effect when off. */
#if defined(__cplusplus)
extern "C" {
#endif
void Shadow_Store(void* addr, float x, float y, float w, unsigned value);
void Shadow_Copy(void* dst, const void* src);
int  Shadow_SpriteCorners(void* anchor, void* c1, void* c2, int nativeScale);
/* 1 (default) = PGXP places the snow flakes too; 0 = they keep their PGXP-off look. */
extern int g_PsyX_PgxpSnow;
void PGXP_FrameReset(void);
void PGXP_CoverageTick(void); /* per-frame; dumps [PGXP] det/miss when on */
float PGXP_GetSzMax(void);    /* prev-frame max SZ for shader depth normalize */
#if defined(__cplusplus)
}
#endif

/* PC port: per-frame override that suppresses dither even when
 * g_cfg_psxDither is enabled. Game code sets this to 1 on 2D-only states
 * (logos, menus, options, save/load, map screen, inventory) so the dither
 * pattern doesn't visibly chew up flat-shaded 2D art. Cleared back to 0
 * during 3D gameplay so the PSX look is preserved. The render path
 * effectively uses (g_cfg_psxDither && !g_PsxDitherSuppressed). */
extern int							g_PsxDitherSuppressed;

/* Debug inputs */
extern GameDebugKeysHandlerFunc		g_dbg_gameDebugKeys;
extern GameDebugMouseHandlerFunc	g_dbg_gameDebugMouse;

/* PC port: map a window-pixel point to a [0,1] fraction of the letterboxed 4:3
 * display viewport (the pillarbox rect the renderer installs). Returns 1 if the
 * point is inside the viewport, 0 if it falls in the black bars. Used to convert
 * an OS mouse position into the game's 2D coordinate space. */
extern int							PsyX_MapWindowToViewport(int mx, int my, float* outFracX, float* outFracY);
/* SDL pointer coords are window POINTS; the viewport map wants drawable
 * PIXELS. Identical off iOS, 3x apart on a high-DPI iPhone. */
extern void							PsyX_ScaleWindowToDrawable(int* x, int* y);

/* PC port: route PsyX logging into the host's stdio stream (pass NULL to
 * silence PsyX logging entirely). Call BEFORE PsyX_Initialise so PsyX never
 * creates its own "<appName>.log". PsyX will flush but never fclose an
 * externally-provided stream — the host owns its handle. */
extern void PsyX_Log_SetStream(FILE* stream);

/* Usually called at the beginning of main function */
extern void PsyX_Initialise(char* windowName, int screenWidth, int screenHeight, int fullscreen);

/* Cleans all resources and closes open instances */
extern void PsyX_Shutdown(void);

/* Returns the screen size dimensions */
extern void PsyX_GetScreenSize(int* screenWidth, int* screenHeight);
/* The size the window is shown at (exclusive fullscreen: the display mode it got). */
extern void PsyX_GetPresentSize(int* w, int* h);

/* Replays one framebuffer pixel through the next OT draw, from seedTag to
 * endTag (a game seed-pixel readback); bucket is seedTag's OT index. */
extern void PsyX_SeedPixelArm(const void* seedTag, const void* endTag, int x, int y, int bucket);
/* 1 if the last armed seed pixel came out of that draw still white. */
extern int PsyX_SeedPixelVisible(void);

/* Sets mouse cursor position */
extern void PsyX_SetCursorPosition(int x, int y);

/* Usually called after ClearOTag/ClearOTagR */
extern char PsyX_BeginScene(void);

/* Usually called after DrawOTag/DrawOTagEnv */
extern void PsyX_EndScene(void);

/* Explicitly updates emulator input loop */
extern void PsyX_UpdateInput(void);

/* Returns keyboard mapping index */
extern int PsyX_LookupKeyboardMapping(const char* str, int default_value);

/* Returns controller mapping index */
extern int PsyX_LookupGameControllerMapping(const char* str, int default_value);

/* Is a bind held on any attached physical controller? Takes a value encoded by
 * PsyX_LookupGameControllerMapping, so it accepts axes (the triggers) as well as
 * digital buttons — unlike PsyX_RawControllerButtonHeld, which is buttons only. */
extern int PsyX_RawControllerBindHeld(int buttonOrAxis);

/* In-game controls panel helpers (PsyX_pad.cpp): the first attached
 * controller's SDL name / SDL_GameControllerType (NULL / -1 when none), the
 * bind name of a held button or trigger (NULL when none), and a signed stick
 * axis across all attached controllers. */
/* The picture's rect in render pixels (pillarbox rule included), from the
 * current display flags rather than the last GL_VIEWPORT. */
extern void PsyX_GetDisplayViewport(int* outX, int* outY, int* outW, int* outH);
/* Wide native menus: set g_PsxWideMenu while one is up; the 2D ortho then
 * spans -margin..320+margin and the window is used whole. */
extern int   g_PsxWideMenu;
extern float PsyX_WideMenuMargin(void);
extern const char* PsyX_Pad_ConnectedControllerName(void);
extern int         PsyX_Pad_ConnectedControllerType(void);
extern const char* PsyX_Pad_HeldBindName(void);
extern int         PsyX_Pad_AxisValue(int sdlAxis);

/* Preferred controller picker (PsyX_pad.cpp). Connected controllers by SDL
 * joystick name, identical pads listed once; whether the one named by
 * g_cfg_preferredController is connected; and re-assigning the slots after
 * that name changes. */
extern int         PsyX_Pad_DeviceCount(void);
extern const char* PsyX_Pad_DeviceName(int n);
extern int         PsyX_Pad_PreferredControllerConnected(void);
extern void        PsyX_Pad_ApplyPreferredController(void);
/* PC port split screen (pc_split_screen.c): which SDL game controllers this
 * process may open. mode 0 = any (default), 1 = only the device at index
 * deviceId, 2 = every device but that one. Pads already open that the filter
 * excludes are closed, the rest adopted; pads also keep reporting while the
 * window is unfocused, since the two windows share one desktop. */
extern void PsyX_Pad_SetDeviceFilter(int mode, int deviceId);
/* 1 = the keyboard and mouse never reach the emulated pad (Player 2's window). */
extern int g_PsyX_NoKeyboardMouse;

/* Screen size of emulated PSX viewport with widescreen offsets */
extern void PsyX_GetPSXWidescreenMappedViewport(struct _RECT16* rect);

/* Waits for timer */
extern void PsyX_WaitForTimestep(int count);

/* Changes swap interval state */
extern void PsyX_EnableSwapInterval(int enable);

/* Changes swap interval interval interval */
extern void PsyX_SetSwapInterval(int interval);

/* PC port: apply window mode + resolution at runtime.
 * fullscreen: 0 = windowed, 1 = exclusive fullscreen, 2 = borderless desktop. */
extern void PsyX_ApplyWindowState(int width, int height, int fullscreen);

/* PC port: re-evaluate mouse confinement (see g_cfg_confineCursor). Idempotent;
 * call after anything that changes window mode or focus. */
extern void PsyX_UpdateMouseConfinement(void);

/* PC port: apply vsync at runtime (0 = off, nonzero = on). Routes through the
 * per-frame swap-interval path so the change persists. */
extern void PsyX_ApplyVsync(int vsync);

/* PC port: the 3D viewport the dither lays its cells over (g_cfg_ditherResolution),
 * for menus that list the choices. */
extern void PsyX_GetDitherViewport(int* w, int* h);

/* 1 while Cross (A) or Start is held on any connected game controller.
 * For blocking loops (FMV playback) that run outside the game's pad
 * polling and otherwise only see the keyboard. */
extern int PsyX_Pad_SkipButtonHeld(void);

/* PC port: volumetric fog (PsyX_volfog.cpp). A world-anchored grid of fog
 * around the player, moved by the wind and pushed aside by the bodies the game
 * hands in each frame; every 3D surface is fogged by the stretch of grid
 * between it and the camera, and the flashlight's beam lights that stretch.
 * World space here is metres, Y up. Native OpenGL only. */
typedef struct
{
	float pos[3];    /* feet, world metres */
	float radius;    /* metres */
	float vel[3];    /* metres per second */
	float height;    /* metres from the feet up */
} PsyXVolFogBody;
#define PSYX_VOLFOG_MAX_BODIES 16
extern int   g_PsyX_VolFog;         /* 1 = wanted (config vol_fog) */
extern int   g_PsyX_VolFogSetting;  /* config vol_fog alone, whatever the place */
extern float g_PsyX_VolFogDensity;  /* scale on the fog's thickness (config vol_fog_density) */
extern int   g_PsyX_VolFogTakeover; /* 1 = the game asks the fog to stand in for its own distance fog */
extern int   PsyX_VolFog_Supported(void);
extern void  PsyX_VolFog_WarmUp(void);
/* Once per game frame in play. viewToWorld is a 3x4 row-major matrix from the
 * renderer's view space to world metres; center is where the grid follows
 * (the player's feet). dt 0 holds the fog still. */
extern void  PsyX_VolFog_Frame(const float viewToWorld[12], const float center[3], float dt,
                               const PsyXVolFogBody* bodies, int count);
/* The floor the mist lies on: n x n heights in world metres, one per cell of
 * `cell` metres, wrapped the same way as the grid (the world cell (ix, iz) is
 * heights[(iz mod n) * n + (ix mod n)]). Sent when it changes; without one the
 * floor is the height of `center`. */
#define PSYX_VOLFOG_GROUND_N 40
extern void  PsyX_VolFog_Ground(const float* heights, float cell);
extern void  PsyX_VolFog_Reset(void);

#if defined(_LANGUAGE_C_PLUS_PLUS)||defined(__cplusplus)||defined(c_plusplus)
}
#endif

#endif
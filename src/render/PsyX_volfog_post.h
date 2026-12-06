/* What the volumetric fog's pass over the finished world needs from the
 * simulation (PsyX_volfog.cpp) to draw it (PsyX_volfog_post.inc). Positions
 * and lengths in view units (1/256 m) unless named otherwise. */
#ifndef PSYX_VOLFOG_POST_H
#define PSYX_VOLFOG_POST_H

typedef struct
{
	unsigned gridTex, noiseTex, shadowTex;
	float    viewToTex[16];  /* column-major: view position -> grid texture coordinates, unwrapped */
	float    viewToWorld[16];/* column-major: view position -> world metres, Y up */
	float    center[4];      /* the grid's middle in texture coordinates; w: march length cap */
	float    gridMetres[4];  /* the grid's size in metres, texture order (x, z, y); w: cell */
	float    extinction;     /* per view unit at density 1 */
	float    time;
	float    fogColor[3];
	float    night[4];       /* rgb: the fog's own light on dark maps; w: the density it starts at */
	float    wind[3];
	float    beamPos[4];     /* w: 1 = a lamp is on */
	float    beamDir[4];     /* w: reach */
	float    beamCone[4];    /* inner cos, outer cos, strength, 1 = shadow map usable */
	float    beamColor[3];
	float    shadowM[16];
	float    shadowBias;
	float    farExtinction;  /* per view unit; > 0: the fog runs on past the grid as an even haze, to the sky */
} PsyXVolFogPost;

/* 0 when the grid was not stepped this frame or the pass is not the path in use. */
int GR_VolFogPostParams(PsyXVolFogPost* p);
/* 1 while the pass stands in for the game's own fog this frame. */
int GR_VolFogTakeover(void);

#endif

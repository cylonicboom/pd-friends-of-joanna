#include <ultra64.h>
#include <math.h>
#include "constants.h"
#include "game/tiles.h"
#include "game/bg.h"
#include "game/camera.h"
#include "game/gfxmemory.h"
#include "gbiex.h"
#include "game/player.h"
#include "lib/collision.h"
#include "game/terrain.h"
#include "lib/mtx.h"
#include "lib/vi.h"
#include "game/env.h"
#include "system.h"
#include "bss.h"
#include "data.h"
#include "types.h"

#ifndef PLATFORM_N64

/**
 * Tiles drawn as geometry, for the level editor (port only).
 *
 * The collision tiles are the first thing a blocked-out level has and the
 * last thing you can see: nothing in the shipped renderer draws them (the
 * beta's debug pass is compiled out at lv.c under VERSION < NTSC_1_0). So
 * this walks g_TileFileData after stageParseTiles and emits every tile of
 * every room the portal walk put on screen as flat-shaded triangles, one
 * hue per room so neighbours read apart, lit by the tile's own normal.
 *
 * Same idiom as nbombRender: a modelview that is just the camera's
 * world-to-screen, vertices in absolute world units (a geotilei's are s16
 * already, so nothing needs rebasing), and PD's 12-byte Vtx whose colour
 * byte is an offset into a Col block (fast3d reads colour >> 2).
 *
 * The tiles never move, so nothing here is built per frame. The first frame
 * after a tiles file loads (or after the mode changes the colours) builds
 * each room's mesh once into the heap as a display list of its own; every
 * frame after that is one gSPDisplayList per room on screen and one matrix.
 * It used to emit every tile into the frame's master list and vertex pool,
 * which on CI training with every room on was ~12.5k commands (~200 KiB of
 * a 240 KiB list) and ~267 KiB of vertices against a 98 KiB pool: the list
 * ran off its end and the next thing to draw - the pause menu - crashed.
 *
 * Inside a room's list, small tiles share loads: up to 16 vertices and 16
 * colours per gSPVertex/gSPColor pair (gSPTri4 indices are four bits), each
 * tile fanned from its own first vertex. A tile over 16 vertices is loaded
 * in runs with its vertex 0 repeated at the head of each run.
 *
 */

s32 g_TilesRenderMode = 0;
s32 g_TilesRenderAllRooms = 0;

void tilesRenderSetMode(s32 mode)
{
	g_TilesRenderMode = mode < 0 ? 0 : mode > 2 ? 2 : mode;
}

s32 tilesRenderGetMode(void)
{
	return g_TilesRenderMode;
}

/* Golden-angle hue per room, kept away from the greys the bg draws in.
 * Rooms next to each other in number are usually next to each other in
 * the level too, and 137.5 degrees keeps neighbours apart. */
static void tilesRenderRoomColour(s32 room, f32 *r, f32 *g, f32 *b)
{
	f32 h = (f32)((room * 137) % 360) / 60.0f;
	f32 s = 0.55f;
	f32 v = 0.85f;
	s32 i = (s32)h;
	f32 f = h - (f32)i;
	f32 p = v * (1.0f - s);
	f32 q = v * (1.0f - s * f);
	f32 t = v * (1.0f - s * (1.0f - f));

	switch (i % 6) {
	case 0: *r = v; *g = t; *b = p; break;
	case 1: *r = q; *g = v; *b = p; break;
	case 2: *r = p; *g = v; *b = t; break;
	case 3: *r = p; *g = q; *b = v; break;
	case 4: *r = t; *g = p; *b = v; break;
	default: *r = v; *g = p; *b = q; break;
	}
}

/* The light: from above and a little to one side, so floors are bright,
 * walls take their tone from which way they face, and a ceiling reads
 * darkest. Shade factor 0.35..1.0 on the room hue. */
static f32 tilesRenderShade(const f32 *v0, const f32 *v1, const f32 *v2)
{
	f32 ax = v1[0] - v0[0], ay = v1[1] - v0[1], az = v1[2] - v0[2];
	f32 bx = v2[0] - v0[0], by = v2[1] - v0[1], bz = v2[2] - v0[2];
	f32 nx = ay * bz - az * by;
	f32 ny = az * bx - ax * bz;
	f32 nz = ax * by - ay * bx;
	f32 len = sqrtf(nx * nx + ny * ny + nz * nz);
	f32 d;

	if (len < 0.0001f) {
		return 0.7f;
	}

	nx /= len; ny /= len; nz /= len;

	/* both faces light the same: a tile has no side */
	d = nx * 0.30f + ny * 0.85f + nz * 0.44f;
	if (d < 0.0f) d = -d;

	return 0.35f + 0.65f * d;
}

/* One room's mesh: gdl, vertices and colours in one allocation, made the
 * first time the room is drawn.
 *
 * A Vtx holds s16 positions. A tiles file's rooms are inside that range, so
 * their meshes are in world units and share one matrix. A terrain room can be
 * anywhere on a map kilometres wide, so its mesh is relative to an origin
 * inside the room and is drawn through a matrix of its own. If something in
 * the room still reaches further from that origin than an s16 holds (a box
 * baked into the terrain can be taller than that), the whole mesh is stored
 * at a half, a quarter and so on, and the matrix scales it back up. */
struct tilesrenderroom {
	Gfx *gdl;
	bool built;
	bool rebased;
	struct coord origin;
	f32 scale;
};

static struct tilesrenderroom *g_TilesRenderRooms = NULL;
static s32 g_TilesRenderNumRooms = 0;
static s32 g_TilesRenderBuiltMode = 0;
static u8 *g_TilesRenderBuiltFrom = NULL;
static s32 g_TilesRenderLoggedBudget = false;
static s32 g_TilesRenderMeshes = 0;
static u32 g_TilesRenderMeshBytes = 0;

/* A batch being filled: what one gSPColor + gSPVertex pair loads. */
struct tilesrenderbatch {
	Vtx verts[16];
	u32 cols[16];
	u8 tris[16][3];
	s32 nv;
	s32 nc;
	s32 nt;
};

/* Where flushed batches go. With gdl NULL it only counts, which is the
 * sizing pass. */
struct tilesrenderout {
	Gfx *gdl;
	Vtx *vtx;
	Col *col;
	s32 ngfx;
	s32 nvtx;
	s32 ncol;
};

static void tilesRenderFlush(struct tilesrenderbatch *b, struct tilesrenderout *out)
{
	s32 i;

	if (b->nv == 0) {
		return;
	}

	if (out->gdl) {
		Vtx *vtx = out->vtx + out->nvtx;
		Col *col = out->col + out->ncol;

		for (i = 0; i < b->nv; i++) {
			vtx[i] = b->verts[i];
		}

		for (i = 0; i < b->nc; i++) {
			col[i].word = PD_BE32(b->cols[i]);
		}

		gSPColor(out->gdl++, osVirtualToPhysical(col), b->nc);
		gSPVertex(out->gdl++, osVirtualToPhysical(vtx), b->nv, 0);

		/* four per packet; an all-zero triple is "no triangle", which is
		 * what gSPTri3/2/1 already rely on */
		for (i = 0; i < b->nt; i += 4) {
			u8 a[4][3] = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } };
			s32 k;

			for (k = 0; k < 4 && i + k < b->nt; k++) {
				a[k][0] = b->tris[i + k][0];
				a[k][1] = b->tris[i + k][1];
				a[k][2] = b->tris[i + k][2];
			}

			gSPTri4(out->gdl++,
					a[0][0], a[0][1], a[0][2],
					a[1][0], a[1][1], a[1][2],
					a[2][0], a[2][1], a[2][2],
					a[3][0], a[3][1], a[3][2]);
		}
	}

	out->ngfx += 2 + (b->nt + 3) / 4;
	out->nvtx += b->nv;
	out->ncol += b->nc;

	b->nv = 0;
	b->nc = 0;
	b->nt = 0;
}

static void tilesRenderPutVert(struct tilesrenderbatch *b, const f32 *v, s32 ci)
{
	Vtx *d = &b->verts[b->nv++];

	d->x = (s16)v[0];
	d->y = (s16)v[1];
	d->z = (s16)v[2];
	d->flags = 0;
	d->colour = ci * 4;
	d->s = 0;
	d->t = 0;
}

static void tilesRenderPoly(struct tilesrenderbatch *b, struct tilesrenderout *out,
		s32 room, const f32 (*verts)[3], s32 numverts)
{
	f32 r, g, bl, shade;
	u32 rgba;
	s32 base, ci, i;

	if (numverts < 3) {
		return;
	}

	tilesRenderRoomColour(room, &r, &g, &bl);
	shade = g_TilesRenderMode == 1 ? tilesRenderShade(verts[0], verts[1], verts[2]) : 0.9f;

	rgba = ((u32)(r * shade * 255.0f) << 24)
		| ((u32)(g * shade * 255.0f) << 16)
		| ((u32)(bl * shade * 255.0f) << 8)
		| 0xff;

	if (numverts <= 16) {
		/* shares a load with its neighbours when it fits */
		if (b->nv + numverts > 16 || b->nc >= 16) {
			tilesRenderFlush(b, out);
		}

		ci = b->nc++;
		b->cols[ci] = rgba;
		base = b->nv;

		for (i = 0; i < numverts; i++) {
			tilesRenderPutVert(b, verts[i], ci);
		}

		for (i = 1; i + 1 < numverts; i++) {
			b->tris[b->nt][0] = base;
			b->tris[b->nt][1] = base + i;
			b->tris[b->nt][2] = base + i + 1;
			b->nt++;
		}

		return;
	}

	/* too big to share: runs of 16 with vertex 0 at the head of each */
	tilesRenderFlush(b, out);

	for (base = 1; base < numverts - 1; base += 15) {
		s32 count = numverts - base;

		if (count > 15) count = 15;

		b->cols[0] = rgba;
		b->nc = 1;
		tilesRenderPutVert(b, verts[0], 0);

		for (i = 0; i < count; i++) {
			tilesRenderPutVert(b, verts[base + i], 0);
		}

		for (i = 1; i + 1 < count + 1; i++) {
			b->tris[b->nt][0] = 0;
			b->tris[b->nt][1] = i;
			b->tris[b->nt][2] = i + 1;
			b->nt++;
		}

		tilesRenderFlush(b, out);
	}
}

/* On a terrain stage, something baked into the ground is in the geometry of
 * every room it stands in, so that collision finds it from any of them. It
 * is drawn by one: the room its middle is over. Drawn by each, the copies
 * sit in the same place in different colours and flicker through each other. */
static bool tilesRenderIsRoomsToDraw(s32 room, f32 midx, f32 midz)
{
	s32 home;

	if (!terrainIsActive()) {
		return true;
	}

	home = terrainFindRoom(midx, midz);

	return home == 0 || home == room;
}

#define TILESRENDER_SIDESTEP  2000.0f /* height of one section of a block's side */

/* Walk one room's tiles into out: counting when out->gdl is NULL. A vertex
 * goes in as (position - origin) / scale. */
static void tilesRenderWalkRoom(s32 room, struct tilesrenderout *out, const struct coord *origin, f32 scale)
{
	f32 inv = 1.0f / scale;
	u8 *first;
	u8 *last;
	struct geo *geo;
	struct geo *end;
	struct tilesrenderbatch b;
	f32 verts[64][3];

	cdGetRoomTiles(room, &first, &last);
	geo = (struct geo *) first;
	end = (struct geo *) last;

	b.nv = 0;
	b.nc = 0;
	b.nt = 0;

	while (geo < end) {
		s32 i;

		if (geo->type == GEOTYPE_TILE_I) {
			struct geotilei *tile = (struct geotilei *)geo;
			s32 n = geo->numvertices > 64 ? 64 : geo->numvertices;

			for (i = 0; i < n; i++) {
				verts[i][0] = (tile->vertices[i][0] - origin->x) * inv;
				verts[i][1] = (tile->vertices[i][1] - origin->y) * inv;
				verts[i][2] = (tile->vertices[i][2] - origin->z) * inv;
			}

			tilesRenderPoly(&b, out, room, verts, n);
			geo = (struct geo *)((u8 *)geo + 0x0e + geo->numvertices * 6); /* tilesreset.c:44 */
		} else if (geo->type == GEOTYPE_TILE_F) {
			struct geotilef *tile = (struct geotilef *)geo;
			s32 n = geo->numvertices > 64 ? 64 : geo->numvertices;
			f32 midx = 0.0f;
			f32 midz = 0.0f;

			for (i = 0; i < n; i++) {
				verts[i][0] = (tile->vertices[i].x - origin->x) * inv;
				verts[i][1] = (tile->vertices[i].y - origin->y) * inv;
				verts[i][2] = (tile->vertices[i].z - origin->z) * inv;
				midx += tile->vertices[i].x;
				midz += tile->vertices[i].z;
			}

			if (n > 0 && tilesRenderIsRoomsToDraw(room, midx / n, midz / n)) {
				/* the top of a baked box takes its shape's colour */
				s32 bake = terrainIsActive() && n == 4 ? terrainGetBakeOfGeo(room, geo) : -1;

				tilesRenderPoly(&b, out, bake >= 0 ? terrainGetBakeShapeRoom(bake) : room, verts, n);
			}
			geo = (struct geo *)((u8 *)geo + 0x10 + geo->numvertices * 12);
		} else if (geo->type == GEOTYPE_BLOCK) {
			/* a block is an outline and two heights: its sides, one quad
			 * an edge. Whatever stands on it brings its own top. */
			struct geoblock *block = (struct geoblock *)geo;
			s32 n = geo->numvertices > 8 ? 8 : geo->numvertices;
			s32 bake = terrainIsActive() && n == 4 ? terrainGetBakeOfGeo(room, geo) : -1;
			s32 colourroom = bake >= 0 ? terrainGetBakeShapeRoom(bake) : room;
			f32 midx = 0.0f;
			f32 midz = 0.0f;

			for (i = 0; i < n; i++) {
				midx += block->vertices[i][0];
				midz += block->vertices[i][1];
			}

			if (n > 0 && !tilesRenderIsRoomsToDraw(room, midx / n, midz / n)) {
				n = 0;
			}

			for (i = 0; i < n; i++) {
				/* A baked box that stands in others is drawn as part of
				 * their one shape: only what of this side is outside the
				 * rest, in the shape's colour. Any other block is its
				 * whole side. */
				struct terrainsidepart parts[64];
				s32 next = (i + 1) % n;
				s32 numparts;
				s32 k;

				if (bake >= 0) {
					numparts = terrainGetBakeSideParts(bake, i, parts, ARRAYCOUNT(parts));
				} else {
					parts[0].t0 = 0.0f;
					parts[0].t1 = 1.0f;
					parts[0].ylo = block->ymin;
					parts[0].yhi = block->ymax;
					numparts = 1;
				}

				for (k = 0; k < numparts; k++) {
					f32 x0 = block->vertices[i][0] + (block->vertices[next][0] - block->vertices[i][0]) * parts[k].t0;
					f32 z0 = block->vertices[i][1] + (block->vertices[next][1] - block->vertices[i][1]) * parts[k].t0;
					f32 x1 = block->vertices[i][0] + (block->vertices[next][0] - block->vertices[i][0]) * parts[k].t1;
					f32 z1 = block->vertices[i][1] + (block->vertices[next][1] - block->vertices[i][1]) * parts[k].t1;
					f32 ylo;

					/* a tall side goes up in sections: the fade is worked
					 * out at each vertex and blended between them, so one
					 * quad from foot to top would fade evenly all the way
					 * up, whatever its middle is near */
					for (ylo = parts[k].ylo; ylo < parts[k].yhi; ylo += TILESRENDER_SIDESTEP) {
						f32 yhi = ylo + TILESRENDER_SIDESTEP;

						if (yhi > parts[k].yhi) {
							yhi = parts[k].yhi;
						}

						verts[0][0] = (x0 - origin->x) * inv;
						verts[0][1] = (ylo - origin->y) * inv;
						verts[0][2] = (z0 - origin->z) * inv;
						verts[1][0] = (x1 - origin->x) * inv;
						verts[1][1] = verts[0][1];
						verts[1][2] = (z1 - origin->z) * inv;
						verts[2][0] = verts[1][0];
						verts[2][1] = (yhi - origin->y) * inv;
						verts[2][2] = verts[1][2];
						verts[3][0] = verts[0][0];
						verts[3][1] = verts[2][1];
						verts[3][2] = verts[0][2];

						tilesRenderPoly(&b, out, colourroom, verts, 4);
					}
				}
			}

			geo = (struct geo *)((u8 *)geo + sizeof(struct geoblock));
		} else if (geo->type == GEOTYPE_CYL) {
			geo = (struct geo *)((u8 *)geo + sizeof(struct geocyl));
		} else {
			break; /* not a shape we know; do not walk off the room */
		}
	}

	tilesRenderFlush(&b, out);
}

/* The furthest anything in a room reaches from a point, along any one axis. */
static f32 tilesRenderRoomReach(s32 room, const struct coord *origin)
{
	u8 *first;
	u8 *last;
	struct geo *geo;
	struct geo *end;
	f32 reach = 0.0f;
	s32 i;

#define TILESRENDER_REACH(v, o) do { f32 d_ = (v) - (o); if (d_ < 0.0f) d_ = -d_; if (d_ > reach) reach = d_; } while (0)

	cdGetRoomTiles(room, &first, &last);
	geo = (struct geo *) first;
	end = (struct geo *) last;

	while (geo < end) {
		if (geo->type == GEOTYPE_TILE_I) {
			geo = (struct geo *)((u8 *)geo + 0x0e + geo->numvertices * 6);
		} else if (geo->type == GEOTYPE_TILE_F) {
			struct geotilef *tile = (struct geotilef *)geo;

			for (i = 0; i < geo->numvertices; i++) {
				TILESRENDER_REACH(tile->vertices[i].x, origin->x);
				TILESRENDER_REACH(tile->vertices[i].y, origin->y);
				TILESRENDER_REACH(tile->vertices[i].z, origin->z);
			}

			geo = (struct geo *)((u8 *)geo + 0x10 + geo->numvertices * 12);
		} else if (geo->type == GEOTYPE_BLOCK) {
			struct geoblock *block = (struct geoblock *)geo;

			for (i = 0; i < geo->numvertices && i < 8; i++) {
				TILESRENDER_REACH(block->vertices[i][0], origin->x);
				TILESRENDER_REACH(block->vertices[i][1], origin->z);
			}

			TILESRENDER_REACH(block->ymin, origin->y);
			TILESRENDER_REACH(block->ymax, origin->y);

			geo = (struct geo *)((u8 *)geo + sizeof(struct geoblock));
		} else if (geo->type == GEOTYPE_CYL) {
			geo = (struct geo *)((u8 *)geo + sizeof(struct geocyl));
		} else {
			break;
		}
	}

#undef TILESRENDER_REACH

	return reach;
}

#define TILESRENDER_ALIGN16(x) (((x) + 15) & ~(uintptr_t)15)
#define TILESRENDER_GFXMARGIN 4096    /* master list commands left for what draws after us */
#define TILESRENDER_MAXDIST   30000.0f /* a room's distance from the camera, per axis */
#define TILESRENDER_MAXVTX    32000.0f /* what a Vtx position is kept under */

/* On a terrain stage the view runs out before the map does: at the far plane,
 * and where a room is too far for its matrix (TILESRENDER_MAXDIST). Tiles
 * near that edge tear against the sky. So they fade out with their distance
 * from the camera, in a straight line in any direction, late and quickly:
 * solid for most of the way and gone before the edge. As fractions of the
 * nearer of the two limits. */
#define TILESRENDER_FADESTART 0.80f
#define TILESRENDER_FADEEND   0.95f

/* The cloud sheet is a flat sheet at one height, and anything that stands up
 * through it tears where the two meet. So tiles also fade out as they near
 * it from below, and are gone a little under it. */
#define TILESRENDER_CLOUDGAP  500.0f  /* gone this far under the sheet */
#define TILESRENDER_CLOUDBAND 6000.0f /* and fading for this far under that */

/* The three commands that tell the fade where a mesh's vertices are from the
 * camera: they are (position - origin) / scale. */
#define TILESRENDER_FADEORIGIN(gdl, origin, scale) \
	gSPDistFadeOriginEXT((gdl)++, 1, (s32)((origin)->x - g_Vars.currentplayer->cam_pos.x), (s32)(scale)); \
	gSPDistFadeOriginEXT((gdl)++, 2, (s32)((origin)->y - g_Vars.currentplayer->cam_pos.y), (s32)(scale)); \
	gSPDistFadeOriginEXT((gdl)++, 3, (s32)((origin)->z - g_Vars.currentplayer->cam_pos.z), (s32)(scale))

/* An opaque surface's render mode, but blended by its alpha: it still writes
 * depth, so the ground hides what is behind it as it always did. */
#define TILESRENDER_RM_FADE(clk) \
	(AA_EN | Z_CMP | Z_UPD | IM_RD | CVG_DST_CLAMP | ZMODE_OPA | FORCE_BL | \
	GBL_c##clk(G_BL_CLR_IN, G_BL_A_IN, G_BL_CLR_MEM, G_BL_1MA))

/**
 * Drop the prebuilt meshes. tilesReset calls this when a tiles file loads,
 * because a reload of the same stage can hand back the same address with
 * different bytes behind it.
 */
void tilesRenderInvalidate(void)
{
	s32 i;

	if (g_TilesRenderRooms) {
		for (i = 0; i < g_TilesRenderNumRooms; i++) {
			if (g_TilesRenderRooms[i].gdl) {
				sysMemFree(g_TilesRenderRooms[i].gdl);
			}
		}

		sysMemFree(g_TilesRenderRooms);
	}

	g_TilesRenderRooms = NULL;
	g_TilesRenderNumRooms = 0;
	g_TilesRenderBuiltFrom = NULL;
	g_TilesRenderLoggedBudget = false;
	g_TilesRenderMeshes = 0;
	g_TilesRenderMeshBytes = 0;
}

/** How many rooms have a mesh built, and what the meshes weigh. */
void tilesRenderGetStats(s32 *meshes, u32 *bytes)
{
	*meshes = g_TilesRenderMeshes;
	*bytes = g_TilesRenderMeshBytes;
}

/**
 * Start over with no room built. Rooms are built as they are drawn, so a
 * stage with thousands of rooms only pays for the ones looked at.
 */
static void tilesRenderBuild(void)
{
	tilesRenderInvalidate();

	g_TilesRenderRooms = sysMemZeroAlloc(sizeof(struct tilesrenderroom) * g_TileNumRooms);

	if (!g_TilesRenderRooms) {
		return;
	}

	g_TilesRenderNumRooms = g_TileNumRooms;
	g_TilesRenderBuiltFrom = g_TileFileData.u8;
	g_TilesRenderBuiltMode = g_TilesRenderMode;
}

/**
 * Where a room's mesh is measured from. On a terrain stage it is the room's
 * first tile vertex: every vertex of a chunk's ground is within the chunk's
 * width of it, and within the relief the grid can hold. What has been baked
 * into the room may not be, which is what the scale is for.
 */
static void tilesRenderRoomOrigin(s32 room, struct tilesrenderroom *r)
{
	u8 *first;
	u8 *last;

	r->rebased = false;
	r->scale = 1.0f;
	r->origin.x = 0.0f;
	r->origin.y = 0.0f;
	r->origin.z = 0.0f;

	if (!terrainIsActive()) {
		return;
	}

	cdGetRoomTiles(room, &first, &last);

	if (first && first < last && ((struct geo *) first)->type == GEOTYPE_TILE_F) {
		struct geotilef *tile = (struct geotilef *) first;

		r->origin.x = (f32)(s32)tile->vertices[0].x;
		r->origin.y = (f32)(s32)tile->vertices[0].y;
		r->origin.z = (f32)(s32)tile->vertices[0].z;
		r->rebased = true;

		while (tilesRenderRoomReach(room, &r->origin) > TILESRENDER_MAXVTX * r->scale) {
			r->scale *= 2.0f;
		}
	}
}

static void tilesRenderBuildRoom(s32 room)
{
	struct tilesrenderroom *r = &g_TilesRenderRooms[room];
	struct tilesrenderout out = { NULL, NULL, NULL, 0, 0, 0 };
	uintptr_t gfxsize, vtxsize, colsize;
	u8 *mem;

	r->built = true;
	r->gdl = NULL;

	tilesRenderRoomOrigin(room, r);
	tilesRenderWalkRoom(room, &out, &r->origin, r->scale);

	if (out.ngfx == 0) {
		return;
	}

	gfxsize = TILESRENDER_ALIGN16((out.ngfx + 1) * sizeof(Gfx));
	vtxsize = TILESRENDER_ALIGN16(out.nvtx * sizeof(Vtx));
	colsize = TILESRENDER_ALIGN16(out.ncol * sizeof(Col));

	mem = sysMemAlloc(gfxsize + vtxsize + colsize);

	if (!mem) {
		return;
	}

	out.gdl = (Gfx *)mem;
	out.vtx = (Vtx *)(mem + gfxsize);
	out.col = (Col *)(mem + gfxsize + vtxsize);
	out.ngfx = 0;
	out.nvtx = 0;
	out.ncol = 0;

	r->gdl = (Gfx *)mem;
	tilesRenderWalkRoom(room, &out, &r->origin, r->scale);
	gSPEndDisplayList(out.gdl++);

	g_TilesRenderMeshes++;
	g_TilesRenderMeshBytes += gfxsize + vtxsize + colsize;
}

Gfx *tilesRender(Gfx *gdl)
{
	Mtxf *mtx;
	Mtxf worldtoscreen;
	s32 room;
	bool basemtxloaded = true;
	bool fade = terrainIsActive();
	struct coord zero = { 0.0f, 0.0f, 0.0f };

	if (g_TilesRenderMode == 0 || g_TileNumRooms <= 0
			|| (!terrainIsActive() && (!g_TileFileData.u8 || !g_TileRooms))) {
		return gdl;
	}

	if (!g_TilesRenderRooms
			|| g_TilesRenderBuiltFrom != g_TileFileData.u8
			|| g_TilesRenderNumRooms != g_TileNumRooms
			|| g_TilesRenderBuiltMode != g_TilesRenderMode) {
		tilesRenderBuild();

		if (!g_TilesRenderRooms) {
			return gdl;
		}
	}

	/* the setup, and a wide margin for the HUD and menus that draw after
	 * us: the master list has no bounds check. The rooms are checked one
	 * by one below. */
	if (gfxGetFreeGfx(gdl) < 32 + TILESRENDER_GFXMARGIN) {
		if (!g_TilesRenderLoggedBudget) {
			g_TilesRenderLoggedBudget = true;
			sysLogPrintf(LOG_WARNING, "tiles: master display list nearly full (%d free), tiles skipped",
					gfxGetFreeGfx(gdl));
		}

		return gdl;
	}

	gDPPipeSync(gdl++);
	gDPSetCycleType(gdl++, G_CYC_1CYCLE);
	gDPSetCombineMode(gdl++, G_CC_SHADE, G_CC_SHADE);

	if (fade) {
		/* in world units: the far plane is given in the view's */
		struct zrange zrange;
		f32 limit = TILESRENDER_MAXDIST;

		viGetZRange(&zrange);

		if (zrange.far / bgGetScaleBg2Gfx() < limit) {
			limit = zrange.far / bgGetScaleBg2Gfx();
		}

		if (limit > 65535.0f) {
			limit = 65535.0f;
		}

		gDPSetRenderMode(gdl++, TILESRENDER_RM_FADE(1), TILESRENDER_RM_FADE(2));
		gSPDistFadeEXT(gdl++, (s32)(limit * TILESRENDER_FADESTART), (s32)(limit * TILESRENDER_FADEEND));

		if (envGetCurrent() && envGetCurrent()->clouds_enabled) {
			gSPDistFadeCeilingEXT(gdl++,
					(s32)(envGetCurrent()->clouds_scale - TILESRENDER_CLOUDGAP - g_Vars.currentplayer->cam_pos.y),
					(s32)TILESRENDER_CLOUDBAND);
		}
		TILESRENDER_FADEORIGIN(gdl, &zero, 1);
	} else {
		gDPSetRenderMode(gdl++, G_RM_AA_ZB_OPA_SURF, G_RM_AA_ZB_OPA_SURF2);
	}
	gSPTexture(gdl++, 0, 0, 0, G_TX_RENDERTILE, G_OFF);
	gSPClearGeometryMode(gdl++, G_CULL_BOTH | G_LIGHTING | G_TEXTURE_GEN);
	gSPSetGeometryMode(gdl++, G_ZBUFFER | G_SHADE | G_SHADING_SMOOTH);

	mtx = gfxAllocateMatrix();
	mtx4LoadIdentity(&worldtoscreen);
	mtx00015be0(camGetWorldToScreenMtxf(), &worldtoscreen);
	mtxF2L(&worldtoscreen, mtx);
	gSPMatrix(gdl++, osVirtualToPhysical(mtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);

	for (room = 0; room < g_TileNumRooms; room++) {
		/* rooms the portal walk put on screen this frame, unless asked
		 * for the lot; a level with no bg has no walk, so on-screen is
		 * empty and every room is what you get */
		if (!g_TilesRenderAllRooms && g_Rooms && room > 0 && room < g_Vars.roomcount
				&& !(g_Rooms[room].flags & ROOMFLAG_ONSCREEN)) {
			continue;
		}

		struct tilesrenderroom *r = &g_TilesRenderRooms[room];
		Mtxf roomtoscreen;
		bool rebased = terrainIsActive() && room > 0;

		if (rebased) {
			/* A matrix is s15.16, so a room further from the camera than
			 * that holds cannot be drawn, and is past the far plane
			 * anyway. Tested before the room is built, so showing every
			 * room does not build the whole map, and against the ground in
			 * the middle of the room, which is where its mesh will be. */
			struct coord centre;

			terrainGetRoomCentre(room, &centre);
			terrainGetGroundAt(centre.x, centre.z, &centre.y);
			mtx4LoadTranslation(&centre, &roomtoscreen);
			mtx00015be0(camGetWorldToScreenMtxf(), &roomtoscreen);

			if (roomtoscreen.m[3][0] > TILESRENDER_MAXDIST || roomtoscreen.m[3][0] < -TILESRENDER_MAXDIST
					|| roomtoscreen.m[3][1] > TILESRENDER_MAXDIST || roomtoscreen.m[3][1] < -TILESRENDER_MAXDIST
					|| roomtoscreen.m[3][2] > TILESRENDER_MAXDIST || roomtoscreen.m[3][2] < -TILESRENDER_MAXDIST) {
				continue;
			}
		}

		if (!r->built) {
			tilesRenderBuildRoom(room);
		}

		if (!r->gdl) {
			continue;
		}

		if (gfxGetFreeGfx(gdl) < 8 + TILESRENDER_GFXMARGIN) {
			if (!g_TilesRenderLoggedBudget) {
				g_TilesRenderLoggedBudget = true;
				sysLogPrintf(LOG_WARNING, "tiles: master display list nearly full (%d free), stopped at room %d",
						gfxGetFreeGfx(gdl), room);
			}

			break;
		}

		if (r->rebased) {
			Mtxf *roommtx = gfxAllocateMatrix();

			if (!roommtx) {
				break;
			}

			mtx4LoadTranslation(&r->origin, &roomtoscreen);
			roomtoscreen.m[0][0] = r->scale;
			roomtoscreen.m[1][1] = r->scale;
			roomtoscreen.m[2][2] = r->scale;
			mtx00015be0(camGetWorldToScreenMtxf(), &roomtoscreen);
			mtxF2L(&roomtoscreen, roommtx);
			gSPMatrix(gdl++, osVirtualToPhysical(roommtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
			basemtxloaded = false;

			if (fade) {
				TILESRENDER_FADEORIGIN(gdl, &r->origin, r->scale);
			}
		} else if (!basemtxloaded) {
			gSPMatrix(gdl++, osVirtualToPhysical(mtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
			basemtxloaded = true;

			if (fade) {
				TILESRENDER_FADEORIGIN(gdl, &zero, 1);
			}
		}

		gSPDisplayList(gdl++, r->gdl);
	}

	if (fade) {
		gSPDistFadeEXT(gdl++, 0, 0);
		gSPDistFadeCeilingEXT(gdl++, 0, 0);
	}

	gDPPipeSync(gdl++);

	/* hand back the modelview bgRender left for everything after us */
	gdl = playerLoadMatrix(gdl);

	return gdl;
}

#endif

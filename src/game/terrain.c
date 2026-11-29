#include <ultra64.h>
#include <math.h>
#include <string.h>
#include "constants.h"
#include "game/terrain.h"
#include "game/env.h"
#include "game/file.h"
#include "game/tiles.h"
#include "lib/memp.h"
#include "bss.h"
#include "data.h"
#include "types.h"

#ifndef PLATFORM_N64

#include "mod.h"
#include "system.h"

/**
 * Terrain stages (port only).
 *
 * A stage that names a terrainfile ships neither a bg file nor a tiles file.
 * It ships a grid of heights, and three things are made from the grid here
 * for the rest of the engine to consume in the shapes it already knows:
 *
 * - rooms: the map is cut into square chunks and each chunk is a room, with a
 *   box and up to four neighbours. bg.c asks for these where it would have
 *   read them out of a bg file.
 * - portals: one upright quad on every edge two chunks share, for the same
 *   reader.
 * - tiles: a chunk's collision tiles, made the first time something asks
 *   for that room's tiles through cdGetRoomTiles and kept until the stage
 *   ends. Nothing is freed once the stage is running, so a tile pointer a
 *   collision query handed out stays good for as long as the stage does.
 * - baked boxes: scenery that is collision and nothing else. A box baked
 *   during stage setup (terrainBakeBox) is appended to the geometry of every
 *   room it stands in: a GEOTYPE_BLOCK for its sides, the shape an object's
 *   collision box already is, and a four-cornered float tile for its top.
 *
 * The tiles are float-vertex tiles (GEOTYPE_TILE_F), the type lifts and
 * hovercrates already put through every collision walk. That is what lets a
 * terrain stage be wider than the 655 m a tiles file's 16-bit vertices span.
 *
 * The geometry is tools/mkterrain's, on purpose: the same split of a cell
 * along the diagonal from its low-x low-z corner, the same winding, the same
 * slope test for floor against wall, the same flags. A tiles file written by
 * mkterrain and the tiles made here from the same image are the same
 * triangles. Change one and change the other.
 *
 * The grid file's layout is in tools/mkterrain/mkterrain.c above makegrid().
 */

#define TERRAIN_MAGIC   0x50445447 // 'PDTG'
#define TERRAIN_VERSION 1
#define TERRAIN_HEADER  0x28

#define TERRAIN_TILESIZE (offsetof(struct geotilef, vertices) + 3 * sizeof(struct coord))
#define TERRAIN_TOPSIZE  (offsetof(struct geotilef, vertices) + 4 * sizeof(struct coord))
#define TERRAIN_BAKESIZE (sizeof(struct geoblock) + TERRAIN_TOPSIZE)

struct terrainbake {
	f32 xz[4][2];  // footprint, in order round the box
	f32 ymin;
	f32 ymax;
	s32 cx0;       // the rooms it stands in, as columns and rows of the map
	s32 cx1;
	s32 cz0;
	s32 cz1;
};

struct terrain {
	bool active;
	s32 width;      // map side, units
	s32 cell;       // cell side
	s32 chunk;      // room side
	s32 cells;      // cells per side
	s32 nc;         // rooms per side
	s32 per;        // cells per room side
	f32 ymin;       // bottom and top of every room box
	f32 ymax;
	f64 slopewall;  // degrees from flat past which a tile is a wall
	u16 floortype;
	u16 floorcol;
	s16 *heights;   // (cells + 1) squared, row by row
	u8 **roomtiles; // by room number; NULL until first asked for
	u32 *roomsizes; // by room number: bytes at roomtiles[room]
	u32 tilebytes;  // made so far
	s32 roomsmade;
	struct terrainbake *bakes;
	s32 numbakes;
	s32 maxbakes;
	s32 bakesabove; // how many reach above ymax
};

static struct terrain g_Terrain;

#define TERRAIN_MAXROOMS 32766

// A room finds its portals by an index into g_RoomPortals, which holds every
// portal twice. The index is this wide:
#define TERRAIN_MAXPORTALLIST ((1u << (sizeof(((struct room *) 0)->roomportallistoffset) * 8 - 1)) - 1)

// in bg.c
extern s32 g_BgNumDrawSlots;
extern s32 g_BgSnakeHighWater;
s32 bgGetDrawSlotLimit(void);
s32 bgGetSnakeLimit(void);

static u32 terrainBe32(const u8 *p)
{
	return ((u32) p[0] << 24) | ((u32) p[1] << 16) | ((u32) p[2] << 8) | p[3];
}

static u16 terrainBe16(const u8 *p)
{
	return (u16) ((p[0] << 8) | p[1]);
}

static void terrainFree(void)
{
	s32 i;

	if (g_Terrain.roomtiles) {
		for (i = 0; i <= g_Terrain.nc * g_Terrain.nc; i++) {
			if (g_Terrain.roomtiles[i]) {
				sysMemFree(g_Terrain.roomtiles[i]);
			}
		}

		sysMemFree(g_Terrain.roomtiles);
	}

	if (g_Terrain.roomsizes) {
		sysMemFree(g_Terrain.roomsizes);
	}

	if (g_Terrain.bakes) {
		sysMemFree(g_Terrain.bakes);
	}

	if (g_Terrain.heights) {
		sysMemFree(g_Terrain.heights);
	}

	memset(&g_Terrain, 0, sizeof(g_Terrain));
}

bool terrainIsActive(void)
{
	return g_Terrain.active;
}

/**
 * Called as a stage starts, before tilesReset and bgReset, which both ask
 * terrainIsActive. Loads the stage's grid if it names one.
 */
void terrainReset(s32 stagenum)
{
	s32 fileid = modStageGetTerrainFileId(stagenum);
	struct terrain t;
	u8 *data;
	u32 size;
	u32 u;
	s32 n;
	s32 i;

	terrainFree();

	if (fileid <= 0) {
		return;
	}

	g_LoadType = LOADTYPE_NONE;
	data = fileLoadToNew(fileid, FILELOADMETHOD_DEFAULT, LOADTYPE_NONE);
	size = data ? fileGetLoadedSize(fileid) : 0;

	if (!data || size < TERRAIN_HEADER) {
		sysLogPrintf(LOG_ERROR, "terrain: stage 0x%02x: terrainfile 0x%08x did not load", stagenum, fileid);
		return;
	}

	memset(&t, 0, sizeof(t));

	if (terrainBe32(data) != TERRAIN_MAGIC || terrainBe32(data + 4) != TERRAIN_VERSION) {
		sysLogPrintf(LOG_ERROR, "terrain: stage 0x%02x: terrainfile is not a version %d grid", stagenum, TERRAIN_VERSION);
		mempRealloc(data, 0, MEMPOOL_STAGE);
		return;
	}

	t.width = (s32) terrainBe32(data + 0x08);
	t.cell = (s32) terrainBe32(data + 0x0c);
	t.chunk = (s32) terrainBe32(data + 0x10);
	t.cells = (s32) terrainBe32(data + 0x14);
	t.ymin = (f32) (s32) terrainBe32(data + 0x18);
	t.ymax = (f32) (s32) terrainBe32(data + 0x1c);
	u = terrainBe32(data + 0x20);
	{
		f32 f;
		memcpy(&f, &u, sizeof(f));
		t.slopewall = f;
	}
	t.floortype = terrainBe16(data + 0x24);
	t.floorcol = terrainBe16(data + 0x26);

	if (t.cell <= 0 || t.chunk <= 0 || t.cells <= 0
			|| t.chunk % t.cell != 0 || t.width % t.chunk != 0
			|| t.cells != t.width / t.cell) {
		sysLogPrintf(LOG_ERROR, "terrain: stage 0x%02x: grid header does not add up (width %d cell %d chunk %d cells %d)",
				stagenum, t.width, t.cell, t.chunk, t.cells);
		mempRealloc(data, 0, MEMPOOL_STAGE);
		return;
	}

	t.nc = t.width / t.chunk;
	t.per = t.chunk / t.cell;
	n = (t.cells + 1) * (t.cells + 1);

	// RoomNum is an s16, and room 0 is the room nothing is in
	if (t.nc * t.nc > TERRAIN_MAXROOMS || size < TERRAIN_HEADER + (u32) n * 2) {
		sysLogPrintf(LOG_ERROR, "terrain: stage 0x%02x: grid is too many rooms (%d) or the file is short (%u bytes for %d heights)",
				stagenum, t.nc * t.nc, size, n);
		mempRealloc(data, 0, MEMPOOL_STAGE);
		return;
	}

	t.heights = sysMemAlloc(sizeof(s16) * n);
	t.roomtiles = sysMemZeroAlloc(sizeof(u8 *) * (t.nc * t.nc + 1));
	t.roomsizes = sysMemZeroAlloc(sizeof(u32) * (t.nc * t.nc + 1));

	if (!t.heights || !t.roomtiles || !t.roomsizes) {
		sysLogPrintf(LOG_ERROR, "terrain: stage 0x%02x: out of memory for a %dx%d grid", stagenum, t.cells + 1, t.cells + 1);
		if (t.heights) sysMemFree(t.heights);
		if (t.roomtiles) sysMemFree(t.roomtiles);
		if (t.roomsizes) sysMemFree(t.roomsizes);
		mempRealloc(data, 0, MEMPOOL_STAGE);
		return;
	}

	for (i = 0; i < n; i++) {
		t.heights[i] = (s16) terrainBe16(data + TERRAIN_HEADER + i * 2);
	}

	// The file was the last thing allocated from the stage pool; give it back.
	mempRealloc(data, 0, MEMPOOL_STAGE);

	t.active = true;
	g_Terrain = t;

	sysLogPrintf(LOG_NOTE, "terrain: stage 0x%02x: %d units across, %dx%d heights, %d rooms of %d units, %d portals",
			stagenum, t.width, t.cells + 1, t.cells + 1, t.nc * t.nc, t.chunk, terrainGetNumPortals());

	// The fixed sizes this stage sits against, so a map that outgrows one
	// says so at load and not as a crash somewhere else.
	sysLogPrintf(LOG_NOTE, "terrain: limits: rooms %d of %d, portal list entries %d of %d, draw slots %d, portal queue %d, edge %d units from the centre (16-bit positions end at 32767)",
			t.nc * t.nc, TERRAIN_MAXROOMS,
			terrainGetNumPortals() * 2, (s32) TERRAIN_MAXPORTALLIST,
			bgGetDrawSlotLimit(), bgGetSnakeLimit(), t.width / 2);

	if ((u32) (terrainGetNumPortals() * 2) > TERRAIN_MAXPORTALLIST) {
		sysLogPrintf(LOG_ERROR, "terrain: stage 0x%02x: %d portal list entries is more than a room's index into them holds (%d); rooms will find the wrong portals",
				stagenum, terrainGetNumPortals() * 2, (s32) TERRAIN_MAXPORTALLIST);
	}
}

void terrainGetReport(struct terrainreport *report)
{
	struct environment *env = envGetCurrent();
	s32 i;

	memset(report, 0, sizeof(*report));

	if (!g_Terrain.active) {
		return;
	}

	report->width = g_Terrain.width;
	report->cell = g_Terrain.cell;
	report->chunk = g_Terrain.chunk;
	report->rooms = g_Terrain.nc * g_Terrain.nc;
	report->portals = terrainGetNumPortals();
	report->roomswithtiles = g_Terrain.roomsmade;
	report->tilebytes = g_Terrain.tilebytes;
	report->baked = g_Terrain.numbakes;
	report->bakedabove = g_Terrain.bakesabove;
	tilesRenderGetStats(&report->meshes, &report->meshbytes);

	if (g_Rooms) {
		for (i = 1; i < g_Vars.roomcount; i++) {
			if (g_Rooms[i].flags & ROOMFLAG_ONSCREEN) {
				report->roomsonscreen++;
			}
		}
	}

	report->drawslots = g_BgNumDrawSlots;
	report->drawslotlimit = bgGetDrawSlotLimit();
	report->queuehigh = g_BgSnakeHighWater;
	report->queuelimit = bgGetSnakeLimit();

	if (env) {
		report->clouds = env->clouds_enabled != 0;
		report->cloudsy = env->clouds_scale;
	}
}

// ---------------------------------------------------------------------------
// rooms

s32 terrainGetNumRooms(void)
{
	return g_Terrain.nc * g_Terrain.nc;
}

s32 terrainGetRoomsPerSide(void)
{
	return g_Terrain.nc;
}

void terrainGetRoomCentre(s32 room, struct coord *centre)
{
	s32 cx = (room - 1) % g_Terrain.nc;
	s32 cz = (room - 1) / g_Terrain.nc;
	f32 half = g_Terrain.width / 2.0f;

	centre->x = -half + cx * g_Terrain.chunk + g_Terrain.chunk / 2.0f;
	centre->y = 0.0f;
	centre->z = -half + cz * g_Terrain.chunk + g_Terrain.chunk / 2.0f;
}

void terrainGetRoomBox(s32 room, f32 bbmin[3], f32 bbmax[3])
{
	struct coord centre;

	terrainGetRoomCentre(room, &centre);

	bbmin[0] = centre.x - g_Terrain.chunk / 2.0f;
	bbmin[1] = g_Terrain.ymin;
	bbmin[2] = centre.z - g_Terrain.chunk / 2.0f;
	bbmax[0] = centre.x + g_Terrain.chunk / 2.0f;
	bbmax[1] = g_Terrain.ymax;
	bbmax[2] = centre.z + g_Terrain.chunk / 2.0f;
}

/**
 * The room a position stands over, or 0 if it is off the map. A position
 * exactly on an edge two rooms share gets the one with the higher number;
 * the portal walk adds the other.
 */
s32 terrainFindRoom(f32 x, f32 z)
{
	f32 half = g_Terrain.width / 2.0f;
	s32 cx;
	s32 cz;

	if (x < -half || x > half || z < -half || z > half) {
		return 0;
	}

	cx = (s32) ((x + half) / g_Terrain.chunk);
	cz = (s32) ((z + half) / g_Terrain.chunk);

	if (cx >= g_Terrain.nc) cx = g_Terrain.nc - 1;
	if (cz >= g_Terrain.nc) cz = g_Terrain.nc - 1;

	return 1 + cz * g_Terrain.nc + cx;
}

// ---------------------------------------------------------------------------
// portals
//
// Numbered the way mkterrain's stub bg numbers them: first the ones between
// neighbours along x, row by row, then the ones between neighbours along z.

s32 terrainGetNumPortals(void)
{
	return 2 * g_Terrain.nc * (g_Terrain.nc - 1);
}

void terrainGetPortal(s32 portalnum, s32 *room1, s32 *room2, struct coord vertices[4])
{
	s32 nc = g_Terrain.nc;
	s32 numx = nc * (nc - 1);
	f32 half = g_Terrain.width / 2.0f;
	f32 ylo = g_Terrain.ymin;
	f32 yhi = g_Terrain.ymax;
	s32 cx;
	s32 cz;

	if (portalnum < numx) {
		f32 x, z0, z1;

		cz = portalnum / (nc - 1);
		cx = portalnum % (nc - 1);
		*room1 = 1 + cz * nc + cx;
		*room2 = *room1 + 1;

		x = -half + (cx + 1) * g_Terrain.chunk;
		z0 = -half + cz * g_Terrain.chunk;
		z1 = z0 + g_Terrain.chunk;

		vertices[0].x = x; vertices[0].y = ylo; vertices[0].z = z0;
		vertices[1].x = x; vertices[1].y = ylo; vertices[1].z = z1;
		vertices[2].x = x; vertices[2].y = yhi; vertices[2].z = z1;
		vertices[3].x = x; vertices[3].y = yhi; vertices[3].z = z0;
	} else {
		f32 z, x0, x1;

		portalnum -= numx;
		cz = portalnum / nc;
		cx = portalnum % nc;
		*room1 = 1 + cz * nc + cx;
		*room2 = *room1 + nc;

		z = -half + (cz + 1) * g_Terrain.chunk;
		x0 = -half + cx * g_Terrain.chunk;
		x1 = x0 + g_Terrain.chunk;

		vertices[0].x = x0; vertices[0].y = ylo; vertices[0].z = z;
		vertices[1].x = x1; vertices[1].y = ylo; vertices[1].z = z;
		vertices[2].x = x1; vertices[2].y = yhi; vertices[2].z = z;
		vertices[3].x = x0; vertices[3].y = yhi; vertices[3].z = z;
	}
}

/**
 * A room's portals, in order of the room on the other side, lowest first:
 * the order bgBuildTables sorts a room's portal list into.
 */
s32 terrainGetRoomPortals(s32 room, s16 portalnums[4])
{
	s32 nc = g_Terrain.nc;
	s32 numx = nc * (nc - 1);
	s32 cx = (room - 1) % nc;
	s32 cz = (room - 1) / nc;
	s32 n = 0;

	if (cz > 0) {
		portalnums[n++] = numx + (cz - 1) * nc + cx;   // to room - nc
	}

	if (cx > 0) {
		portalnums[n++] = cz * (nc - 1) + (cx - 1);    // to room - 1
	}

	if (cx < nc - 1) {
		portalnums[n++] = cz * (nc - 1) + cx;          // to room + 1
	}

	if (cz < nc - 1) {
		portalnums[n++] = numx + cz * nc + cx;         // to room + nc
	}

	return n;
}

// ---------------------------------------------------------------------------
// tiles

static s32 terrainHeightAt(s32 i, s32 j)
{
	return g_Terrain.heights[j * (g_Terrain.cells + 1) + i];
}

/**
 * Height of the ground at a position, straight from the grid: no tiles are
 * made. Each cell is split along the diagonal from its low-x low-z corner,
 * as the tiles are, so this is the surface collision stands on. false off
 * the map or with no terrain.
 */
bool terrainGetGroundAt(f32 x, f32 z, f32 *y)
{
	f32 half = g_Terrain.width / 2.0f;
	f32 gx;
	f32 gz;
	f32 fx;
	f32 fz;
	f32 a;
	f32 b;
	f32 c;
	f32 d;
	s32 i;
	s32 j;

	if (!g_Terrain.active || x < -half || x > half || z < -half || z > half) {
		return false;
	}

	gx = (x + half) / g_Terrain.cell;
	gz = (z + half) / g_Terrain.cell;
	i = (s32) gx;
	j = (s32) gz;

	if (i >= g_Terrain.cells) i = g_Terrain.cells - 1;
	if (j >= g_Terrain.cells) j = g_Terrain.cells - 1;

	fx = gx - i;
	fz = gz - j;
	a = terrainHeightAt(i, j);
	b = terrainHeightAt(i + 1, j);
	c = terrainHeightAt(i + 1, j + 1);
	d = terrainHeightAt(i, j + 1);

	*y = fx >= fz ? a + fx * (b - a) + fz * (c - b) : a + fz * (d - a) + fx * (c - d);

	return true;
}

/**
 * One triangle, written the way mkterrain's puttri writes it and in the form
 * a float tile has once loaded: min and max are indexes of the vertex
 * holding each extreme.
 */
static void terrainPutTri(struct geotilef *tile, s32 v[3][3])
{
	f64 e[3];
	f64 f[3];
	f64 n[3];
	f64 len;
	f64 angle;
	f64 windy = 0;
	s32 mn[3] = { 0, 0, 0 };
	s32 mx[3] = { 0, 0, 0 };
	s32 k;
	s32 a;
	s32 t;

	for (k = 0; k < 3; k++) {
		s32 *p = v[k];
		s32 *q = v[(k + 1) % 3];
		windy += (f64) (p[2] - q[2]) * (p[0] + q[0]);
	}

	if (windy < 0) {
		for (a = 0; a < 3; a++) {
			t = v[1][a];
			v[1][a] = v[2][a];
			v[2][a] = t;
		}
	}

	for (a = 0; a < 3; a++) {
		e[a] = v[1][a] - v[0][a];
		f[a] = v[2][a] - v[0][a];
	}

	n[0] = e[1] * f[2] - e[2] * f[1];
	n[1] = e[2] * f[0] - e[0] * f[2];
	n[2] = e[0] * f[1] - e[1] * f[0];
	len = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
	angle = acos(fabs(n[1]) / len) * 180.0 / M_PI;

	for (k = 1; k < 3; k++) {
		for (a = 0; a < 3; a++) {
			if (v[k][a] < v[mn[a]][a]) mn[a] = k;
			if (v[k][a] > v[mx[a]][a]) mx[a] = k;
		}
	}

	tile->header.type = GEOTYPE_TILE_F;
	tile->header.numvertices = 3;

	if (angle > g_Terrain.slopewall) {
		tile->header.flags = GEOFLAG_WALL | GEOFLAG_BLOCK_SIGHT | GEOFLAG_BLOCK_SHOOT;
	} else {
		tile->header.flags = GEOFLAG_FLOOR1 | GEOFLAG_FLOOR2 | GEOFLAG_BLOCK_SIGHT | GEOFLAG_BLOCK_SHOOT;
	}

	tile->floortype = g_Terrain.floortype;
	tile->xmin = mn[0];
	tile->ymin = mn[1];
	tile->zmin = mn[2];
	tile->xmax = mx[0];
	tile->ymax = mx[1];
	tile->zmax = mx[2];
	tile->floorcol = g_Terrain.floorcol;

	for (k = 0; k < 3; k++) {
		tile->vertices[k].x = v[k][0];
		tile->vertices[k].y = v[k][1];
		tile->vertices[k].z = v[k][2];
	}
}

/**
 * One baked box, as the two shapes the collision walks know: a block for
 * the sides, which is what stops a walker, a shot and a line of sight, and
 * a flat float tile for the top, because a block is never ground.
 */
static u8 *terrainPutBake(u8 *ptr, struct terrainbake *bake)
{
	struct geoblock *block = (struct geoblock *) ptr;
	struct geotilef *top = (struct geotilef *) (ptr + sizeof(struct geoblock));
	f64 windy = 0;
	s32 mn[2] = { 0, 0 };
	s32 mx[2] = { 0, 0 };
	s32 k;

	block->header.type = GEOTYPE_BLOCK;
	block->header.numvertices = 4;
	block->header.flags = GEOFLAG_WALL | GEOFLAG_BLOCK_SIGHT | GEOFLAG_BLOCK_SHOOT;
	block->ymin = bake->ymin;
	block->ymax = bake->ymax;

	for (k = 0; k < 4; k++) {
		f32 *p = bake->xz[k];
		f32 *q = bake->xz[(k + 1) % 4];

		block->vertices[k][0] = p[0];
		block->vertices[k][1] = p[1];
		windy += (f64) (p[1] - q[1]) * (p[0] + q[0]);
	}

	// the top goes round the same way terrainPutTri's tiles do
	for (k = 0; k < 4; k++) {
		f32 *p = bake->xz[windy < 0 ? (4 - k) % 4 : k];

		top->vertices[k].x = p[0];
		top->vertices[k].y = bake->ymax;
		top->vertices[k].z = p[1];
	}

	for (k = 1; k < 4; k++) {
		if (top->vertices[k].x < top->vertices[mn[0]].x) mn[0] = k;
		if (top->vertices[k].x > top->vertices[mx[0]].x) mx[0] = k;
		if (top->vertices[k].z < top->vertices[mn[1]].z) mn[1] = k;
		if (top->vertices[k].z > top->vertices[mx[1]].z) mx[1] = k;
	}

	top->header.type = GEOTYPE_TILE_F;
	top->header.numvertices = 4;
	top->header.flags = GEOFLAG_FLOOR1 | GEOFLAG_FLOOR2 | GEOFLAG_BLOCK_SIGHT | GEOFLAG_BLOCK_SHOOT;
	top->floortype = g_Terrain.floortype;
	top->xmin = mn[0];
	top->ymin = 0;
	top->zmin = mn[1];
	top->xmax = mx[0];
	top->ymax = 0;
	top->zmax = mx[1];
	top->floorcol = g_Terrain.floorcol;

	return ptr + TERRAIN_BAKESIZE;
}

static bool terrainBakeIsInRoom(struct terrainbake *bake, s32 cx, s32 cz)
{
	return cx >= bake->cx0 && cx <= bake->cx1 && cz >= bake->cz0 && cz <= bake->cz1;
}

static u8 *terrainMakeRoomTiles(s32 room)
{
	s32 per = g_Terrain.per;
	s32 cx = (room - 1) % g_Terrain.nc;
	s32 cz = (room - 1) / g_Terrain.nc;
	s32 half = g_Terrain.width / 2;
	u32 size = per * per * 2 * TERRAIN_TILESIZE;
	u8 *tiles;
	u8 *ptr;
	s32 i;
	s32 j;

	for (i = 0; i < g_Terrain.numbakes; i++) {
		if (terrainBakeIsInRoom(&g_Terrain.bakes[i], cx, cz)) {
			size += TERRAIN_BAKESIZE;
		}
	}

	tiles = sysMemZeroAlloc(size);
	ptr = tiles;

	if (!tiles) {
		return NULL;
	}

	for (j = cz * per; j < (cz + 1) * per; j++) {
		for (i = cx * per; i < (cx + 1) * per; i++) {
			s32 x0 = -half + i * g_Terrain.cell;
			s32 x1 = x0 + g_Terrain.cell;
			s32 z0 = -half + j * g_Terrain.cell;
			s32 z1 = z0 + g_Terrain.cell;
			s32 t1[3][3] = {
				{ x0, terrainHeightAt(i, j), z0 },
				{ x1, terrainHeightAt(i + 1, j), z0 },
				{ x1, terrainHeightAt(i + 1, j + 1), z1 } };
			s32 t2[3][3] = {
				{ x0, terrainHeightAt(i, j), z0 },
				{ x1, terrainHeightAt(i + 1, j + 1), z1 },
				{ x0, terrainHeightAt(i, j + 1), z1 } };

			terrainPutTri((struct geotilef *) ptr, t1);
			ptr += TERRAIN_TILESIZE;
			terrainPutTri((struct geotilef *) ptr, t2);
			ptr += TERRAIN_TILESIZE;
		}
	}

	for (i = 0; i < g_Terrain.numbakes; i++) {
		if (terrainBakeIsInRoom(&g_Terrain.bakes[i], cx, cz)) {
			ptr = terrainPutBake(ptr, &g_Terrain.bakes[i]);
		}
	}

	g_Terrain.roomsizes[room] = size;
	g_Terrain.tilebytes += size;
	g_Terrain.roomsmade++;

	return tiles;
}

bool terrainBakeBox(const f32 xz[4][2], f32 ymin, f32 ymax)
{
	struct terrainbake *bake;
	f32 half = g_Terrain.width / 2.0f;
	f32 xmin = xz[0][0];
	f32 xmax = xz[0][0];
	f32 zmin = xz[0][1];
	f32 zmax = xz[0][1];
	s32 cx;
	s32 cz;
	s32 k;

	if (!g_Terrain.active || ymax <= ymin) {
		return false;
	}

	for (k = 1; k < 4; k++) {
		if (xz[k][0] < xmin) xmin = xz[k][0];
		if (xz[k][0] > xmax) xmax = xz[k][0];
		if (xz[k][1] < zmin) zmin = xz[k][1];
		if (xz[k][1] > zmax) zmax = xz[k][1];
	}

	if (xmax < -half || xmin > half || zmax < -half || zmin > half) {
		return false; // not on the map at all
	}

	if (g_Terrain.numbakes >= g_Terrain.maxbakes) {
		s32 max = g_Terrain.maxbakes ? g_Terrain.maxbakes * 2 : 256;
		struct terrainbake *bakes = sysMemRealloc(g_Terrain.bakes, sizeof(struct terrainbake) * max);

		if (!bakes) {
			return false;
		}

		g_Terrain.bakes = bakes;
		g_Terrain.maxbakes = max;
	}

	bake = &g_Terrain.bakes[g_Terrain.numbakes++];

	for (k = 0; k < 4; k++) {
		bake->xz[k][0] = xz[k][0];
		bake->xz[k][1] = xz[k][1];
	}

	bake->ymin = ymin;
	bake->ymax = ymax;
	bake->cx0 = (s32) floorf((xmin + half) / g_Terrain.chunk);
	bake->cx1 = (s32) floorf((xmax + half) / g_Terrain.chunk);
	bake->cz0 = (s32) floorf((zmin + half) / g_Terrain.chunk);
	bake->cz1 = (s32) floorf((zmax + half) / g_Terrain.chunk);

	if (bake->cx0 < 0) bake->cx0 = 0;
	if (bake->cz0 < 0) bake->cz0 = 0;
	if (bake->cx1 > g_Terrain.nc - 1) bake->cx1 = g_Terrain.nc - 1;
	if (bake->cz1 > g_Terrain.nc - 1) bake->cz1 = g_Terrain.nc - 1;

	if (ymax > g_Terrain.ymax) {
		g_Terrain.bakesabove++;
	}

	// rooms it stands in that were made without it are made again when asked for
	for (cz = bake->cz0; cz <= bake->cz1; cz++) {
		for (cx = bake->cx0; cx <= bake->cx1; cx++) {
			s32 room = 1 + cz * g_Terrain.nc + cx;

			if (g_Terrain.roomtiles[room]) {
				sysMemFree(g_Terrain.roomtiles[room]);
				g_Terrain.roomtiles[room] = NULL;
				g_Terrain.tilebytes -= g_Terrain.roomsizes[room];
				g_Terrain.roomsizes[room] = 0;
				g_Terrain.roomsmade--;
			}
		}
	}

	tilesRenderInvalidate();

	return true;
}

s32 terrainGetNumBaked(void)
{
	return g_Terrain.numbakes;
}

void terrainGetRoomTiles(s32 room, u8 **start, u8 **end)
{
	*start = NULL;
	*end = NULL;

	if (!g_Terrain.active || room < 1 || room > g_Terrain.nc * g_Terrain.nc) {
		return;
	}

	if (!g_Terrain.roomtiles[room]) {
		g_Terrain.roomtiles[room] = terrainMakeRoomTiles(room);

		if (!g_Terrain.roomtiles[room]) {
			return;
		}
	}

	*start = g_Terrain.roomtiles[room];
	*end = *start + g_Terrain.roomsizes[room];
}

#endif

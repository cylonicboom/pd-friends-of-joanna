/*
 * mkterrain - a walkable, collision-only stage from a greyscale heightmap.
 *
 *   mkterrain heightmap.png [-c sidecar.json] [-o outdir] [-n name] [--grid]
 *
 * Writes three files, in ROM byte order, for the stage to name in modconfig:
 *
 *   bg_<name>.seg       a stub bg: rooms, portals and nothing to draw
 *   bg_<name>_tilesZ    the terrain as collision tiles, bucketed by room
 *   bg_<name>_padsZ     one pad, where the player spawns
 *
 * With --grid it writes the heights themselves in place of the first two:
 *
 *   bg_<name>_terrainZ  the grid, for a stage that names it as its terrainfile
 *   bg_<name>_padsZ     as above
 *
 * and the engine makes the rooms, the portals and each room's tiles from the
 * grid as it needs them. That is the only way past 655 m: a tile in a tiles
 * file has 16-bit vertices. The grid's layout is under makegrid() below.
 *
 * The tiles are the point. The bg exists because collision is looked up per
 * room (cdCollectGeoForCyl walks g_TileRooms[room]) and the room list of
 * anything that moves comes from the bg: its room boxes (bgFindRoomsByPos)
 * and its portals (bgFindEnteredRooms). So the map is cut into square chunks,
 * one room per chunk, with a portal on every edge two chunks share.
 *
 * The image is sampled at the grid corners, black low, white high. Image x
 * runs along world x and image y along world z, the map centred on the
 * origin. The sidecar (same path as the image, .json) carries everything
 * the image cannot: how tall white is, how wide the map is, what the floor
 * is made of. Every key is optional; the defaults are the 250 m prototype.
 *
 * Layouts are the engine's: tilesreset.c and struct geotilei for the tiles,
 * bgReset / bgBuildTables / bgLoadRoom for the bg, and
 * port/src/preprocess/file{bg,tiles,pads}.c for the field widths.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"
#include "parson.h"

#define BG_BASE 0x0f000000u

#define GEOFLAG_FLOOR1      0x0001
#define GEOFLAG_FLOOR2      0x0002
#define GEOFLAG_WALL        0x0004
#define GEOFLAG_BLOCK_SIGHT 0x0008
#define GEOFLAG_BLOCK_SHOOT 0x0010

#define PADFLAG_INTPOS       0x0001
#define PADFLAG_UPALIGNTOY   0x0004
#define PADFLAG_LOOKALIGNTOZ 0x0080

struct config {
	double low, high;       // height of black and of white, in units
	int width, cell, chunk; // map side, grid cell side, room side, in units
	double slopewall;       // degrees from flat past which a tile is a wall
	int floortype;
	int floorcol;
	double spawnx, spawnz;
	int below, above;       // how far a room box reaches under low and over high
	int grid;               // --grid: write the heights, not tiles and a bg
};

static void die(const char *fmt, const char *arg)
{
	fprintf(stderr, "mkterrain: ");
	fprintf(stderr, fmt, arg);
	fprintf(stderr, "\n");
	exit(1);
}

// ---------------------------------------------------------------------------
// big-endian byte buffer

struct buf {
	uint8_t *p;
	size_t len, cap;
};

static void bput(struct buf *b, const void *src, size_t n)
{
	if (b->len + n > b->cap) {
		b->cap = (b->len + n) * 2 + 256;
		b->p = realloc(b->p, b->cap);
		if (!b->p) die("out of memory%s", "");
	}
	if (src) {
		memcpy(b->p + b->len, src, n);
	} else {
		memset(b->p + b->len, 0, n);
	}
	b->len += n;
}

static void b8(struct buf *b, uint32_t v)  { uint8_t c = v; bput(b, &c, 1); }
static void b16(struct buf *b, uint32_t v) { uint8_t c[2] = { v >> 8, v }; bput(b, c, 2); }
static void b32(struct buf *b, uint32_t v) { uint8_t c[4] = { v >> 24, v >> 16, v >> 8, v }; bput(b, c, 4); }

static void bf32(struct buf *b, float f)
{
	uint32_t v;
	memcpy(&v, &f, 4);
	b32(b, v);
}

static void balign(struct buf *b, size_t a)
{
	while (b->len % a) {
		b8(b, 0);
	}
}

static void bpatch32(struct buf *b, size_t at, uint32_t v)
{
	b->p[at] = v >> 24;
	b->p[at + 1] = v >> 16;
	b->p[at + 2] = v >> 8;
	b->p[at + 3] = v;
}

// A 1173 segment: 0x11 0x73, the inflated length in three bytes, raw deflate.
static void rzip(struct buf *out, const uint8_t *src, size_t n)
{
	z_stream zs;
	uint8_t *tmp;
	uLong bound;

	memset(&zs, 0, sizeof(zs));
	if (deflateInit2(&zs, 9, Z_DEFLATED, -15, 9, Z_DEFAULT_STRATEGY) != Z_OK) {
		die("deflateInit2 failed%s", "");
	}
	bound = deflateBound(&zs, n) + 16;
	tmp = malloc(bound);
	zs.next_in = (Bytef *) src;
	zs.avail_in = n;
	zs.next_out = tmp;
	zs.avail_out = bound;
	if (deflate(&zs, Z_FINISH) != Z_STREAM_END) {
		die("deflate failed%s", "");
	}
	b8(out, 0x11);
	b8(out, 0x73);
	b8(out, n >> 16);
	b8(out, n >> 8);
	b8(out, n);
	bput(out, tmp, zs.total_out);
	deflateEnd(&zs);
	free(tmp);
}

static void writefile(const char *dir, const char *name, const struct buf *b)
{
	char path[1024];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	f = fopen(path, "wb");
	if (!f || fwrite(b->p, 1, b->len, f) != b->len) {
		die("cannot write %s", path);
	}
	fclose(f);
	printf("  %-28s %7zu bytes\n", name, b->len);
}

// ---------------------------------------------------------------------------
// sidecar

static double num(JSON_Object *o, const char *key, double def)
{
	if (o && json_object_has_value_of_type(o, key, JSONNumber)) {
		return json_object_get_number(o, key);
	}
	if (o && json_object_has_value_of_type(o, key, JSONString)) {
		return (double) strtol(json_object_get_string(o, key), NULL, 0); // "0xfff"
	}
	return def;
}

static void readconfig(const char *path, struct config *c)
{
	JSON_Value *root = json_parse_file_with_comments(path);
	JSON_Object *o = root ? json_value_get_object(root) : NULL;
	JSON_Array *spawn;

	if (!root) {
		printf("  no sidecar at %s, using defaults\n", path);
	} else if (!o) {
		die("%s is not a json object", path);
	}

	c->low = num(o, "low", 0);
	c->high = num(o, "high", 2000);
	c->width = (int) num(o, "width", 25000);
	c->cell = (int) num(o, "cell", 500);
	c->chunk = (int) num(o, "chunk", 2500);
	c->slopewall = num(o, "slope_wall_degrees", 50);
	c->floortype = (int) num(o, "floortype", 2);
	c->floorcol = (int) num(o, "floorcol", 0xfff);
	c->below = (int) num(o, "room_below", 500);
	c->above = (int) num(o, "room_above", 10000);
	c->spawnx = 0;
	c->spawnz = 0;

	spawn = o ? json_object_get_array(o, "spawn") : NULL;
	if (spawn && json_array_get_count(spawn) == 2) {
		c->spawnx = json_array_get_number(spawn, 0);
		c->spawnz = json_array_get_number(spawn, 1);
	}

	if (c->cell <= 0 || c->chunk % c->cell || c->width % c->chunk) {
		die("width must be a whole number of chunks and chunk a whole number of cells%s", "");
	}
	if (!c->grid && c->width / 2 > 32767) {
		die("width does not fit s16 tile vertices (65534 at most); use --grid%s", "");
	}
	if (c->high < c->low || c->low - c->below < -32768 || c->high + c->above > 32767) {
		die("low/high (with room_below/room_above) must be ordered and fit s16%s", "");
	}
	if (!c->grid && (c->width / c->chunk) * (c->width / c->chunk) > 511) {
		die("more than 511 rooms: a pad's room field is ten bits, signed; use --grid%s", "");
	}
	if ((long) (c->width / c->chunk) * (c->width / c->chunk) > 32766) {
		die("more than 32766 rooms: a room number is an s16%s", "");
	}
	if (fabs(c->spawnx) >= c->width / 2 || fabs(c->spawnz) >= c->width / 2) {
		die("spawn is off the map%s", "");
	}
}

// ---------------------------------------------------------------------------
// heights

static int g_N;      // cells per side
static int16_t *g_H; // (g_N + 1) squared corner heights, row = z

static int hat(int i, int j) { return g_H[j * (g_N + 1) + i]; }

static void sampleimage(const char *path, const struct config *c)
{
	int w, h, comp, i, j;
	stbi_us *img = stbi_load_16(path, &w, &h, &comp, 1);

	if (!img) die("cannot read %s as a png", path);

	g_N = c->width / c->cell;
	g_H = malloc(sizeof(int16_t) * (g_N + 1) * (g_N + 1));

	for (j = 0; j <= g_N; j++) {
		for (i = 0; i <= g_N; i++) {
			// bilinear, corners of the grid on the corners of the image
			double u = (double) i / g_N * (w - 1);
			double v = (double) j / g_N * (h - 1);
			int x0 = (int) u, y0 = (int) v;
			int x1 = x0 + 1 < w ? x0 + 1 : x0;
			int y1 = y0 + 1 < h ? y0 + 1 : y0;
			double fx = u - x0, fy = v - y0;
			double top = img[y0 * w + x0] * (1 - fx) + img[y0 * w + x1] * fx;
			double bot = img[y1 * w + x0] * (1 - fx) + img[y1 * w + x1] * fx;
			double grey = (top * (1 - fy) + bot * fy) / 65535.0;

			g_H[j * (g_N + 1) + i] = (int16_t) lround(c->low + grey * (c->high - c->low));
		}
	}

	printf("  %s: %dx%d, %d channel%s, sampled to %dx%d corners\n",
			path, w, h, comp, comp == 1 ? "" : "s", g_N + 1, g_N + 1);
	stbi_image_free(img);
}

#define SPAWN_CLEARANCE 50 // units the spawn pad sits above the ground

// Height of the tile surface at a world position. Each cell is split along
// the diagonal from its low-x low-z corner, the same split the tiles use.
static double groundat(const struct config *c, double x, double z)
{
	double gx = (x + c->width / 2.0) / c->cell;
	double gz = (z + c->width / 2.0) / c->cell;
	int i = (int) gx, j = (int) gz;
	double fx, fz, a, b, cc, d;

	if (i >= g_N) i = g_N - 1;
	if (j >= g_N) j = g_N - 1;
	fx = gx - i;
	fz = gz - j;
	a = hat(i, j);
	b = hat(i + 1, j);
	cc = hat(i + 1, j + 1);
	d = hat(i, j + 1);

	return fx >= fz ? a + fx * (b - a) + fz * (cc - b) : a + fz * (d - a) + fx * (cc - d);
}

// ---------------------------------------------------------------------------
// tiles

static int g_NumFloor, g_NumWall;

static void puttri(struct buf *b, const struct config *c, int v[3][3])
{
	double ex[3], fx[3], n[3], len, angle, windy = 0;
	int k, a, t, mn[3] = { 0, 0, 0 }, mx[3] = { 0, 0, 0 };
	uint16_t flags;

	// Floors in shipped tiles wind so this sum is positive; follow them.
	for (k = 0; k < 3; k++) {
		int *p = v[k], *q = v[(k + 1) % 3];
		windy += (double) (p[2] - q[2]) * (p[0] + q[0]);
	}
	if (windy < 0) {
		for (a = 0; a < 3; a++) {
			t = v[1][a];
			v[1][a] = v[2][a];
			v[2][a] = t;
		}
	}

	for (a = 0; a < 3; a++) {
		ex[a] = v[1][a] - v[0][a];
		fx[a] = v[2][a] - v[0][a];
	}
	n[0] = ex[1] * fx[2] - ex[2] * fx[1];
	n[1] = ex[2] * fx[0] - ex[0] * fx[2];
	n[2] = ex[0] * fx[1] - ex[1] * fx[0];
	len = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
	angle = acos(fabs(n[1]) / len) * 180.0 / M_PI;

	if (angle > c->slopewall) {
		flags = GEOFLAG_WALL | GEOFLAG_BLOCK_SIGHT | GEOFLAG_BLOCK_SHOOT;
		g_NumWall++;
	} else {
		flags = GEOFLAG_FLOOR1 | GEOFLAG_FLOOR2 | GEOFLAG_BLOCK_SIGHT | GEOFLAG_BLOCK_SHOOT;
		g_NumFloor++;
	}

	// min/max are indexes of the vertex holding each extreme
	for (k = 1; k < 3; k++) {
		for (a = 0; a < 3; a++) {
			if (v[k][a] < v[mn[a]][a]) mn[a] = k;
			if (v[k][a] > v[mx[a]][a]) mx[a] = k;
		}
	}

	b8(b, 0); // GEOTYPE_TILE_I
	b8(b, 3);
	b16(b, flags);
	b16(b, c->floortype);
	b8(b, mn[0]); b8(b, mn[1]); b8(b, mn[2]);
	b8(b, mx[0]); b8(b, mx[1]); b8(b, mx[2]);
	b16(b, c->floorcol);
	for (k = 0; k < 3; k++) {
		b16(b, v[k][0]);
		b16(b, v[k][1]);
		b16(b, v[k][2]);
	}
}

static void maketiles(struct buf *file, const struct config *c)
{
	struct buf raw = { 0 };
	int nc = c->width / c->chunk;   // chunks per side
	int per = c->chunk / c->cell;   // cells per chunk side
	int numrooms = nc * nc + 1;     // slot 0 is the room nothing is in
	int half = c->width / 2;
	int cx, cz, i, j, room;

	b32(&raw, numrooms);
	bput(&raw, NULL, 4 * (numrooms + 1));
	bpatch32(&raw, 4, raw.len); // room 0: empty

	for (cz = 0; cz < nc; cz++) {
		for (cx = 0; cx < nc; cx++) {
			room = 1 + cz * nc + cx;
			bpatch32(&raw, 4 + 4 * room, raw.len);

			for (j = cz * per; j < (cz + 1) * per; j++) {
				for (i = cx * per; i < (cx + 1) * per; i++) {
					int x0 = -half + i * c->cell, x1 = x0 + c->cell;
					int z0 = -half + j * c->cell, z1 = z0 + c->cell;
					int t1[3][3] = {
						{ x0, hat(i, j), z0 }, { x1, hat(i + 1, j), z0 }, { x1, hat(i + 1, j + 1), z1 } };
					int t2[3][3] = {
						{ x0, hat(i, j), z0 }, { x1, hat(i + 1, j + 1), z1 }, { x0, hat(i, j + 1), z1 } };

					puttri(&raw, c, t1);
					puttri(&raw, c, t2);
				}
			}
		}
	}

	bpatch32(&raw, 4 + 4 * numrooms, raw.len);
	balign(&raw, 16);
	rzip(file, raw.p, raw.len);
	free(raw.p);
}

// ---------------------------------------------------------------------------
// bg

// An empty room, byte for byte the shape of the empty rooms that already
// ship (bg_azt has four): a gfxdata header with every pointer null, no
// blocks, and one end command. bgLoadRoom reads and inflates every room that
// comes on screen, so each room has to have a block even with nothing in it.
static void makeroomblock(struct buf *out)
{
	struct buf r = { 0 };

	b32(&r, 0);          // vertices
	b32(&r, 0);          // colours
	b32(&r, 0);          // opablocks
	b32(&r, 0);          // xlublocks
	b16(&r, 0xffff);     // lightsindex
	b16(&r, 0);          // numlights
	b16(&r, 0);          // numvertices
	b16(&r, 0);          // numcolours
	b32(&r, 0xb8000000); // gSPEndDisplayList
	b32(&r, 0);

	rzip(out, r.p, r.len);
	balign(out, 4);
	free(r.p);
}

static void makebg(struct buf *file, const struct config *c)
{
	struct buf prim = { 0 }, blocks = { 0 }, sec = { 0 }, zprim = { 0 };
	int nc = c->width / c->chunk;
	int nrooms = nc * nc;
	int half = c->width / 2;
	float ylo = (float) (c->low - c->below);
	float yhi = (float) (c->high + c->above);
	size_t roomtable, at;
	uint32_t addr;
	int r, cx, cz, n;

	// Primary: six pointers, the room table, the bgcmds, the portals.
	b32(&prim, 0);
	b32(&prim, BG_BASE + 0x18);
	b32(&prim, 0); // portals, patched below
	b32(&prim, 0); // bgcmds, patched below
	b32(&prim, 0); // lights: none
	b32(&prim, 0);

	// Room 0, rooms 1..n, an end entry whose address is where the last block
	// stops, and a null entry that ends the table.
	roomtable = prim.len;
	for (r = 0; r <= nrooms + 2; r++) {
		float x = 0, z = 0;

		if (r >= 1 && r <= nrooms) {
			x = -half + ((r - 1) % nc) * c->chunk + c->chunk / 2.0f;
			z = -half + ((r - 1) / nc) * c->chunk + c->chunk / 2.0f;
		}
		b32(&prim, 0); // block address, patched below
		bf32(&prim, x);
		bf32(&prim, 0);
		bf32(&prim, z);
		b8(&prim, 0x80); // brightness min, max
		b8(&prim, 0xff);
		b16(&prim, 0);
	}

	// bgcmds: the port's loader converts these unconditionally, so the list
	// has to be there. One end command, which is what most stages ship.
	bpatch32(&prim, 12, BG_BASE + prim.len);
	b8(&prim, 0);
	b8(&prim, 1);
	b16(&prim, 0);
	b32(&prim, 0);

	// Portals: one upright quad on every edge two chunks share.
	bpatch32(&prim, 8, BG_BASE + prim.len);
	n = 0;
	for (cz = 0; cz < nc; cz++) {
		for (cx = 0; cx + 1 < nc; cx++) {
			b16(&prim, ++n);
			b16(&prim, 1 + cz * nc + cx);
			b16(&prim, 1 + cz * nc + cx + 1);
			b16(&prim, 0);
		}
	}
	for (cz = 0; cz + 1 < nc; cz++) {
		for (cx = 0; cx < nc; cx++) {
			b16(&prim, ++n);
			b16(&prim, 1 + cz * nc + cx);
			b16(&prim, 1 + (cz + 1) * nc + cx);
			b16(&prim, 0);
		}
	}
	bput(&prim, NULL, 8);

	for (cz = 0; cz < nc; cz++) {
		for (cx = 0; cx + 1 < nc; cx++) {
			float x = -half + (cx + 1) * c->chunk;
			float z0 = -half + cz * c->chunk, z1 = z0 + c->chunk;

			b32(&prim, 4 << 24);
			bf32(&prim, x); bf32(&prim, ylo); bf32(&prim, z0);
			bf32(&prim, x); bf32(&prim, ylo); bf32(&prim, z1);
			bf32(&prim, x); bf32(&prim, yhi); bf32(&prim, z1);
			bf32(&prim, x); bf32(&prim, yhi); bf32(&prim, z0);
		}
	}
	for (cz = 0; cz + 1 < nc; cz++) {
		for (cx = 0; cx < nc; cx++) {
			float z = -half + (cz + 1) * c->chunk;
			float x0 = -half + cx * c->chunk, x1 = x0 + c->chunk;

			b32(&prim, 4 << 24);
			bf32(&prim, x0); bf32(&prim, ylo); bf32(&prim, z);
			bf32(&prim, x1); bf32(&prim, ylo); bf32(&prim, z);
			bf32(&prim, x1); bf32(&prim, yhi); bf32(&prim, z);
			bf32(&prim, x0); bf32(&prim, yhi); bf32(&prim, z);
		}
	}
	b32(&prim, 0); // a count of zero ends the vertex lists
	balign(&prim, 16);

	// Room blocks. A block's address is where it would sit if the blocks
	// followed the inflated primary data, and each is as long as its
	// compressed bytes.
	addr = BG_BASE + prim.len;
	for (r = 1; r <= nrooms; r++) {
		at = blocks.len;
		bpatch32(&prim, roomtable + r * 0x14, addr);
		makeroomblock(&blocks);
		addr += blocks.len - at;
	}
	bpatch32(&prim, roomtable + (nrooms + 1) * 0x14, addr);

	// Section 1: header, compressed primary, blocks.
	rzip(&zprim, prim.p, prim.len);
	b32(file, prim.len);
	b32(file, 0); // section 1 compressed size, patched below
	b32(file, zprim.len);
	bput(file, zprim.p, zprim.len);
	bput(file, blocks.p, blocks.len);
	balign(file, 4);
	bpatch32(file, 4, file->len - 12);

	// Section 2: the texture list. Empty.
	sec.len = 0;
	rzip(&sec, NULL, 0);
	b16(file, 0x8000);
	b16(file, sec.len);
	bput(file, sec.p, sec.len);

	// Section 3: a box, a block size and a light count for each room.
	{
		struct buf raw = { 0 };

		for (r = 1; r <= nrooms; r++) {
			b16(&raw, -c->chunk / 2);
			b16(&raw, (int) ylo);
			b16(&raw, -c->chunk / 2);
			b16(&raw, c->chunk / 2);
			b16(&raw, (int) yhi);
			b16(&raw, c->chunk / 2);
		}
		for (r = 1; r <= nrooms; r++) {
			b16(&raw, 2); // in units of 0x10, plus 0x100 in the loader; 2 is what shipped empty rooms carry
		}
		for (r = 1; r <= nrooms; r++) {
			b8(&raw, 0);
		}

		sec.len = 0;
		rzip(&sec, raw.p, raw.len);
		b16(file, 0x8000 | raw.len);
		b16(file, sec.len);
		bput(file, sec.p, sec.len);
		free(raw.p);
	}

	balign(file, 16);
	printf("  %d rooms, %d portals\n", nrooms, n);
	free(prim.p);
	free(blocks.p);
	free(zprim.p);
	free(sec.p);
}

// ---------------------------------------------------------------------------
// grid

/*
 * bg_<name>_terrainZ, a 1173 segment, big-endian:
 *
 *   0x00  u32  'PDTG'
 *   0x04  u32  version (1)
 *   0x08  s32  width      map side, units
 *   0x0c  s32  cell       cell side
 *   0x10  s32  chunk      room side
 *   0x14  s32  cells      cells per side; the grid is (cells + 1) squared
 *   0x18  s32  ymin       bottom of every room box
 *   0x1c  s32  ymax       top of every room box
 *   0x20  f32  slopewall  degrees from flat past which a tile is a wall
 *   0x24  u16  floortype
 *   0x26  u16  floorcol
 *   0x28  s16  heights[(cells + 1) * (cells + 1)], row by row, a row along x
 *
 * Rooms are numbered from 1, row by row, a row along x, the way maketiles
 * numbers them. A cell is split along the diagonal from its low-x low-z
 * corner. Whatever reads this has to make the tiles maketiles would.
 */
static void makegrid(struct buf *file, const struct config *c)
{
	struct buf raw = { 0 };
	int n = (g_N + 1) * (g_N + 1);
	int i;

	b32(&raw, 0x50445447);
	b32(&raw, 1);
	b32(&raw, c->width);
	b32(&raw, c->cell);
	b32(&raw, c->chunk);
	b32(&raw, g_N);
	b32(&raw, (int) (c->low - c->below));
	b32(&raw, (int) (c->high + c->above));
	bf32(&raw, (float) c->slopewall);
	b16(&raw, c->floortype);
	b16(&raw, c->floorcol);

	for (i = 0; i < n; i++) {
		b16(&raw, g_H[i]);
	}

	balign(&raw, 16);
	rzip(file, raw.p, raw.len);
	printf("  %dx%d heights, %d rooms of %d units\n", g_N + 1, g_N + 1,
			(c->width / c->chunk) * (c->width / c->chunk), c->chunk);
	free(raw.p);
}

// ---------------------------------------------------------------------------
// pads

static void makepads(struct buf *file, const struct config *c)
{
	struct buf raw = { 0 };
	int nc = c->width / c->chunk;
	int half = c->width / 2;
	int cx = (int) ((c->spawnx + half) / c->chunk);
	int cz = (int) ((c->spawnz + half) / c->chunk);
	int room = 1 + cz * nc + cx;
	// The engine looks for ground strictly below a spawn pad, so the pad sits
	// a little above the surface. On the surface, or rounded down to a hair
	// under it, the player gets no ground and is dropped to the death plane.
	int y = (int) ceil(groundat(c, c->spawnx, c->spawnz)) + SPAWN_CLEARANCE;
	uint32_t flags = PADFLAG_UPALIGNTOY | PADFLAG_LOOKALIGNTOZ;
	int intpos = fabs(c->spawnx) <= 32767 && fabs(c->spawnz) <= 32767;
	int packedroom = room <= 511 ? room : 0x3ff; // -1: the engine finds it at load

	if (intpos) {
		flags |= PADFLAG_INTPOS;
	}

	b32(&raw, 1); // pads
	b32(&raw, 0); // covers
	b32(&raw, 0); // waypoints, patched below
	b32(&raw, 0); // waygroups
	b32(&raw, 0); // cover
	b16(&raw, 0); // pad 0's offset, patched below
	balign(&raw, 4);

	raw.p[20] = raw.len >> 8;
	raw.p[21] = raw.len;
	b32(&raw, flags << 14 | packedroom << 4);

	if (intpos) {
		b16(&raw, (int) lround(c->spawnx));
		b16(&raw, y);
		b16(&raw, (int) lround(c->spawnz));
		b16(&raw, 0);
	} else {
		bf32(&raw, (float) c->spawnx);
		bf32(&raw, (float) y);
		bf32(&raw, (float) c->spawnz);
	}

	bpatch32(&raw, 8, raw.len);
	b32(&raw, 0xffffffff); // no waypoints: the terminator alone
	bput(&raw, NULL, 12);

	bpatch32(&raw, 12, raw.len);
	bput(&raw, NULL, 12);  // no waygroups

	bpatch32(&raw, 16, raw.len);
	balign(&raw, 16);

	rzip(file, raw.p, raw.len);
	printf("  spawn pad 0 at (%d, %d, %d) in room %d\n",
			(int) lround(c->spawnx), y, (int) lround(c->spawnz), room);
	free(raw.p);
}

// ---------------------------------------------------------------------------

int main(int argc, char **argv)
{
	const char *image = NULL, *sidecar = NULL, *outdir = ".", *name = NULL;
	char sidecarbuf[1024], namebuf[256], fname[320];
	struct config c;
	struct buf tiles = { 0 }, bg = { 0 }, pads = { 0 };
	char *dot;
	const char *slash;
	int i, grid = 0;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-c") && i + 1 < argc) {
			sidecar = argv[++i];
		} else if (!strcmp(argv[i], "-o") && i + 1 < argc) {
			outdir = argv[++i];
		} else if (!strcmp(argv[i], "-n") && i + 1 < argc) {
			name = argv[++i];
		} else if (!strcmp(argv[i], "--grid")) {
			grid = 1;
		} else if (argv[i][0] != '-' && !image) {
			image = argv[i];
		} else {
			image = NULL;
			break;
		}
	}

	if (!image) {
		fprintf(stderr, "usage: mkterrain heightmap.png [-c sidecar.json] [-o outdir] [-n name] [--grid]\n");
		return 2;
	}

	if (!sidecar) {
		snprintf(sidecarbuf, sizeof(sidecarbuf) - 5, "%s", image);
		dot = strrchr(sidecarbuf, '.');
		strcpy(dot ? dot : sidecarbuf + strlen(sidecarbuf), ".json");
		sidecar = sidecarbuf;
	}

	if (!name) {
		slash = strrchr(image, '/');
		snprintf(namebuf, sizeof(namebuf), "%s", slash ? slash + 1 : image);
		dot = strrchr(namebuf, '.');
		if (dot) *dot = '\0';
		name = namebuf;
	}

	printf("mkterrain: %s\n", name);
	c.grid = grid;
	readconfig(sidecar, &c);
	sampleimage(image, &c);

	if (grid) {
		makegrid(&bg, &c);
		makepads(&pads, &c);
		snprintf(fname, sizeof(fname), "bg_%s_terrainZ", name);
		writefile(outdir, fname, &bg);
	} else {
		maketiles(&tiles, &c);
		printf("  %d tiles: %d floor, %d wall (steeper than %g degrees)\n",
				g_NumFloor + g_NumWall, g_NumFloor, g_NumWall, c.slopewall);
		makebg(&bg, &c);
		makepads(&pads, &c);

		snprintf(fname, sizeof(fname), "bg_%s.seg", name);
		writefile(outdir, fname, &bg);
		snprintf(fname, sizeof(fname), "bg_%s_tilesZ", name);
		writefile(outdir, fname, &tiles);
	}
	snprintf(fname, sizeof(fname), "bg_%s_padsZ", name);
	writefile(outdir, fname, &pads);

	return 0;
}

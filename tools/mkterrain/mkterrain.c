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
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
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

	// the sidecar's "scatter" block; see scatter() for what each one does
	struct {
		int on;
		int seed;
		int block;          // one node per block x block chunks
		double *placed;     // or nodes at these x,z pairs
		int numplaced;
		double height;      // a node's height above the ground under it
		double cone;        // half angle of its cone, degrees from straight down
		int rays;           // rays per node
		double spacing;     // least distance between two pads
		double maxslope;    // steepest ground a pad may sit on, degrees
		int cmin, cmax;     // pads per chunk, at least and at most
		double target;      // pads per chunk, averaged over the map; may be a fraction
		int attempts;       // rounds of filling chunks or blocks that are short
		int bsize;          // a block is bsize x bsize chunks
		int bmin;           // least pads in any block; 0 for no rule
	} sc;

	// the sidecar's "nav" block; see makenav()
	struct {
		int on;
		int per;            // waypoints per chunk, each way
		double maxslope;    // steepest ground a character is sent over, degrees
		int group;          // a waygroup is group x group chunks
	} nav;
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

	// "scatter": present turns it on. Every key in it has a default.
	{
		JSON_Object *so = o ? json_object_get_object(o, "scatter") : NULL;
		JSON_Object *per = so ? json_object_get_object(so, "per_chunk") : NULL;
		JSON_Array *placed = so ? json_object_get_array(so, "nodes") : NULL;
		double target = num(per, "target", 1);
		int nc = c->chunk > 0 ? c->width / c->chunk : 1;
		size_t k;

		memset(&c->sc, 0, sizeof(c->sc));
		c->sc.on = so != NULL;
		c->sc.seed = (int) num(so, "seed", 1);
		c->sc.block = 8;
		c->sc.height = num(so, "node_height", 30000);
		c->sc.cone = num(so, "cone_degrees", 45);
		c->sc.spacing = num(so, "min_spacing", 1200);
		c->sc.maxslope = num(so, "max_slope_degrees", 30);
		c->sc.cmin = (int) num(per, "min", 0);
		c->sc.cmax = (int) num(per, "max", 3);
		c->sc.attempts = (int) num(so, "attempts", 8);
		{
			// "per_block": a floor over a bigger square than one chunk, so the
			// map has no empty stretches but pads can still clump inside it.
			// By default half of what an even spread would put there.
			JSON_Object *pb = so ? json_object_get_object(so, "per_block") : NULL;
			c->sc.bsize = (int) num(pb, "chunks", 4);
			if (c->sc.bsize < 1) c->sc.bsize = 1;
			c->sc.bmin = (int) num(pb, "min", floor(target * c->sc.bsize * c->sc.bsize / 2));
		}
		c->sc.target = target;

		if (placed) {
			// "nodes": [[x, z], ...] puts them by hand
			c->sc.numplaced = (int) json_array_get_count(placed);
			c->sc.placed = malloc(sizeof(double) * 2 * (c->sc.numplaced + 1));
			for (k = 0; k < (size_t) c->sc.numplaced; k++) {
				JSON_Array *xz = json_array_get_array(placed, k);
				if (!xz || json_array_get_count(xz) != 2) die("scatter: each node is [x, z]%s", "");
				c->sc.placed[k * 2] = json_array_get_number(xz, 0);
				c->sc.placed[k * 2 + 1] = json_array_get_number(xz, 1);
				if (fabs(c->sc.placed[k * 2]) >= c->width / 2 || fabs(c->sc.placed[k * 2 + 1]) >= c->width / 2) {
					die("scatter: a node is off the map%s", "");
				}
			}
		} else if (so && json_object_has_value_of_type(so, "nodes", JSONNumber)) {
			// "nodes": N spreads about N of them, one to a block of chunks
			double n = json_object_get_number(so, "nodes");
			c->sc.block = n >= 1 ? (int) ceil(nc / sqrt(n)) : nc;
		}

		if (c->sc.block < 1) c->sc.block = 1;
		// enough rays that a node's share of the map reaches the target with
		// room for the ones the rules turn down
		c->sc.rays = (int) num(so, "rays_per_node", ceil(target * c->sc.block * c->sc.block * 4));

		if (c->sc.on && (c->sc.cone <= 0 || c->sc.cone >= 89 || c->sc.height <= 0 || c->sc.spacing < 0
				|| c->sc.cmin < 0 || c->sc.cmax < c->sc.cmin || c->sc.cmax < 1 || target < c->sc.cmin || target > c->sc.cmax)) {
			die("scatter: cone_degrees is 0 to 89, node_height above 0, and per_chunk min <= target <= max%s", "");
		}
	}

	{
		JSON_Object *no = o ? json_object_get_object(o, "nav") : NULL;

		c->nav.on = no != NULL;
		c->nav.per = (int) num(no, "per_chunk", 2);
		// just short of where the ground turns into wall, by default: a
		// character can walk anything the player can
		c->nav.maxslope = num(no, "max_slope_degrees", c->slopewall - 2);
		c->nav.group = (int) num(no, "group_chunks", 4);

		if (c->nav.on && (c->nav.per < 1 || c->nav.per > 8 || c->nav.group < 1
				|| c->nav.maxslope <= 0 || c->nav.maxslope >= 90)) {
			die("nav: per_chunk is 1 to 8, group_chunks at least 1, max_slope_degrees 0 to 90%s", "");
		}
	}

	if (c->cell <= 0 || c->chunk % c->cell || c->width % c->chunk) {
		die("width must be a whole number of chunks and chunk a whole number of cells%s", "");
	}
	if (!c->grid && c->width / 2 > 32767) {
		die("width does not fit s16 tile vertices (65534 at most); use --grid%s", "");
	}
	// a grid's room boxes are 32-bit, so room_above can make room for things
	// taller than the ground can be; the heights themselves are s16 either way
	if (c->high < c->low || c->low - c->below < -32768 || c->high > 32767
			|| (!c->grid && c->high + c->above > 32767)) {
		die("low/high (with room_below, and room_above unless --grid) must be ordered and fit s16%s", "");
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
// scatter: pads placed by casting rays down at the ground
//
// A node is a point above the map. Each node fires rays in a cone pointing
// straight down; where a ray meets the ground is a candidate pad. Rays spread
// as they travel, so pads are densest under a node and thin out toward the
// edge of its cone, and ground a ridge hides from the node gets none.
//
// A candidate becomes a pad if the ground there is not too steep, no pad is
// closer than min_spacing, and its chunk is not already full. Then any chunk
// still under its minimum gets a low node of its own and more rays, up to
// `attempts` times. What is still short after that is reported, not hidden:
// a chunk of cliff cannot be filled by trying harder.
//
// The same image, sidecar and seed always give the same pads.

// A pad number is an s16 in the engine. Past 64 KiB of pads the file's offset
// table is written wide (see makepads), which needs this port's converter.
#define SCATTER_MAXPADS 32000
#define PADS_NARROWMAX  65535

struct scatterpad {
	double x, y, z;
	int node;
};

struct scatternode {
	double x, y, z;
	double half; // half angle of the cone, radians
	int extra;   // added to fill a chunk that was short
};

static struct scatterpad *g_Pads;
static int g_NumPads, g_CapPads;
static struct scatternode *g_Nodes;
static int g_NumNodes, g_CapNodes;
static int *g_ChunkPads;     // pads per chunk
static int *g_ChunkSteep;    // candidates per chunk turned down for slope
static int *g_BlockPads;     // pads per block
static size_t g_PadBytes;    // what the pads cost in the file so far
static uint64_t g_Rng;
static int g_Thinned;         // pads taken back out to make room
static int g_Full;            // the pads file filled up at some point

static double rnd(void)
{
	// xorshift64*: small, and the same on every machine
	g_Rng ^= g_Rng >> 12;
	g_Rng ^= g_Rng << 25;
	g_Rng ^= g_Rng >> 27;
	return (double) ((g_Rng * 2685821657736338717ULL) >> 11) / 9007199254740992.0;
}

static int chunkof(const struct config *c, double x, double z)
{
	int nc = c->width / c->chunk;
	int cx = (int) ((x + c->width / 2.0) / c->chunk);
	int cz = (int) ((z + c->width / 2.0) / c->chunk);

	if (cx < 0) cx = 0;
	if (cz < 0) cz = 0;
	if (cx >= nc) cx = nc - 1;
	if (cz >= nc) cz = nc - 1;

	return cz * nc + cx;
}

static int blockofchunk(const struct config *c, int ch)
{
	int nc = c->width / c->chunk;
	int nb = (nc + c->sc.bsize - 1) / c->sc.bsize;

	return (ch / nc / c->sc.bsize) * nb + (ch % nc) / c->sc.bsize;
}

// A pad's position is packed as s16s where they hold it. A grid stage's pads
// are always floats: the game moves pads once things are baked into the
// terrain, onto roofs that can be higher than an s16 reaches.
static int g_FloatPads;

static size_t padsize(double x, double z)
{
	// offset table entry, header, then s16 or f32 position
	return 2 + 4 + (!g_FloatPads && fabs(x) <= 32767 && fabs(z) <= 32767 ? 8 : 12);
}

static double slopeat(const struct config *c, double x, double z)
{
	double half = c->width / 2.0 - 2;
	double x0 = x > half - 1 ? x - 1 : x, z0 = z > half - 1 ? z - 1 : z;
	double h = groundat(c, x0, z0);
	double dx = groundat(c, x0 + 1, z0) - h;
	double dz = groundat(c, x0, z0 + 1) - h;

	return atan(sqrt(dx * dx + dz * dz)) * 180.0 / M_PI;
}

static void addnode(double x, double y, double z, double half, int extra)
{
	if (g_NumNodes == g_CapNodes) {
		g_CapNodes = g_CapNodes * 2 + 64;
		g_Nodes = realloc(g_Nodes, sizeof(*g_Nodes) * g_CapNodes);
		if (!g_Nodes) die("out of memory%s", "");
	}
	g_Nodes[g_NumNodes].x = x;
	g_Nodes[g_NumNodes].y = y;
	g_Nodes[g_NumNodes].z = z;
	g_Nodes[g_NumNodes].half = half;
	g_Nodes[g_NumNodes].extra = extra;
	g_NumNodes++;
}

// Where a ray from a node meets the ground. 0 if it leaves the map first.
static int castray(const struct config *c, const struct scatternode *n, double *hx, double *hz)
{
	// uniform over the cone's solid angle
	double cosmin = cos(n->half);
	double cosa = 1 - rnd() * (1 - cosmin);
	double sina = sqrt(1 - cosa * cosa);
	double phi = rnd() * 2 * M_PI;
	double dx = sina * cos(phi), dy = -cosa, dz = sina * sin(phi);
	double half = c->width / 2.0 - 1;
	double step = c->cell / 2.0;
	double t0 = 0, t1 = 0;
	int k;

	for (;;) {
		double x = n->x + dx * t1, y = n->y + dy * t1, z = n->z + dz * t1;

		if (fabs(x) > half || fabs(z) > half || y < c->low - 1) {
			return 0;
		}
		if (y <= groundat(c, x, z)) {
			break;
		}
		t0 = t1;
		t1 += step;
	}

	for (k = 0; k < 12; k++) {
		double t = (t0 + t1) / 2;

		if (n->y + dy * t <= groundat(c, n->x + dx * t, n->z + dz * t)) {
			t1 = t;
		} else {
			t0 = t;
		}
	}

	*hx = n->x + dx * t1;
	*hz = n->z + dz * t1;
	return 1;
}

static int tooclose(const struct config *c, double x, double z)
{
	// pads are few enough that a walk over them all is fine for a build tool
	double min2 = c->sc.spacing * c->sc.spacing;
	int i;

	for (i = 0; i < g_NumPads; i++) {
		double dx = g_Pads[i].x - x, dz = g_Pads[i].z - z;

		if (dx * dx + dz * dz < min2) {
			return 1;
		}
	}
	return 0;
}

// The pads file is full and a short chunk still needs a pad: take the newest
// pad out of the most crowded chunk. 0 if no chunk has one to spare.
static int makeroom(const struct config *c)
{
	int nc = c->width / c->chunk, nchunks = nc * nc, best = -1, ch, i;

	for (ch = 0; ch < nchunks; ch++) {
		if (g_ChunkPads[ch] > c->sc.cmin && g_ChunkPads[ch] > 1
				&& g_BlockPads[blockofchunk(c, ch)] > c->sc.bmin
				&& (best < 0 || g_ChunkPads[ch] > g_ChunkPads[best])) {
			best = ch;
		}
	}

	if (best < 0) {
		return 0;
	}

	for (i = g_NumPads - 1; i >= 0; i--) {
		if (chunkof(c, g_Pads[i].x, g_Pads[i].z) == best) {
			g_PadBytes -= padsize(g_Pads[i].x, g_Pads[i].z);
			memmove(&g_Pads[i], &g_Pads[i + 1], sizeof(*g_Pads) * (g_NumPads - i - 1));
			g_NumPads--;
			g_ChunkPads[best]--;
			g_BlockPads[blockofchunk(c, best)]--;
			g_Thinned++;
			return 1;
		}
	}

	return 0;
}

// Fire `rays` rays from a node. only >= 0 keeps hits in that chunk alone;
// onlyblock >= 0 keeps hits in that block alone and stops once the block has
// its minimum. No chunk is taken past `upto` pads.
static void shoot(const struct config *c, int node, int rays, int only, int onlyblock, int upto, size_t budget)
{
	int r;

	for (r = 0; r < rays; r++) {
		double x, z;
		int ch;

		if (!castray(c, &g_Nodes[node], &x, &z)) {
			continue;
		}

		ch = chunkof(c, x, z);

		if (onlyblock >= 0 && g_BlockPads[onlyblock] >= c->sc.bmin) {
			break;
		}
		if ((only >= 0 && ch != only) || (onlyblock >= 0 && blockofchunk(c, ch) != onlyblock)
				|| g_ChunkPads[ch] >= upto) {
			continue;
		}
		if (slopeat(c, x, z) > c->sc.maxslope) {
			g_ChunkSteep[ch]++;
			continue;
		}
		if (tooclose(c, x, z)) {
			continue;
		}
		if (g_NumPads >= SCATTER_MAXPADS || g_PadBytes + padsize(x, z) > budget) {
			// only a chunk under its minimum may push another pad out
			if ((only < 0 && onlyblock < 0) || (only >= 0 && g_ChunkPads[ch] >= c->sc.cmin) || !makeroom(c)
					|| g_NumPads >= SCATTER_MAXPADS || g_PadBytes + padsize(x, z) > budget) {
				g_Full = 1;
				continue;
			}
		}

		if (g_NumPads == g_CapPads) {
			g_CapPads = g_CapPads * 2 + 256;
			g_Pads = realloc(g_Pads, sizeof(*g_Pads) * g_CapPads);
			if (!g_Pads) die("out of memory%s", "");
		}
		g_Pads[g_NumPads].x = x;
		g_Pads[g_NumPads].z = z;
		g_Pads[g_NumPads].y = ceil(groundat(c, x, z)) + SPAWN_CLEARANCE;
		g_Pads[g_NumPads].node = node;
		g_NumPads++;
		g_ChunkPads[ch]++;
		g_BlockPads[blockofchunk(c, ch)]++;
		g_PadBytes += padsize(x, z);
	}
}

static void scatter(const struct config *c, size_t budget)
{
	int nc = c->width / c->chunk;
	int nchunks = nc * nc;
	int nb = (nc + c->sc.bsize - 1) / c->sc.bsize, nblocks = nb * nb, shortblocks = 0, blk;
	double half = c->sc.cone * M_PI / 180.0;
	int first, attempt, round, i, ch, shortnow = 0, steep = 0, lo = 1 << 30, hi = 0;

	g_Rng = 0x9e3779b97f4a7c15ULL ^ ((uint64_t) c->sc.seed * 0xbf58476d1ce4e5b9ULL);
	if (!g_Rng) g_Rng = 1;
	g_ChunkPads = calloc(nchunks, sizeof(int));
	g_ChunkSteep = calloc(nchunks, sizeof(int));
	g_BlockPads = calloc(nblocks, sizeof(int));

	if (c->sc.numplaced > 0) {
		for (i = 0; i < c->sc.numplaced; i++) {
			double x = c->sc.placed[i * 2], z = c->sc.placed[i * 2 + 1];
			addnode(x, groundat(c, x, z) + c->sc.height, z, half, 0);
		}
	} else {
		// one node somewhere in each block of `block` x `block` chunks, so the
		// map is covered without the nodes lining up
		int block = c->sc.block, bx, bz;

		for (bz = 0; bz < nc; bz += block) {
			for (bx = 0; bx < nc; bx += block) {
				int w = bx + block <= nc ? block : nc - bx;
				int d = bz + block <= nc ? block : nc - bz;
				double x = -c->width / 2.0 + (bx + rnd() * w) * c->chunk;
				double z = -c->width / 2.0 + (bz + rnd() * d) * c->chunk;

				if (fabs(x) > c->width / 2.0 - 2) x = x < 0 ? x + 2 : x - 2;
				if (fabs(z) > c->width / 2.0 - 2) z = z < 0 ? z + 2 : z - 2;
				addnode(x, groundat(c, x, z) + c->sc.height, z, half, 0);
			}
		}
	}

	first = g_NumNodes;

	// The nodes take turns, a few rays each, until the map as a whole has its
	// target. One node at a time would let the first ones use up the target
	// and the pads file before the last ones fired.
	for (round = 0; round < 8 && g_NumPads < nchunks * c->sc.target; round++) {
		for (i = 0; i < first && g_NumPads < nchunks * c->sc.target; i++) {
			shoot(c, i, (c->sc.rays + 7) / 8, -1, -1, c->sc.cmax, budget);
		}
	}

	// chunks still under their minimum get a low node of their own, aimed to
	// cover the chunk and little else
	for (attempt = 0; attempt < c->sc.attempts; attempt++) {
		int any = 0;

		for (ch = 0; ch < nchunks; ch++) {
			double x, z, h;

			if (g_ChunkPads[ch] >= c->sc.cmin) {
				continue;
			}

			any = 1;
			x = -c->width / 2.0 + (ch % nc + 0.25 + rnd() * 0.5) * c->chunk;
			z = -c->width / 2.0 + (ch / nc + 0.25 + rnd() * 0.5) * c->chunk;
			h = c->chunk; // as high as the chunk is wide: a 45 degree cone covers it
			addnode(x, groundat(c, x, z) + h, z, M_PI / 4, 1);
			shoot(c, g_NumNodes - 1, c->sc.cmin * 24, ch, -1, c->sc.cmin, budget);
		}

		if (!any) {
			break;
		}
	}

	// blocks still under their floor get a node over them, as high as the
	// block is wide, and rays until the floor is met
	for (attempt = 0; c->sc.bmin > 0 && attempt < c->sc.attempts; attempt++) {
		int any = 0;

		for (blk = 0; blk < nblocks; blk++) {
			double side = (double) c->sc.bsize * c->chunk;
			double x, z;

			if (g_BlockPads[blk] >= c->sc.bmin) {
				continue;
			}

			any = 1;
			x = -c->width / 2.0 + (blk % nb + 0.25 + rnd() * 0.5) * side;
			z = -c->width / 2.0 + (blk / nb + 0.25 + rnd() * 0.5) * side;
			if (x > c->width / 2.0 - 2) x = c->width / 2.0 - 2;
			if (z > c->width / 2.0 - 2) z = c->width / 2.0 - 2;
			addnode(x, groundat(c, x, z) + side, z, M_PI / 4, 1);
			shoot(c, g_NumNodes - 1, c->sc.bmin * 24, -1, blk, c->sc.cmax, budget);
		}

		if (!any) {
			break;
		}
	}

	for (blk = 0; blk < nblocks; blk++) {
		if (g_BlockPads[blk] < c->sc.bmin) shortblocks++;
	}

	for (ch = 0; ch < nchunks; ch++) {
		if (g_ChunkPads[ch] < lo) lo = g_ChunkPads[ch];
		if (g_ChunkPads[ch] > hi) hi = g_ChunkPads[ch];
		if (g_ChunkPads[ch] < c->sc.cmin) {
			shortnow++;
			if (g_ChunkSteep[ch] > 0) steep++;
		}
	}

	printf("  scatter: seed %d, %d node%s (%d added to fill short chunks and blocks), %d pads\n",
			c->sc.seed, g_NumNodes, g_NumNodes == 1 ? "" : "s", g_NumNodes - first, g_NumPads);
	printf("  scatter: per chunk %d to %d, %.2f on average (asked for %d to %d, %g on average)\n",
			lo, hi, (double) g_NumPads / nchunks, c->sc.cmin, c->sc.cmax, c->sc.target);
	if (shortnow) {
		printf("  scatter: %d of %d chunks are under the minimum; %d of those had candidates turned down as steeper than %g degrees\n",
				shortnow, nchunks, steep, c->sc.maxslope);
	}
	if (c->sc.bmin > 0) {
		printf("  scatter: every %dx%d chunks asked for at least %d; %d of %d blocks are under that\n",
				c->sc.bsize, c->sc.bsize, c->sc.bmin, shortblocks, nblocks);
	}
	if (g_Full) {
		printf("  scatter: reached the most pads a stage can have (%d); %d pads were taken out of crowded chunks to make room for short ones\n",
				SCATTER_MAXPADS, g_Thinned);
	}
}

// The heightmap with what scatter did drawn on it: grey ground, chunks under
// their minimum, or in a block under its floor, tinted red, pads green, first nodes yellow, fill nodes orange,
// the spawn magenta.
static void scatterimage(const char *path, const struct config *c)
{
	int side = 1024, nc = c->width / c->chunk, px, pz, i;
	uint8_t *img = malloc(side * side * 3);
	double upp = (double) c->width / side; // units per pixel

	#define PUT(X, Z, R, G, B) do { int x_ = (X), z_ = (Z); if (x_ >= 0 && z_ >= 0 && x_ < side && z_ < side) { \
		uint8_t *p_ = img + (z_ * side + x_) * 3; p_[0] = (R); p_[1] = (G); p_[2] = (B); } } while (0)
	#define TOPX(V) ((int) (((V) + c->width / 2.0) / upp))

	for (pz = 0; pz < side; pz++) {
		for (px = 0; px < side; px++) {
			double x = -c->width / 2.0 + (px + 0.5) * upp, z = -c->width / 2.0 + (pz + 0.5) * upp;
			double g = c->high > c->low ? (groundat(c, x, z) - c->low) / (c->high - c->low) : 0;
			int v = 40 + (int) (g * 180), ch = chunkof(c, x, z);
			int edge = px % (side / nc ? side / nc : 1) == 0 || pz % (side / nc ? side / nc : 1) == 0;

			if (c->sc.on && (g_ChunkPads[ch] < c->sc.cmin || g_BlockPads[blockofchunk(c, ch)] < c->sc.bmin)) {
				PUT(px, pz, v + 35 > 255 ? 255 : v + 35, v * 2 / 3, v * 2 / 3);
			} else {
				PUT(px, pz, v, v, v);
			}
			if (edge && nc <= side / 4) {
				uint8_t *p = img + (pz * side + px) * 3;
				p[0] = p[0] * 7 / 8; p[1] = p[1] * 7 / 8; p[2] = p[2] * 7 / 8;
			}
		}
	}

	for (i = 0; i < g_NumPads; i++) {
		int x = TOPX(g_Pads[i].x), z = TOPX(g_Pads[i].z), a, b;
		for (a = -1; a <= 1; a++) for (b = -1; b <= 1; b++) PUT(x + a, z + b, 40, 230, 70);
	}
	for (i = 0; i < g_NumNodes; i++) {
		int x = TOPX(g_Nodes[i].x), z = TOPX(g_Nodes[i].z), a;
		if (g_Nodes[i].extra) {
			for (a = -2; a <= 2; a++) { PUT(x + a, z, 255, 140, 0); PUT(x, z + a, 255, 140, 0); }
		} else {
			for (a = -5; a <= 5; a++) { PUT(x + a, z, 255, 235, 0); PUT(x, z + a, 255, 235, 0); }
		}
	}
	{
		int x = TOPX(c->spawnx), z = TOPX(c->spawnz), a, b;
		for (a = -3; a <= 3; a++) for (b = -3; b <= 3; b++) PUT(x + a, z + b, 255, 0, 255);
	}

	#undef PUT
	#undef TOPX

	if (!stbi_write_png(path, side, side, 3, img, side * 3)) {
		die("cannot write %s", path);
	}
	printf("  %-28s %dx%d, %.0f units to a pixel\n", path, side, side, upp);
	free(img);
}

// ---------------------------------------------------------------------------
// pads

// ---------------------------------------------------------------------------
// nav
//
// What a character needs to find its way: waypoints, each a pad with a list
// of the waypoints it can walk straight to, gathered into waygroups. The
// game looks for a route group by group and then inside each group, and a
// character finds its nearest waypoint only in its own room and the rooms
// next to it, so every room wants one.
//
// The sidecar's "nav" block turns it on:
//
//   "nav": {
//     "per_chunk": 2,            waypoints per chunk each way: 2 is four a room
//     "max_slope_degrees": 48,   steepest ground a character is sent over;
//                                by default 2 under slope_wall_degrees
//     "group_chunks": 4          a waygroup is this many chunks each way
//   }
//
// Waypoints stand on a square grid. One on ground steeper than the limit is
// left out. Two next to each other, straight or cornerwise, are linked if
// the ground between them never gets steeper than the limit, and if their
// rooms are the same or share a side. A waypoint that ends up with no links
// is left out too: a character that picked it would have nowhere to go.
//
// This is the ground only. The game cuts the links that things baked into
// the terrain block, when the stage loads and it knows where they are.
//
// Their pads come after the scatter's, in the order the game sorts
// waypoints into: by room, then by pad.

#define NAV_MAXWAYPOINTS 16383 // a link holds a waypoint's number in 14 bits
#define NAV_CLEARANCE    100   // units a waypoint's pad sits above the ground

struct navpoint {
	double x, y, z;
	int room;       // chunk number
	int group;
	int index;      // its waypoint number, or -1 if left out
	int links[8];
	int numlinks;
};

static struct navpoint *g_Nav;
static int g_NavSide;      // grid points each way
static int g_NumNav;       // waypoints kept
static int g_NumNavLinks;
static int g_NumNavGroups;
static int g_NavSteep, g_NavAlone;

static int navwalkable(const struct config *c, const struct navpoint *a, const struct navpoint *b)
{
	double dx = b->x - a->x, dz = b->z - a->z;
	double len = sqrt(dx * dx + dz * dz);
	int steps = (int) ceil(len / (c->cell / 4.0));
	double limit = tan(c->nav.maxslope * M_PI / 180.0);
	double prev = groundat(c, a->x, a->z);
	int k;

	for (k = 1; k <= steps; k++) {
		double h = groundat(c, a->x + dx * k / steps, a->z + dz * k / steps);

		if (fabs(h - prev) > limit * len / steps) {
			return 0;
		}

		prev = h;
	}

	return 1;
}

static void makenav(const struct config *c)
{
	int nc = c->width / c->chunk;
	int per = c->nav.per;
	int ng = (nc + c->nav.group - 1) / c->nav.group;
	double step = (double) c->chunk / per;
	int i, j, k;

	g_NavSide = nc * per;
	g_Nav = calloc((size_t) g_NavSide * g_NavSide, sizeof(*g_Nav));
	g_NumNavGroups = ng * ng;

	for (j = 0; j < g_NavSide; j++) {
		for (i = 0; i < g_NavSide; i++) {
			struct navpoint *p = &g_Nav[j * g_NavSide + i];

			p->x = -c->width / 2.0 + (i + 0.5) * step;
			p->z = -c->width / 2.0 + (j + 0.5) * step;
			p->y = ceil(groundat(c, p->x, p->z)) + NAV_CLEARANCE;
			p->room = (j / per) * nc + (i / per);
			p->group = (j / per / c->nav.group) * ng + (i / per / c->nav.group);
			p->index = slopeat(c, p->x, p->z) <= c->nav.maxslope ? 0 : -1;

			if (p->index < 0) {
				g_NavSteep++;
			}
		}
	}

	// links, each made once from its lower end: right, down, and the two
	// corners below
	for (j = 0; j < g_NavSide; j++) {
		for (i = 0; i < g_NavSide; i++) {
			static const int to[4][2] = { { 1, 0 }, { 0, 1 }, { 1, 1 }, { -1, 1 } };
			struct navpoint *p = &g_Nav[j * g_NavSide + i];

			for (k = 0; k < 4 && p->index >= 0; k++) {
				int i2 = i + to[k][0], j2 = j + to[k][1];
				struct navpoint *q;
				int dcx, dcz;

				if (i2 < 0 || i2 >= g_NavSide || j2 >= g_NavSide) {
					continue;
				}

				q = &g_Nav[j2 * g_NavSide + i2];
				dcx = abs(i2 / per - i / per);
				dcz = abs(j2 / per - j / per);

				// rooms that only touch at a corner are not neighbours
				if (q->index < 0 || dcx + dcz > 1 || !navwalkable(c, p, q)) {
					continue;
				}

				p->links[p->numlinks++] = j2 * g_NavSide + i2;
				q->links[q->numlinks++] = j * g_NavSide + i;
				g_NumNavLinks++;
			}
		}
	}

	for (i = 0; i < g_NavSide * g_NavSide; i++) {
		if (g_Nav[i].index >= 0 && g_Nav[i].numlinks == 0) {
			g_Nav[i].index = -1;
			g_NavAlone++;
		}
	}

	// number them room by room; inside a room the grid order is pad order
	g_NumNav = 0;

	for (k = 0; k < nc * nc; k++) {
		int cx = k % nc, cz = k / nc;

		for (j = cz * per; j < (cz + 1) * per; j++) {
			for (i = cx * per; i < (cx + 1) * per; i++) {
				if (g_Nav[j * g_NavSide + i].index >= 0) {
					g_Nav[j * g_NavSide + i].index = g_NumNav++;
				}
			}
		}
	}

	if (g_NumNav > NAV_MAXWAYPOINTS) {
		die("nav: more waypoints than a link can number (16383); lower per_chunk%s", "");
	}

	printf("  nav: %d waypoints, %d a chunk at most; %d links; %d groups of %dx%d chunks\n",
			g_NumNav, per * per, g_NumNavLinks, g_NumNavGroups, c->nav.group, c->nav.group);
	printf("  nav: %d places left out for ground steeper than %.0f degrees, %d for having nowhere to go\n",
			g_NavSteep, c->nav.maxslope, g_NavAlone);
}

// The waypoint and waygroup tables, in the game's own layout: an array, a
// terminator, then the lists the array's entries point at. Offsets are from
// the start of the file.
static void putnav(struct buf *raw, const struct config *c)
{
	struct navpoint **order = malloc(sizeof(*order) * (g_NumNav + 1));
	int firstpad = 1 + g_NumPads;
	size_t at;
	int i, k, g;

	for (i = 0; i < g_NavSide * g_NavSide; i++) {
		if (g_Nav[i].index >= 0) {
			order[g_Nav[i].index] = &g_Nav[i];
		}
	}

	// waypoints
	bpatch32(raw, 8, raw->len);
	at = raw->len;

	for (i = 0; i < g_NumNav; i++) {
		b32(raw, firstpad + i);
		b32(raw, 0); // its links, patched below
		b32(raw, order[i]->group);
		b32(raw, 0);
	}

	b32(raw, 0xffffffff);
	bput(raw, NULL, 12);

	for (i = 0; i < g_NumNav; i++) {
		bpatch32(raw, at + i * 16 + 4, raw->len);

		for (k = 0; k < order[i]->numlinks; k++) {
			b32(raw, g_Nav[order[i]->links[k]].index);
		}

		b32(raw, 0xffffffff);
	}

	// waygroups: every group has an entry, with or without waypoints, so a
	// waypoint's group number is its place in the array
	bpatch32(raw, 12, raw->len);
	at = raw->len;

	for (g = 0; g < g_NumNavGroups; g++) {
		bput(raw, NULL, 12);
	}

	bput(raw, NULL, 12);

	for (g = 0; g < g_NumNavGroups; g++) {
		char *seen = calloc(g_NumNavGroups, 1);

		bpatch32(raw, at + g * 12, raw->len);

		for (i = 0; i < g_NumNav; i++) {
			for (k = 0; order[i]->group == g && k < order[i]->numlinks; k++) {
				int other = g_Nav[order[i]->links[k]].group;

				if (other != g && !seen[other]) {
					seen[other] = 1;
					b32(raw, other);
				}
			}
		}

		b32(raw, 0xffffffff);
		free(seen);

		bpatch32(raw, at + g * 12 + 4, raw->len);

		for (i = 0; i < g_NumNav; i++) {
			if (order[i]->group == g) {
				b32(raw, i);
			}
		}

		b32(raw, 0xffffffff);
	}

	(void) c;
	free(order);
}

static void putpad(struct buf *raw, const struct config *c, double x, double y, double z)
{
	int nc = c->width / c->chunk;
	int room = 1 + chunkof(c, x, z);
	uint32_t flags = PADFLAG_UPALIGNTOY | PADFLAG_LOOKALIGNTOZ;
	int intpos = !g_FloatPads && fabs(x) <= 32767 && fabs(z) <= 32767;
	int packedroom = room <= 511 ? room : 0x3ff; // -1: the engine finds it at load

	(void) nc;

	if (intpos) {
		flags |= PADFLAG_INTPOS;
	}

	b32(raw, flags << 14 | packedroom << 4);

	if (intpos) {
		b16(raw, (int) lround(x));
		b16(raw, (int) lround(y));
		b16(raw, (int) lround(z));
		b16(raw, 0);
	} else {
		bf32(raw, (float) x);
		bf32(raw, (float) y);
		bf32(raw, (float) z);
	}
}

// Pad 0 is the spawn. The scatter's pads, if any, follow in the order they
// were made.
static void makepads(struct buf *file, const struct config *c)
{
	struct buf raw = { 0 };
	// The engine looks for ground strictly below a spawn pad, so the pad sits
	// a little above the surface. On the surface, or rounded down to a hair
	// under it, the player gets no ground and is dropped to the death plane.
	int y = (int) ceil(groundat(c, c->spawnx, c->spawnz)) + SPAWN_CLEARANCE;
	int npads = 1 + g_NumPads + g_NumNav;
	struct buf body = { 0 };
	struct navpoint **navorder = malloc(sizeof(*navorder) * (g_NumNav + 1));
	uint32_t *rel = malloc(sizeof(uint32_t) * npads);
	uint32_t narrowtable = 20 + ((npads * 2 + 3) & ~3u);
	uint32_t table;
	int wide;
	int i;

	for (i = 0; i < g_NavSide * g_NavSide; i++) {
		if (g_Nav[i].index >= 0) {
			navorder[g_Nav[i].index] = &g_Nav[i];
		}
	}

	// the pads themselves first, so the table's width can be chosen
	for (i = 0; i < npads; i++) {
		rel[i] = (uint32_t) body.len;

		if (i == 0) {
			putpad(&body, c, c->spawnx, y, c->spawnz);
		} else if (i <= g_NumPads) {
			putpad(&body, c, g_Pads[i - 1].x, g_Pads[i - 1].y, g_Pads[i - 1].z);
		} else {
			struct navpoint *p = navorder[i - 1 - g_NumPads];
			putpad(&body, c, p->x, p->y, p->z);
		}
	}

	free(navorder);

	// A pad's offset is a u16 in the game's own format. When the last pad
	// starts past what that reaches, the table is written wide: 0xffff,
	// 0x0000, then u32 offsets. The port's pads converter reads both.
	wide = narrowtable + rel[npads - 1] > PADS_NARROWMAX;
	table = wide ? 20 + 4 + npads * 4 : narrowtable;

	b32(&raw, npads); // pads
	b32(&raw, 0); // covers
	b32(&raw, 0); // waypoints, patched below
	b32(&raw, 0); // waygroups
	b32(&raw, 0); // cover

	if (wide) {
		b16(&raw, 0xffff);
		b16(&raw, 0);
		for (i = 0; i < npads; i++) {
			b32(&raw, table + rel[i]);
		}
	} else {
		for (i = 0; i < npads; i++) {
			b16(&raw, table + rel[i]);
		}
		balign(&raw, 4);
	}

	bput(&raw, body.p, body.len);
	free(body.p);
	free(rel);

	if (g_NumNav) {
		putnav(&raw, c);
	} else {
		bpatch32(&raw, 8, raw.len);
		b32(&raw, 0xffffffff); // no waypoints: the terminator alone
		bput(&raw, NULL, 12);

		bpatch32(&raw, 12, raw.len);
		bput(&raw, NULL, 12);  // no waygroups
	}

	bpatch32(&raw, 16, raw.len);
	balign(&raw, 16);

	rzip(file, raw.p, raw.len);
	printf("  spawn pad 0 at (%d, %d, %d) in room %d\n",
			(int) lround(c->spawnx), y, (int) lround(c->spawnz), 1 + chunkof(c, c->spawnx, c->spawnz));
	if (g_NumNav) {
		printf("  pads %d to %d are the waypoints'\n", 1 + g_NumPads, g_NumPads + g_NumNav);
	}
	if (g_NumPads) {
		printf("  pads 1 to %d from scatter; pads file is %d bytes before packing, %s\n",
				g_NumPads, (int) raw.len,
				wide ? "past 64 KiB, so its offset table is written wide" : "with the game's own 16-bit offset table");
	}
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
	const char *scatterpng = NULL;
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
		} else if (!strcmp(argv[i], "--scatter-image") && i + 1 < argc) {
			scatterpng = argv[++i];
		} else if (argv[i][0] != '-' && !image) {
			image = argv[i];
		} else {
			image = NULL;
			break;
		}
	}

	if (!image) {
		fprintf(stderr, "usage: mkterrain heightmap.png [-c sidecar.json] [-o outdir] [-n name] [--grid] [--scatter-image out.png]\n");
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
	g_FloatPads = grid;
	readconfig(sidecar, &c);
	sampleimage(image, &c);

	if (c.sc.on) {
		scatter(&c, (size_t) SCATTER_MAXPADS * 32);
	}

	if (c.nav.on) {
		if (1 + g_NumPads + (c.width / c.chunk * c.nav.per) * (c.width / c.chunk * c.nav.per) > SCATTER_MAXPADS) {
			die("nav: the waypoints' pads and the scatter's are more than a stage holds (32000)%s", "");
		}

		makenav(&c);
	}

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

	if (scatterpng) {
		scatterimage(scatterpng, &c);
	}

	return 0;
}

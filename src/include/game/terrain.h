#ifndef _IN_GAME_TERRAIN_H
#define _IN_GAME_TERRAIN_H
#include <ultra64.h>
#include "data.h"
#include "types.h"

#ifndef PLATFORM_N64
/*
 * A terrain stage: one whose ground is a grid of heights (the stage's
 * terrainfile, made by tools/mkterrain --grid) and not a bg file and a tiles
 * file. The map is cut into square chunks; each chunk is one room.
 */

void terrainReset(s32 stagenum);
bool terrainIsActive(void);

// Rooms are numbered from 1, row by row, a row running along x.
s32 terrainGetNumRooms(void);
s32 terrainGetRoomsPerSide(void);
void terrainGetRoomCentre(s32 room, struct coord *centre);
void terrainGetRoomBox(s32 room, f32 bbmin[3], f32 bbmax[3]);
s32 terrainFindRoom(f32 x, f32 z);
bool terrainGetGroundAt(f32 x, f32 z, f32 *y);

// One upright quad on every edge two rooms share.
s32 terrainGetNumPortals(void);
void terrainGetPortal(s32 portalnum, s32 *room1, s32 *room2, struct coord vertices[4]);
s32 terrainGetRoomPortals(s32 room, s16 portalnums[4]);

// A room's collision geometry, made the first time it is asked for: its
// tiles from the grid, then whatever has been baked into it.
void terrainGetRoomTiles(s32 room, u8 **start, u8 **end);

// Bake an upright box into the terrain: from then on it is part of the
// collision geometry of every room it stands in, as walls with a floor on
// top, and is nothing else: no prop, no model, nothing to push or shoot
// apart. xz is the footprint, four corners in order round the box.
//
// For stage setup, before anything is moving. A room whose geometry was
// already made is thrown away and made again when next asked for, so a
// pointer into it that something still held would be left dangling.
bool terrainBakeBox(const f32 xz[4][2], f32 ymin, f32 ymax);
s32 terrainGetNumBaked(void);

// What a terrain stage is holding and how close it sits to the engine's fixed
// sizes, for the log and the fojOS Stage window. Counts are since stage load.
struct terrainreport {
	s32 width;           // map side, units
	s32 cell;
	s32 chunk;
	s32 rooms;
	s32 portals;
	s32 roomswithtiles;  // rooms whose collision tiles have been made
	u32 tilebytes;
	s32 baked;           // boxes baked into the terrain
	s32 bakedabove;      // of those, how many reach above the room boxes
	s32 meshes;          // rooms whose tile view mesh has been built
	u32 meshbytes;
	s32 roomsonscreen;   // this frame
	s32 drawslots;       // this frame
	s32 drawslotlimit;
	s32 queuehigh;       // most portal queue entries in use at once
	s32 queuelimit;
	s32 clouds;         // nonzero when the stage has a cloud sheet
	f32 cloudsy;         // height of the cloud sheet
};

void terrainGetReport(struct terrainreport *report);
#endif

#endif

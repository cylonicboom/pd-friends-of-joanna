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

// One upright quad on every edge two rooms share.
s32 terrainGetNumPortals(void);
void terrainGetPortal(s32 portalnum, s32 *room1, s32 *room2, struct coord vertices[4]);
s32 terrainGetRoomPortals(s32 room, s16 portalnums[4]);

// A room's collision tiles, made from the grid the first time they are asked for.
void terrainGetRoomTiles(s32 room, u8 **start, u8 **end);
#endif

#endif

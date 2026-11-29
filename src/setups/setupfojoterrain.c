//
// setupfojoterrain: fojo-test-area on the mkterrain hill. A spawn, and a box
// baked into the terrain on every pad the scatter made. tools/mkterrain writes the pads file: pad 0 at
// the sidecar's spawn position, then the scatter's pads from 1 on, however
// many the sidecar's "scatter" block gives.
//

#include "stagesetup.h"

extern s32 intro[];
extern u32 props[];
extern struct path paths[];
extern struct ailist ailists[];

struct stagesetup setup = {
	NULL,
	NULL,
	NULL,
	intro,
	props,
	paths,
	ailists,
	NULL,
};

s32 intro[] = {
	spawn(0)
	intro_weapon(0x00000002, 0xffffffff)
	ammo(AMMOTYPE_PISTOL, 100)
	outfit(OUTFIT_DEFAULT)
	// each between 2 m and 50 m wide and long, and 2 m and 500 m tall
	pad_object_sizes(1, 200, 5000, 200, 5000, 200, 50000)
	// part of the ground, not objects: take this line out for crates again
	pad_objects_baked
	pad_objects(MODEL_BORG_CRATE, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, OBJFLAG3_PUSHABLE | OBJFLAG3_GRABBABLE)
	endintro
};

u32 props[] = {
	endprops
};

struct path paths[] = {
	{ NULL, 0, 0 },
};

struct ailist ailists[] = {
	{ NULL, 0 },
};

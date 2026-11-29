//
// setupfojoterrain: fojo-test-area on the mkterrain hill. A spawn, and a crate
// on every pad the scatter made. tools/mkterrain writes the pads file: pad 0 at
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

//
// setupfojoterrain: fojo-test-area on the mkterrain hill. A spawn and nothing
// else. The pads file has one pad, pad 0, written by tools/mkterrain at the
// sidecar's spawn position.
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

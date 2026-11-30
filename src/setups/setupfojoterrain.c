//
// setupfojoterrain: fojo-test-area on the mkterrain hill. A spawn, and
// something baked into the terrain on every pad the scatter made.
// tools/mkterrain writes the pads file: pad 0 at the sidecar's spawn
// position, then the scatter's pads from 1 on, however many the sidecar's
// "scatter" block gives.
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
	// Three kinds of thing share the scatter's pads, all baked into the
	// ground: towers as boxes, and a car and a saucer as mounds in their
	// own shape.

	// half the pads: towers, 2 m to 50 m a side and up to 200 m tall
	pad_object_sizes(1, 200, 5000, 200, 5000, 200, 20000)
	pad_objects_baked
	pad_objects_share(50)
	pad_objects(MODEL_BORG_CRATE, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, OBJFLAG3_PUSHABLE | OBJFLAG3_GRABBABLE)

	// three in ten: hovercars, 8 to 25 m wide, 20 to 60 m long, 4 to 15 m tall
	pad_object_sizes(2, 800, 2500, 2000, 6000, 400, 1500)
	pad_objects_baked_shape
	pad_objects_share(30)
	pad_objects(MODEL_DD_HOVCAR, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, 0)

	// the rest: saucers, 30 to 50 m across and 3 to 12 m tall
	pad_object_sizes(3, 3000, 5000, 3000, 5000, 300, 1200)
	pad_objects_baked_shape
	pad_objects(MODEL_ELVIS_SAUCER, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, 0)

	// Once all that is baked, each scatter pad is on top of what it made.
	// A crate on every one, to show where they are.
	pad_objects(MODEL_BORG_CRATE, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, 0)

	// The open pads are the waypoints that can still be walked to. To see
	// some of them, put crates on a few. They will be standing on routes.
	//pad_objects_on(PADSET_OPEN)
	//pad_objects_share(3)
	//pad_objects(MODEL_BORG_CRATE, 1, OBJFLAG_FALL | OBJFLAG_00000100, 0, 0)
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

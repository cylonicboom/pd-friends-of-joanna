#define spawn(pad) \
	0x00, \
	pad, \
	0,

#define intro_weapon(weapon, u1) \
	0x01, \
	weapon, \
	u1, \
	0,

/**
 * Port only. An intro_weapon that is only given from `mindiff` up: on
 * DIFF_PA it is given on Perfect Agent and above and not below. The test is
 * lvGetDifficulty() >= mindiff, the other side of the if_difficulty_lt an
 * ailist would wrap a give in, so a give moved here from a script is given
 * on the same difficulties as before.
 *
 * `weapon2` is the left hand's weapon for a pair, or -1. Like intro_weapon
 * it is not given to an anti. Unlike intro_weapon it is never the weapon the
 * player starts with in hand, wherever it is in the list.
 */
#define intro_weapon_from(weapon, weapon2, mindiff) \
	0x13, \
	weapon, \
	weapon2, \
	mindiff,

#define ammo(ammotype, value) \
	0x02, \
	ammotype, \
	value, \
	0,

/**
 * Port only. An ammo that is only given from `mindiff` up, as
 * intro_weapon_from is to intro_weapon: for the ammo of a weapon given that
 * way.
 */
#define ammo_from(ammotype, value, mindiff) \
	0x14, \
	ammotype, \
	value, \
	mindiff,

#define outfit(outfit) \
	0x05, \
	outfit,

#define case(id, pad) \
	0x09, \
	id, \
	pad,

#define case_respawn(id, pad) \
	0x0a, \
	id, \
	pad,

#define hill(pad) \
	0x0b, \
	pad,

#define endintro \
	0x0c,

/**
 * Port only. Put one plain object of `model` on every pad from `firstpad` to
 * the stage's last pad, as if the props list had a stdobject for each. For
 * stages whose pads are made by a tool (tools/mkterrain's scatter), where the
 * pads are not known when the setup is written.
 *
 * The objects are not in the props list, so nothing can refer to them by
 * command index, and netplay does not know about them.
 */
/**
 * Port only. Give the next pad_objects command's objects a size each: width
 * (x), length (z) and height (y), in units, picked between the given limits
 * from `seed` and the pad's number, so a stage comes out the same every time
 * and on every machine. The model is stretched to fit, each axis on its own.
 *
 * An object stands on the lowest ground under its footprint, so none of it
 * hangs in the air on a slope. Width and length are held under what would
 * reach the nearest other pad, so neighbours do not start inside each other;
 * the low limit wins if the two disagree.
 *
 * Applies to the one pad_objects that follows it.
 */
#define pad_object_sizes(seed, widthmin, widthmax, lengthmin, lengthmax, heightmin, heightmax) \
	0x0e, \
	seed, \
	widthmin, \
	widthmax, \
	lengthmin, \
	lengthmax, \
	heightmin, \
	heightmax,

/**
 * Port only, terrain stages only. Bake the next pad_objects command's objects
 * into the terrain as the stage starts: each becomes a box in the collision
 * geometry of the rooms it stands in, with walls and a floor on top, and no
 * object is made. Nothing can move, hold or destroy a baked box, it takes no
 * prop and no model, and it costs nothing while nobody is near it. For
 * scenery that only has to be solid.
 *
 * Baked boxes are not kept clear of each other the way pad_object_sizes
 * keeps objects: they get the size the limits give them, and boxes that
 * stand in each other fuse into one shape. They do keep clear of the pads
 * before the pad_objects' first pad, such as the spawn.
 *
 * A baked box has no model, so it shows in the tile view and nowhere else.
 * The model and flags of the pad_objects are not used.
 *
 * Needs a pad_object_sizes for the same pad_objects, which is where the boxes
 * get their sizes; without one the objects are made the ordinary way. Applies
 * to the one pad_objects that follows it.
 */
#define pad_objects_baked \
	0x0f,

/**
 * Port only, terrain stages only. Like pad_objects_baked, but what is baked
 * is the shape of the pad_objects' model and not a box: the model, stretched
 * to the size pad_object_sizes gives it, becomes a mound of ground. Its top
 * surface is turned into tiles like the terrain's own, steep parts as walls
 * and the rest to walk on, and its edge runs down into the ground round it.
 * Nothing under an overhang is kept: the shape is filled in to the ground.
 *
 * Use this one or pad_objects_baked, not both. Needs a pad_object_sizes.
 * Like a baked box it has no model, so it shows in the tile view only.
 * Applies to the one pad_objects that follows it.
 */
#define pad_objects_baked_shape \
	0x11,

/**
 * Port only. Say which set of pads the next pad_objects command uses.
 *
 * PADSET_SCATTER, which is what a pad_objects with no pad_objects_on uses:
 * every pad from its first pad on that is not a waypoint's. On a terrain
 * stage those are the scatter's pads, the ones things get baked on. Once
 * everything is baked, a pad with something baked over it is moved up onto
 * the top of it, so a pad_objects that is not baked finds these pads on the
 * roofs and tops of what the baked ones made.
 *
 * PADSET_OPEN: the waypoints' pads that still have a way to and from them
 * once everything is baked. Those are clear ground that a character can
 * reach. Bear in mind that whatever is put on one stands on a route.
 *
 * Baked commands are all done first, in order, and then the ones that make
 * objects, whatever order the setup has them in. Shares are counted apart
 * for each set, and apart for baked commands and for objects, so a set's
 * pads can be shared out once among things to bake and once more among
 * objects to stand on the result. Applies to the one pad_objects that
 * follows it.
 */
#define pad_objects_on(set) \
	0x12, \
	set,

/**
 * Port only. Give the next pad_objects command a share of the pads and not
 * all of them, so that several pad_objects can split a stage's pads between
 * them: towers on half, something else on the rest.
 *
 * Every pad holds a ticket from 0 to 99, fixed by its number, the same on
 * every machine. The first pad_objects with a share has that many tickets
 * from 0 up, the next has its share from where the first stopped, and so
 * on, so no pad is given out twice. A pad_objects with no share has every
 * ticket not yet shared out, which is how the last of a set takes the rest
 * and how a setup with no shares in it works as before.
 *
 * `percent` is how many pads in a hundred. Applies to the one pad_objects
 * that follows it.
 */
#define pad_objects_share(percent) \
	0x10, \
	percent,

#define pad_objects(model, firstpad, flags, flags2, flags3) \
	0x0d, \
	model, \
	firstpad, \
	flags, \
	flags2, \
	flags3,

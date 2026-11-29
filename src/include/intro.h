#define spawn(pad) \
	0x00, \
	pad, \
	0,

#define intro_weapon(weapon, u1) \
	0x01, \
	weapon, \
	u1, \
	0,

#define ammo(ammotype, value) \
	0x02, \
	ammotype, \
	value, \
	0,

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
#define pad_objects(model, firstpad, flags, flags2, flags3) \
	0x0d, \
	model, \
	firstpad, \
	flags, \
	flags2, \
	flags3,

/**
 * The body verbs: `body` drives the proportion editor's joint scales from the
 * console and the intercom, and `view` flips the issuer between first and
 * third person so there is something to look at while doing it.
 *
 *   body                         the latched chr's joints, one per line
 *   body latch [chrnum]          latch a chr (the issuer's own with no number)
 *   body set <group> <len> <width> <depth>
 *   body joint <mtx> <x> <y> <z> one matrix, raw local axes
 *   body isolate on|off          whether a child takes its parent's stretch
 *   body reset                   every scale back to 1
 *   body release                 let go of the chr
 *   body measure                 each joint's matrix as last drawn: the
 *                                length of its three axes, then its position
 *   view third|first
 *
 * Groups are bodyshape.c's: head torso pelvis upperarms forearms hands thighs
 * shins feet. A paired group sets both sides.
 */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "platform.h"
#include "types.h"
#include "data.h"
#include "bss.h"
#include "game/chr.h"
#include "game/bodyshape.h"
#include "game/player.h"
#include "net/net.h"

static void netConBodyNo(const char *msg)
{
	if (netConOrigin()) {
		netConOrigin()->ok = 0;
	}
	netConPrintf("%s", msg);
}

// the player a line speaks for; same rule as the world verbs
static struct player *netConBodyPlayer(void)
{
	const struct netconorigin *from = netConOrigin();
	s32 pn = 0;

	if (from && from->kind == NETCON_CLIENT) {
		if (!from->cl || from->cl->playernum == NET_PLAYERNUM_SPECTATOR || !from->cl->player) {
			return NULL;
		}
		pn = from->cl->playernum;
	} else if (g_NetMode && g_NetLocalClient) {
		if (g_NetLocalClient->playernum == NET_PLAYERNUM_SPECTATOR || !g_NetLocalClient->player) {
			return NULL;
		}
		pn = g_NetLocalClient->playernum;
	}

	return pn >= 0 && pn < MAX_PLAYERS ? g_Vars.players[pn] : NULL;
}

static struct chrdata *netConBodyChr(s32 chrnum)
{
	for (s32 i = 0; i < chrsGetNumSlots(); i++) {
		if (chrslotGet(i)->chrnum == chrnum && chrslotGet(i)->prop) {
			return chrslotGet(i);
		}
	}
	return NULL;
}

static const char *netConBodySide(s32 side)
{
	return side == BODYSIDE_LEFT ? "L" : (side == BODYSIDE_RIGHT ? "R" : "-");
}

static void netConBodyMap(void)
{
	if (!g_JointScaleChr || bodyShapeNumJoints() <= 0) {
		netConBodyNo("nobody latched: body latch [chrnum]");
		return;
	}

	netConPrintf("chr %d body %d isolate %s", (s32)g_JointScaleChr->chrnum,
			(s32)g_JointScaleChr->bodynum, g_BodyShapeIsolate ? "on" : "off");
	netConPrintf("mtx part parent mirror bone group side x y z");

	for (s32 i = 0; i < bodyShapeNumJoints(); i++) {
		const struct bodyshapejoint *j = bodyShapeJoint(i);
		const char *name = bodyShapeGroupName(j->group);
		const f32 *s3 = g_JointScaleOverride[j->mtx];

		netConPrintf("%d %d %d %d %s %s %s %.3f %.3f %.3f", j->mtx, j->part, j->parent, j->mirror,
				j->lenaxis ? "y" : "x", name ? name : "?", netConBodySide(j->side),
				s3[0], s3[1], s3[2]);
	}
}

/**
 * What the renderer actually ended up with, so a scale can be checked against
 * the body and not against the number that was typed in. Axis lengths carry
 * the model's own scale, so read them against an unscaled `body measure`.
 * Matrices are in view space; distances between joints are still distances.
 */
static void netConBodyMeasure(void)
{
	if (!g_JointScaleChr || bodyShapeNumJoints() <= 0 || !bodyShapeSnapshotMtx(bodyShapeJoint(0)->mtx)) {
		netConBodyNo("nobody latched, or she has not been drawn");
		return;
	}

	netConPrintf("mtx group side |x| |y| |z| posx posy posz");

	for (s32 i = 0; i < bodyShapeNumJoints(); i++) {
		const struct bodyshapejoint *j = bodyShapeJoint(i);
		const char *name = bodyShapeGroupName(j->group);
		const Mtxf *m = bodyShapeSnapshotMtx(j->mtx);
		f32 len[3];

		for (s32 c = 0; c < 3; c++) {
			len[c] = sqrtf(m->m[c][0] * m->m[c][0] + m->m[c][1] * m->m[c][1] + m->m[c][2] * m->m[c][2]);
		}

		netConPrintf("%d %s %s %.4f %.4f %.4f %.2f %.2f %.2f", j->mtx, name ? name : "?",
				netConBodySide(j->side), len[0], len[1], len[2], m->m[3][0], m->m[3][1], m->m[3][2]);
	}
}

void netConBody(const char *arg)
{
	char sub[16] = "";
	char word[24] = "";
	f32 a = 1.0f, b = 1.0f, c = 1.0f;
	s32 n = 0;

	sscanf(arg ? arg : "", "%15s%n", sub, &n);
	arg = arg ? arg + n : "";

	if (!*sub || strcmp(sub, "map") == 0) {
		netConBodyMap();
	} else if (strcmp(sub, "latch") == 0) {
		struct chrdata *chr = NULL;
		s32 chrnum;

		if (chrsGetNumSlots() <= 0) {
			netConBodyNo("not in a stage");
			return;
		}

		if (sscanf(arg, "%d", &chrnum) == 1) {
			chr = netConBodyChr(chrnum);
		} else {
			struct player *player = netConBodyPlayer();
			chr = player && player->prop ? player->prop->chr : NULL;
		}

		if (!chr || bodyShapeLatch(chr) <= 0) {
			netConBodyNo("no such chr, or she has no model");
			return;
		}

		netConBodyMap();
	} else if (strcmp(sub, "measure") == 0) {
		netConBodyMeasure();
	} else if (strcmp(sub, "release") == 0) {
		bodyShapeRelease();
		netConPrintf("released");
	} else if (strcmp(sub, "reset") == 0) {
		bodyShapeReset();
		netConPrintf("reset");
	} else if (strcmp(sub, "isolate") == 0) {
		if (sscanf(arg, "%23s", word) == 1) {
			g_BodyShapeIsolate = strcmp(word, "off") != 0 && strcmp(word, "0") != 0;
		}
		netConPrintf("isolate %s", g_BodyShapeIsolate ? "on" : "off");
	} else if (strcmp(sub, "set") == 0) {
		s32 group;

		if (sscanf(arg, "%23s %f %f %f", word, &a, &b, &c) != 4) {
			netConBodyNo("body set <group> <len> <width> <depth>");
			return;
		}

		group = bodyShapeGroupByName(word);

		if (a < 0.05f || a > 4.0f || b < 0.05f || b > 4.0f || c < 0.05f || c > 4.0f) {
			netConBodyNo("scales run 0.05 to 4");
		} else if (group < 0 || !g_JointScaleChr || !bodyShapeGroupSet(group, a, b, c)) {
			netConBodyNo("no such group on the latched chr");
		} else {
			netConPrintf("%s len %.3f width %.3f depth %.3f", word, a, b, c);
		}
	} else if (strcmp(sub, "joint") == 0) {
		s32 mtx;

		if (sscanf(arg, "%d %f %f %f", &mtx, &a, &b, &c) != 4) {
			netConBodyNo("body joint <mtx> <x> <y> <z>");
		} else if (!g_JointScaleChr || !bodyShapeJointByMtx(mtx)) {
			netConBodyNo("no such joint on the latched chr");
		} else if (a < 0.05f || a > 4.0f || b < 0.05f || b > 4.0f || c < 0.05f || c > 4.0f) {
			netConBodyNo("scales run 0.05 to 4");
		} else {
			g_JointScaleOverride[mtx][0] = a;
			g_JointScaleOverride[mtx][1] = b;
			g_JointScaleOverride[mtx][2] = c;
			netConPrintf("mtx %d x %.3f y %.3f z %.3f", mtx, a, b, c);
		}
	} else {
		netConBodyNo("body [map] | latch [chrnum] | set <group> <len> <width> <depth> | joint <mtx> <x> <y> <z> | isolate on|off | measure | reset | release");
	}
}

void netConView(const char *arg)
{
	struct player *player = netConBodyPlayer();
	char word[16] = "";

	if (!player) {
		netConBodyNo("no player to turn the camera on");
		return;
	}

	if (sscanf(arg ? arg : "", "%15s", word) == 1) {
		if (strcmp(word, "third") == 0) {
			player->thirdperson = true;
		} else if (strcmp(word, "first") == 0) {
			player->thirdperson = false;
		} else {
			netConBodyNo("view third|first");
			return;
		}
	}

	netConPrintf("view wants %s, is %s", player->thirdperson ? "third" : "first",
			playerIsThirdPerson(player) ? "third" : "first");
}

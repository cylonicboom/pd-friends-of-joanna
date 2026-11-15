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
 *
 * and the rules that outlive a latch (game/bodyshape.h):
 *
 *   body shape                   the latched chr: her body, her head, and
 *                                what the rules make of the pair
 *   body for <body|any> [as <operative>] set <group> <len> <width> <depth>
 *   body for <body|any> [as <operative>] clear | dump
 *   body bake body|operative|outfit
 *                                fold the latch's override into the rule for
 *                                her body, for her, or for her in this body
 *   body dump                    every rule, as modconfig BodyShape blocks
 *
 * <body> is a HeadsAndBodies name. <operative> is her head's name, or her
 * roster name or short name. A body rule and an operative rule multiply.
 *   body measure                 each joint's matrix as last drawn: the
 *                                length of its three axes, then its position
 *   view third|first
 *
 * Groups are bodyshape.c's: head torso pelvis upperarms forearms hands thighs
 * shins feet. A paired group sets both sides.
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include "platform.h"
#include "types.h"
#include "data.h"
#include "bss.h"
#include "game/chr.h"
#include "game/bodyshape.h"
#include "game/player.h"
#include "game/playermgr.h"
#include "lib/model.h"
#include "net/net.h"
#include "mod.h"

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

// one rule's block, a line at a time
static void netConBodyPrintRule(const struct bodyshaperule *rule)
{
	char buf[1024];
	char *line = buf;

	bodyShapeRuleWrite(rule, buf, sizeof(buf));

	while (*line) {
		char *nl = strchr(line, '\n');

		if (nl) {
			*nl = '\0';
		}

		netConPrintf("%s", line);

		if (!nl) {
			break;
		}

		line = nl + 1;
	}
}

/**
 * An operative by any of her names, as the head name the rules are keyed on.
 * A head with no roster entry is taken as it is.
 */
static s32 netConBodyOperative(const char *word, char *out, size_t len)
{
	for (s32 i = 0; i < modOperativeCount(); i++) {
		const struct modoperative *op = modOperativeAt(i);

		if (op && (strcasecmp(word, op->shortname) == 0 || strcasecmp(word, op->name) == 0
					|| strcasecmp(word, op->head) == 0)) {
			snprintf(out, len, "%s", op->head);
			return 1;
		}
	}

	if (modLookupHeadnumByName(word) >= 0) {
		snprintf(out, len, "%s", word);
		return 1;
	}

	return 0;
}

static void netConBodyShape(void)
{
	struct chrdata *chr = g_JointScaleChr;
	f32 shape[BODYGROUP_COUNT][3];
	const char *body;
	const char *head;

	if (!chr || bodyShapeNumJoints() <= 0) {
		netConBodyNo("nobody latched: body latch [chrnum]");
		return;
	}

	body = modGetNameForHeadBodyIndex(chr->bodynum);
	head = chr->headnum >= 0 ? modGetNameForHeadBodyIndex(chr->headnum) : NULL;

	netConPrintf("chr %d body %d %s head %d %s", (s32)chr->chrnum, (s32)chr->bodynum,
			body ? body : "(no name)", (s32)chr->headnum, head ? head : "(no name)");

	netConPrintf("stature %+.1f lift %+.1f fit %.3f stride %.3f", bodyShapeChrStature(chr), bodyShapeChrLift(chr),
			bodyShapeChrFit(chr), bodyShapeChrStride(chr));

	if (chr->model && chr->model->anim) {
		netConPrintf("anim %d speed %.3f animscale %.3f", (s32)chr->model->anim->animnum,
				modelGetAnimSpeed(chr->model), chr->model->anim->animscale);
	}

	if (chr->prop && chr->prop->type == PROPTYPE_PLAYER) {
		const s32 pn = playermgrGetPlayerNumByProp(chr->prop);

		if (pn >= 0 && pn < MAX_PLAYERS && g_Vars.players[pn]) {
			netConPrintf("eye %d crown %d", (s32)g_Vars.players[pn]->vv_eyeheight,
					(s32)g_Vars.players[pn]->vv_headheight);
		}
	}

	bodyShapeResolve(chr->bodynum, chr->headnum, shape);
	netConPrintf("group len width depth");

	for (s32 g = 0; g < BODYGROUP_COUNT; g++) {
		netConPrintf("%s %.3f %.3f %.3f", bodyShapeGroupName(g), shape[g][0], shape[g][1], shape[g][2]);
	}
}

// body for <body|any> [as <operative>] set ... | clear | dump
static void netConBodyFor(const char *arg)
{
	char body[BODYSHAPE_NAME_LEN] = "";
	char who[BODYSHAPE_NAME_LEN] = "";
	char operative[BODYSHAPE_NAME_LEN] = "";
	char verb[16] = "";
	char word[24] = "";
	f32 a, b, c;
	s32 n = 0;

	if (sscanf(arg, "%63s%n", body, &n) != 1) {
		netConBodyNo("body for <body|any> [as <operative>] set <group> <len> <width> <depth> | clear | dump");
		return;
	}
	arg += n;

	if (strcmp(body, "any") == 0) {
		body[0] = '\0';
	} else if (modLookupBodynumByName(body) < 0) {
		netConBodyNo("no body by that name");
		return;
	}

	if (sscanf(arg, " as %63s%n", who, &n) == 1) {
		arg += n;

		if (!netConBodyOperative(who, operative, sizeof(operative))) {
			netConBodyNo("no operative or head by that name");
			return;
		}
	}

	if (!body[0] && !operative[0]) {
		netConBodyNo("name a body, an operative, or both");
		return;
	}

	n = 0;
	sscanf(arg, "%15s%n", verb, &n);
	arg += n;

	if (strcmp(verb, "set") == 0) {
		s32 group;

		if (sscanf(arg, "%23s %f %f %f", word, &a, &b, &c) != 4 || (group = bodyShapeGroupByName(word)) < 0) {
			netConBodyNo("set <group> <len> <width> <depth>");
		} else if (a < 0.05f || a > 4.0f || b < 0.05f || b > 4.0f || c < 0.05f || c > 4.0f) {
			netConBodyNo("scales run 0.05 to 4");
		} else if (!bodyShapeRuleEdit(operative, body, group, a, b, c)) {
			netConBodyNo("no room for another rule");
		} else {
			netConBodyPrintRule(bodyShapeRuleAt(bodyShapeRuleFind(operative, body)));
		}
	} else if (strcmp(verb, "clear") == 0) {
		netConPrintf("%d console rule(s) cleared", bodyShapeRuleClear(operative, body));
	} else if (strcmp(verb, "dump") == 0 || !*verb) {
		s32 i = bodyShapeRuleFind(operative, body);

		if (i < 0) {
			netConBodyNo("no rule for that");
		} else {
			netConBodyPrintRule(bodyShapeRuleAt(i));
		}
	} else {
		netConBodyNo("set <group> <len> <width> <depth> | clear | dump");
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

	s32 touched = true;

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
	} else if (strcmp(sub, "shape") == 0) {
		netConBodyShape();
	} else if (strcmp(sub, "for") == 0) {
		netConBodyFor(arg);
	} else if (strcmp(sub, "dump") == 0) {
		if (bodyShapeNumRules() <= 0) {
			netConPrintf("no rules");
		}

		for (s32 i = 0; i < bodyShapeNumRules(); i++) {
			netConBodyPrintRule(bodyShapeRuleAt(i));
		}
	} else if (strcmp(sub, "bake") == 0) {
		s32 target = -1;

		sscanf(arg, "%23s", word);

		if (strcmp(word, "body") == 0) {
			target = BODYSHAPE_TARGET_BODY;
		} else if (strcmp(word, "operative") == 0) {
			target = BODYSHAPE_TARGET_OPERATIVE;
		} else if (strcmp(word, "outfit") == 0) {
			target = BODYSHAPE_TARGET_OUTFIT;
		}

		if (target < 0) {
			netConBodyNo("body bake body|operative|outfit");
		} else if (!bodyShapeBake(target)) {
			netConBodyNo("nobody latched, or her body or head has no name to file it under");
		} else {
			netConBodyShape();
		}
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
		touched = false;
		netConBodyNo("body [map] | latch [chrnum] | set <group> <len> <width> <depth> | joint <mtx> <x> <y> <z> | isolate on|off | measure | reset | release | shape | for <body|any> [as <operative>] set|clear|dump | bake body|operative|outfit | dump");
	}

	// anything above may have moved the editor's override, which a player's
	// height is worked out from
	if (touched) {
		bodyShapeTouch();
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

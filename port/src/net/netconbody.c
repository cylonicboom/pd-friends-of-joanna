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
 * and `headfit`, one head on one body (game/headfit.h):
 *
 *   headfit [show]               the family scales, the latched pair, and
 *                                what its offset and scale are made of
 *   headfit latch <head> <body>  HeadsAndBodies numbers
 *   headfit offset <n>           added to the pair's y offset; re-bakes
 *   headfit scale <x>            times the pair's neck scale
 *   headfit release              put the pair back
 *   headfit seed ge-on-pd|pd-on-ge <x>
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
#include "game/body.h"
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

	{
		f32 stock, shaped;

		if (bodyShapeChrRig(chr, &stock, &shaped)) {
			const s32 row = chr->bodynum >= 0 && chr->bodynum < g_NumHeadsAndBodies
				? g_HeadsAndBodies[chr->bodynum].height : 0;
			const s32 head = chr->headnum >= 0 && chr->headnum < g_NumHeadsAndBodies
				? g_HeadsAndBodies[chr->headnum].height : 13;

			netConPrintf("rig %.1f shaped %.1f drawn %.1f; row eye %d crown %d; model scale %.4f", stock, shaped,
					shaped * bodyShapeChrFit(chr), row, row + head, chr->model->scale);
		}
	}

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

	{
		f32 lens[BODYGROUP_COUNT];
		const f32 fit = bodyShapeChrFit(chr);
		const f32 target = bodyShapeHeightTarget(chr->bodynum, chr->headnum);

		if (target > 0.0f) {
			netConPrintf("height held at %.0f", target);
		}

		// with her ratios resolved on her own rig; `long` is the part's
		// length as drawn, in world units
		if (!bodyShapeChrGroups(chr, shape, lens)) {
			bodyShapeResolve(chr->bodynum, chr->headnum, shape);
			memset(lens, 0, sizeof(lens));
		}

		netConPrintf("group len width depth long");

		for (s32 g = 0; g < BODYGROUP_COUNT; g++) {
			netConPrintf("%s %.3f %.3f %.3f %.1f", bodyShapeGroupName(g), shape[g][0], shape[g][1], shape[g][2],
					lens[g] * shape[g][0] * fit);
		}
	}
}

// body for <body|any> [as <operative>] set ... | clear | dump
static void netConBodyRuler(void)
{
	const f32 ruler = bodyShapeRulerUpdate();
	const f32 cap = bodyShapeHeightCap();
	const f32 tallest = bodyShapeRulerTallest();

	if (!g_BodyShapeRulerAuto) {
		netConPrintf("ruler %.4f, set by hand: the cap of %.0f is %.1f cm real", ruler, cap, cap / ruler);
	} else if (tallest > cap) {
		netConPrintf("ruler %.4f, auto: the tallest stated, %.1f cm real, stands at the cap of %.0f", ruler, tallest, cap);
	} else {
		netConPrintf("ruler %.4f, auto: nobody is stated over the cap of %.0f", ruler, cap);
	}
}

/**
 * `height` and `heightirl`, for a pair: hold her crown there, or let go.
 */
static void netConBodyHeight(const char *operative, const char *body, const char *verb, const char *arg)
{
	char word[24] = "";
	f32 a;

	const s32 irl = verb[6] != '\0';
	const f32 cap = bodyShapeHeightCap();

	if (sscanf(arg, "%23s", word) != 1) {
		netConBodyNo(irl ? "heightirl <5'8\"|173cm|1.73m> | heightirl free" : "height <cm> | height free");
	} else if (strcmp(word, "free") == 0) {
		bodyShapeRuleHeight(operative, body, 0.0f);
		bodyShapeRulerUpdate();
		netConPrintf("height free");
	} else if (irl) {
		const f32 cm = bodyShapeIrlParse(word);
		const f32 before = g_BodyShapeRuler;

		if (cm < 60.0f || cm > 300.0f) {
			netConBodyNo("heightirl <5'8\"|173cm|1.73m> | heightirl free");
		} else if (!bodyShapeRuleHeightIrl(operative, body, cm)) {
			netConBodyNo("no room for another rule");
		} else {
			// on auto, a new tallest moves the ruler, and everyone on it
			const f32 ruler = bodyShapeRulerUpdate();
			const f32 engine = cm * ruler;

			if (engine > cap + 0.05f) {
				netConPrintf("%.1f cm real is %.1f on the ruler (%.4f): held at the cap, %.0f", cm, engine, ruler, cap);
			} else {
				netConPrintf("%.1f cm real is %.1f on the ruler (%.4f): held there", cm, engine < 60.0f ? 60.0f : engine, ruler);
			}

			if (ruler != before) {
				netConPrintf("the ruler moved from %.4f: everyone stated in real heights moved with it", before);
			}
		}
	} else if (sscanf(word, "%f", &a) != 1 || a <= 0.0f) {
		netConBodyNo("height <cm> | height free");
	} else {
		const f32 hgt = a > cap ? cap : (a < 60.0f ? 60.0f : a);

		if (!bodyShapeRuleHeight(operative, body, hgt)) {
			netConBodyNo("no room for another rule");
		} else if (hgt != a) {
			netConPrintf("held at %.0f (asked %.0f; heights run 60 to the cap, %.0f)", hgt, a, cap);
		} else {
			netConPrintf("held at %.0f", hgt);
		}
	}
}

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
	} else if (strcmp(verb, "ratio") == 0) {
		struct bodyshaperatio ratio;
		char spec[96] = "";

		if (sscanf(arg, "%95s %f", spec, &a) == 1 && strcmp(spec, "clear") == 0) {
			netConPrintf("%d ratio(s) cleared", bodyShapeRuleRatioClear(operative, body));
		} else if (sscanf(arg, "%95s %f", spec, &a) != 2 || !bodyShapeRatioParse(spec, &ratio)) {
			netConBodyNo("ratio <parts>.<len|width|depth>:<parts>.<axis> <value> | ratio clear   (thighs.len:torso.len 0.9, thighs+shins.len:torso.len 1.6; len goes with len)");
		} else if (a < 0.05f || a > 20.0f) {
			netConBodyNo("a ratio runs 0.05 to 20");
		} else {
			ratio.value = a;

			if (!bodyShapeRuleRatio(operative, body, &ratio)) {
				netConBodyNo("no room for another ratio in that rule (8)");
			} else {
				netConBodyPrintRule(bodyShapeRuleAt(bodyShapeRuleFind(operative, body)));
			}
		}
	} else if (strcmp(verb, "height") == 0 || strcmp(verb, "heightirl") == 0) {
		netConBodyHeight(operative, body, verb, arg);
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
		netConBodyNo("set <group> <len> <width> <depth> | ratio <a>.<axis>:<b>.<axis> <value> | height <cm>|free | heightirl <5'8\"|173cm>|free | clear | dump");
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
	} else if (strcmp(sub, "height") == 0 || strcmp(sub, "heightirl") == 0) {
		// the latched chr's, without naming her: filed under her head, so it
		// is hers whatever she wears; under her body if her head has no name
		struct chrdata *chr = g_JointScaleChr;
		const char *head = chr && chr->headnum >= 0 ? modGetNameForHeadBodyIndex(chr->headnum) : NULL;
		const char *bodyname = chr ? modGetNameForHeadBodyIndex(chr->bodynum) : NULL;

		if (!chr) {
			netConBodyNo("nobody latched: body latch [chrnum], or body for <body|any> [as <operative>] height ...");
		} else if (head && head[0]) {
			netConPrintf("for any as %s:", head);
			netConBodyHeight(head, "", sub, arg);
		} else if (bodyname && bodyname[0]) {
			netConPrintf("for %s (her head has no name):", bodyname);
			netConBodyHeight("", bodyname, sub, arg);
		} else {
			netConBodyNo("her body and her head have no name to file it under");
		}
	} else if (strcmp(sub, "ruler") == 0) {
		// engine cm per real cm: what heightirl reads a real height off
		if (sscanf(arg, "%23s", word) == 1 && strcmp(word, "auto") == 0) {
			g_BodyShapeRulerAuto = true;
			bodyShapeTouch();
		} else if (sscanf(arg, "%f", &a) == 1) {
			if (a < 0.2f || a > 3.0f) {
				netConBodyNo("the ruler runs 0.2 to 3, or auto");
				return;
			}

			g_BodyShapeRulerAuto = false;
			g_BodyShapeRuler = a;
			bodyShapeTouch();
		}

		netConBodyRuler();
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

/**
 * headfit: one head on one body, adjusted live. The latch, the re-bake and
 * the breakdown are body.c's (game/headfit.h); the Head Fit window drives the
 * same ones, so a pair latched here shows as latched there.
 */
static const char *const s_headFitPaths[4] = {
	"vanilla table", "ge pair", "entry numbers", "ge on maian, vanilla table",
};

static const char *netConHeadFitName(s32 index)
{
	const char *name = modGetNameForHeadBodyIndex(index);

	return name && name[0] ? name : "-";
}

static void netConHeadFitShow(void)
{
	struct headfitbreakdown fit;

	netConPrintf("seed ge-on-pd %.3f pd-on-ge %.3f", g_HeadFitScaleGeOnPd, g_HeadFitScalePdOnGe);

	if (!bodyGetHeadFitBreakdown(g_HeadFitDebugHeadnum, g_HeadFitDebugBodynum, &fit)) {
		netConPrintf("nothing latched");
		return;
	}

	netConPrintf("head %d %s type %d on body %d %s type %d: %s",
			g_HeadFitDebugHeadnum, netConHeadFitName(g_HeadFitDebugHeadnum), fit.headtype,
			g_HeadFitDebugBodynum, netConHeadFitName(g_HeadFitDebugBodynum), fit.bodytype,
			s_headFitPaths[fit.path & 3]);
	netConPrintf("offset %d = base %d + rim %d + collar %d + jpn %d + yoffset %d + debug %d",
			fit.offset, fit.base, fit.rimterm, fit.collarterm, fit.jpn, fit.yoffset, fit.debugoffset);
	netConPrintf("scale %.4f = entry %.4f x pair %.4f x debug %.4f",
			fit.scale, fit.entryscale, fit.pairscale, fit.debugscale);
}

void netConHeadFit(const char *arg)
{
	char sub[16] = "";
	char word[16] = "";
	s32 headnum;
	s32 bodynum;
	s32 offset;
	f32 scale;
	s32 n = 0;

	sscanf(arg ? arg : "", "%15s%n", sub, &n);
	arg = arg ? arg + n : "";

	if (!*sub || strcmp(sub, "show") == 0) {
		// just the readout
	} else if (strcmp(sub, "latch") == 0) {
		if (sscanf(arg, "%d %d", &headnum, &bodynum) != 2) {
			netConBodyNo("headfit latch <head> <body>");
			return;
		}

		if (!bodyHeadFitLatch(headnum, bodynum)) {
			netConBodyNo("not a pair: a head above 0 and a body that takes one, both in the table");
			return;
		}
	} else if (strcmp(sub, "offset") == 0) {
		if (sscanf(arg, "%d", &offset) != 1) {
			netConBodyNo("headfit offset <n>");
			return;
		}

		if (!bodyHeadFitSetOffset(offset)) {
			netConBodyNo("nothing latched: headfit latch <head> <body>");
			return;
		}
	} else if (strcmp(sub, "scale") == 0) {
		if (sscanf(arg, "%f", &scale) != 1 || !(scale >= 0.05f && scale <= 4.0f)) {
			netConBodyNo("headfit scale <x>, 0.05 to 4");
			return;
		}

		if (!bodyHeadFitSetScale(scale)) {
			netConBodyNo("nothing latched: headfit latch <head> <body>");
			return;
		}
	} else if (strcmp(sub, "release") == 0) {
		bodyHeadFitRelease();
	} else if (strcmp(sub, "seed") == 0) {
		if (sscanf(arg, "%15s %f", word, &scale) != 2 || !(scale >= 0.05f && scale <= 4.0f)) {
			netConBodyNo("headfit seed ge-on-pd|pd-on-ge <x>, 0.05 to 4");
			return;
		}

		if (strcmp(word, "ge-on-pd") == 0) {
			g_HeadFitScaleGeOnPd = scale;
		} else if (strcmp(word, "pd-on-ge") == 0) {
			g_HeadFitScalePdOnGe = scale;
		} else {
			netConBodyNo("headfit seed ge-on-pd|pd-on-ge <x>, 0.05 to 4");
			return;
		}
	} else {
		netConBodyNo("headfit [show] | latch <head> <body> | offset <n> | scale <x> | release | seed ge-on-pd|pd-on-ge <x>");
		return;
	}

	netConHeadFitShow();
}

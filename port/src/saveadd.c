/*
 * --add-player <name> / --add-reality <name>: add a save file, then exit.
 *
 * adduser for a save dir. A player is the profile "Load Player" lists; a
 * Reality is the file "Choose Your Reality" lists. Either or both:
 *
 *   pd --basedir data --savedir saves --add-player kit --add-reality kit
 *
 * The files are written by the game's own writers - mpProfileCreateBlank()
 * and gamefileSave() - so this boots the game far enough for the paks to be
 * up, with no window, no audio and no input (the blind runtime), and never
 * opens a menu or a session. It needs the ROM like any other boot. A name
 * that is already there is refused, as adduser refuses a user it has.
 *
 * stdout is one line a file made; everything else goes to stderr. Exit 0 when
 * every file asked for was made, 1 when one was not, 2 on a bad name.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "types.h"
#include "constants.h"
#include "bss.h"
#include "data.h"
#include "system.h"
#include "game/pak.h"
#include "game/filemgr.h"
#include "game/savebuffer.h"
#include "game/mplayer/mplayer.h"
#include "mpk.h"
#include "mpprofiles.h"
#include "saveadd.h"

#define SAVEADD_MAXFRAMES 900 // 15 s at the blind runtime's 60 Hz

extern s32 g_NetDedicatedMode; // 1 = the blind runtime

static const char *s_addPlayer;
static const char *s_addReality;
static s32 s_addActive;
static s32 s_addFrames;
static s32 s_addFailed;
static s32 s_addSettle;

static void saveAddCheckName(const char *flag, const char *name)
{
	const size_t len = name ? strlen(name) : 0;

	if (len == 0 || len > MPPROFILE_NAME_MAX) {
		fprintf(stderr, "%s: a name is 1 to %d characters\n", flag, MPPROFILE_NAME_MAX);
		exit(2);
	}

	for (size_t i = 0; i < len; i++) {
		if (name[i] < 0x20 || name[i] > 0x7e) {
			fprintf(stderr, "%s: a name is plain ASCII\n", flag);
			exit(2);
		}
	}
}

void saveAddInitFromArgs(void)
{
	s_addPlayer = sysArgGetString("--add-player");
	s_addReality = sysArgGetString("--add-reality");

	if (!sysArgCheck("--add-player") && !sysArgCheck("--add-reality")) {
		return;
	}

	if (sysArgCheck("--add-player")) {
		saveAddCheckName("--add-player", s_addPlayer);
	}

	if (sysArgCheck("--add-reality")) {
		saveAddCheckName("--add-reality", s_addReality);
	}

	s_addActive = 1;
	g_NetDedicatedMode = 1;
	g_SysLogToStderr = 1;
}

s32 saveAddActive(void)
{
	return s_addActive;
}

/*
 * A player by name on any page of the pool. The pages are not all mounted
 * (four channels, any number of pages), and the file list and the hot join
 * scan read mounted devices only, so each page is brought up in turn the way
 * pakFindDeviceForNewFile() brings one up to write to.
 */
static s32 saveAddFindPlayer(const char *wanted, struct fileguid *out)
{
	const s32 numpages = mpkNumPages();
	static u32 fileids[1024];
	struct savebuffer buffer;
	char name[32];
	u32 playtime;

	for (s32 i = 0; i < numpages; i++) {
		const s32 serial = mpkPageSerialAt(i);
		const s8 device = serial > 0 ? pakFindBySerial(serial) : -1;

		if (device < 0 || pakGetFileIdsByType(device, PAKFILETYPE_MPPLAYER, fileids) != 0) {
			continue;
		}

		for (s32 j = 0; fileids[j] != 0; j++) {
			savebufferClear(&buffer);

			if (pakReadBodyAtGuid(device, fileids[j], buffer.bytes, 0) != 0) {
				continue;
			}

			name[0] = '\0';
			mpplayerfileGetOverview((char *)buffer.bytes, name, &playtime);
			name[sizeof(name) - 1] = '\0';
			name[strcspn(name, "\n")] = '\0';

			if (!strcasecmp(name, wanted)) {
				out->fileid = fileids[j];
				out->deviceserial = serial;
				return 1;
			}
		}
	}

	return 0;
}

/*
 * 1 made or refused (done either way), 0 not yet: the paks come up over a
 * few frames and the file list with them.
 */
static s32 saveAddOne(const char *what, u8 filetype, const char *name)
{
	struct fileguid guid;
	s32 ret = filetype == FILETYPE_GAME
		? filemgrFindFileByName(filetype, name, &guid)
		: saveAddFindPlayer(name, &guid);

	if (ret == 2) {
		return 0;
	}

	if (ret == 1) {
		fprintf(stderr, "%s \"%s\" is already there (%04x-%04x)\n", what, name,
				(u32)guid.deviceserial, (u32)guid.fileid);
		s_addFailed = 1;
		return 1;
	}

	ret = filetype == FILETYPE_GAME
		? filemgrCreateReality(name, &guid)
		: mpProfileCreateBlank(name, &guid);

	if (ret == -2 && s_addFrames < SAVEADD_MAXFRAMES) {
		return 0;
	}

	if (ret != 0) {
		fprintf(stderr, "%s \"%s\" could not be made (%s)\n", what, name,
				ret == -2 ? "no pak took it" : "pak error");
		s_addFailed = 1;
		return 1;
	}

	printf("%s \"%s\" %04x-%04x\n", what, name, (u32)guid.deviceserial, (u32)guid.fileid);
	fflush(stdout);
	return 1;
}

void saveAddTick(void)
{
	if (!s_addActive) {
		return;
	}

	if (++s_addFrames > SAVEADD_MAXFRAMES + 60) {
		fprintf(stderr, "--add-player / --add-reality: the save devices never came up\n");
		exit(1);
	}

	if (g_Vars.stagenum != STAGE_CITRAINING || g_Vars.lvframenum <= 30) {
		return;
	}

	// nothing has opened a pak menu, so nothing has asked for the paks: ask
	// the way one does (filemgrTryLoadDefaultFile's reason, too)
	for (s8 device = SAVEDEVICE_CONTROLLERPAK1; device <= SAVEDEVICE_GAMEPAK; device++) {
		if (!mempakIsReady(device)) {
			pak0f1169c8(device, true);
		}
	}

	// a page that is not up yet lists no files, and a name on it would pass
	// for new: give them the 60 tries the default profile loader gives
	if (!mempakIsReady(SAVEDEVICE_GAMEPAK) || ++s_addSettle < 60) {
		return;
	}

	if (s_addPlayer) {
		if (!saveAddOne("player", FILETYPE_MPPLAYER, s_addPlayer)) {
			return;
		}
		s_addPlayer = NULL;
	}

	if (s_addReality) {
		if (!saveAddOne("reality", FILETYPE_GAME, s_addReality)) {
			return;
		}
		s_addReality = NULL;
	}

	// exit's cleanup commits eeprom.bin, the pages and pd.ini
	exit(s_addFailed ? 1 : 0);
}

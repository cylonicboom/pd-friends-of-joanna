#include <stdlib.h>
#include <ctype.h>

#include "nametrace.h" // NAMETRACE: temporary
#include "bss.h"
#include "constants.h"
#include "data.h"
#include "fs.h"
#include "utils.h"
#include "game/body.h"
#include "game/camdraw.h"
#include "game/challenge.h"
#include "game/cheats.h"
#include "game/chrai.h"
#include "game/debug.h"
#include "game/endscreen.h"
#include "game/file.h"
#include "game/game_1531a0.h"
#include "game/game_175f90.h"
#include "game/game_1a78b0.h"
#include "game/gfxmemory.h"
#include "game/lang.h"
#include "game/luaai.h"
#include "det.h"
#include "game/lv.h"
#include "game/mplayer/mplayer.h"
#include "game/mplayer/setup.h"
#include "game/mpstats.h"
#include "game/music.h"
#include "game/objectives.h"
#include "game/pak.h"
#include "asset.h"
#include "game/pdmode.h"
#include "game/player.h"
#include "game/playermgr.h"
#include "game/race.h"
#include "game/smoke.h"
#include "game/splat.h"
#include "game/stubs/game_000840.h"
#include "game/stubs/game_000850.h"
#include "game/stubs/game_000860.h"
#include "game/stubs/game_000870.h"
#include "game/stubs/game_0008e0.h"
#include "game/stubs/game_0008f0.h"
#include "game/stubs/game_000900.h"
#include "game/stubs/game_000910.h"
#include "game/stubs/game_00b180.h"
#include "game/stubs/game_00b200.h"
#include "game/stubs/game_175f50.h"
#include "game/tex.h"
#include "game/timing.h"
#include "game/title.h"
#include "game/training.h"
#include "game/utils.h"
#include "game/zbuf.h"
#include "input.h"
#include "lib/anim.h"
#include "lib/args.h"
#include "lib/audiomgr.h"
#include "lib/boot.h"
#include "lib/crash.h"
#include "lib/debughud.h"
#include "lib/dma.h"
#include "lib/fault.h"
#include "lib/joy.h"
#include "lib/lib_2f490.h"
#include "lib/lib_34d0.h"
#include "lib/main.h"
#include "lib/mema.h"
#include "lib/memp.h"
#include "lib/model.h"
#include "lib/profile.h"
#include "lib/rdp.h"
#include "lib/rmon.h"
#include "lib/rng.h"
#include "lib/rzip.h"
#include "lib/sched.h"
#include "lib/snd.h"
#include "lib/str.h"
#include "lib/vars.h"
#include "lib/vi.h"
#include "lib/videbug.h"
#include "lib/vm.h"
#include "mod.h"
#include "mpsetups.h"
#include "soloprogress.h"
#include <unistd.h>
#include "system.h"
#include "savequeue.h"
#include "saveadd.h"
#include "types.h"
#include "video.h"
#include <PR/ultrasched.h>
#include <string.h>
#include <ultra64.h>
#include "watchdog.h"
#include "net/net.h"
#include "headless.h"
#include "game/prop.h"
#include "game/bg.h"
#include "game/bondgun.h"
#include "game/bondmove.h"
#include "game/camera.h"
#include "game/game_0b0fd0.h"
#include "game/mplayer/scenarios.h"
#include "lib/mtx.h"

extern s32 g_CamRoom; // bg.c: the room bgTickPortals floods from
#include "prof.h"

extern u32 g_NumModDirs;
extern u8 *g_MempHeap;
extern u32 g_MempHeapSize;
extern bool gfx_external_textures_enabled;

void rngSetSeed(u32 seed);

bool var8005d9b0 = false;
s32 g_StageNum = STAGE_TITLE;
u32 g_MainMemaHeapSize = 1024 * 300;

/**
 * fojo (#352): the mema heap sits flush against a read-only guard.
 *
 * It was a MEMPOOL_STAGE allocation with the stage's next allocations right
 * behind it - langReset's text banks first, exactly as the vanilla note in
 * memaReset says ("mema can allocate past the end of its heap. This would
 * overflow into the gun names language file"). Something at the title picker
 * writes past the end of the heap: it corrupted the MPMENU bank (the Air Base
 * hangar blurb, a wild char* in menuCalculateItemSize), then with the banks
 * sealed elsewhere the font glyph table, then the hud message array. The heap
 * now ends exactly where MEMA_GUARD read-only bytes begin, so that write
 * faults on the instruction that makes it.
 *
 * One region, grown only, reused every stage; an outgrown region is left
 * mapped (stale mema pointers from an earlier stage keep pointing at memory)
 * and its guard stays sealed. Falls back to the stage pool if unmappable.
 */
#define MEMA_GUARD (64 * 1024)

u8 *g_MemaGuardStart = NULL;
u32 g_MemaGuardSize = 0;
static u8 *g_MemaRegion = NULL;
static u32 g_MemaRegionSize = 0;

static void *mainMemaHeap(u32 size)
{
  if (g_MemaRegion == NULL || size > g_MemaRegionSize) {
    // 64K multiples keep the guard page-aligned on 4K and 16K page systems
    const u32 rsize = (size + MEMA_GUARD - 1) / MEMA_GUARD * MEMA_GUARD;
    u8 *region = sysMemPagesAlloc(rsize + MEMA_GUARD);

    if (region == NULL) {
      sysLogPrintf(LOG_WARNING, "mema: could not map 0x%x bytes; heap goes in the stage pool, unguarded", rsize + MEMA_GUARD);
      return mempAlloc(size, MEMPOOL_STAGE);
    }

    g_MemaRegion = region;
    g_MemaRegionSize = rsize;
    g_MemaGuardStart = region + rsize;
    g_MemaGuardSize = MEMA_GUARD;

    if (!sysMemPagesProtect(g_MemaGuardStart, MEMA_GUARD, true)) {
      sysLogPrintf(LOG_WARNING, "mema: guard at %p could not be sealed (no page protection here)", (void *)g_MemaGuardStart);
    }
  }

  // the heap's last byte is the byte before the guard
  u8 *heap = g_MemaGuardStart - size;
  memset(heap, 0, size);
  sysLogPrintf(LOG_NOTE, "mema: heap %p (+0x%x), guard %p (+0x%x)", (void *)heap, size, (void *)g_MemaGuardStart, g_MemaGuardSize);

  return heap;
}
bool var8005d9bc = false;
s32 var8005d9c0 = 0;
s32 var8005d9c4 = 0;
bool g_MainGameLogicEnabled = true;
u32 g_MainNumGfxTasks = 0;
bool g_MainIsEndscreen = false;
s32 g_DoBootPakMenu = 0;

u32 var8005dd3c = 0x00000000;
u32 var8005dd40 = 0x00000000;
u32 var8005dd44 = 0x00000000;
u32 var8005dd48 = 0x00000000;
u32 var8005dd4c = 0x00000000;
u32 var8005dd50 = 0x00000000;
s32 g_MainChangeToStageNum = -1;
bool g_MainIsDebugMenuOpen = false;

/*
 * Per-stagenum allocation overrides, from a modconfig's `allocation` key. The
 * string is duplicated once per stagenum and replaced, not leaked, on a
 * re-parse. See the lookup below for how it is consulted.
 */
static char *g_ModStageAllocation[NUM_STAGENUMS];

void stageSetModAllocation(s32 stagenum, const char *string)
{
	char *dup;

	if (stagenum < 0 || stagenum >= NUM_STAGENUMS || !string) {
		return;
	}

	if (g_ModStageAllocation[stagenum] && strcmp(g_ModStageAllocation[stagenum], string) == 0) {
		return;
	}

	dup = strDuplicate(string);

	if (!dup) {
		return;
	}

	free(g_ModStageAllocation[stagenum]);
	g_ModStageAllocation[stagenum] = dup;
}

const char *stageGetModAllocation(s32 stagenum)
{
	if (stagenum < 0 || stagenum >= NUM_STAGENUMS) {
		return NULL;
	}

	return g_ModStageAllocation[stagenum];
}

struct stageallocation g_StageAllocations8Mb[] = {
	{ STAGE_CITRAINING,    "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_DEFECTION,     "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_INVESTIGATION, "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_EXTRACTION,    "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_CHICAGO,       "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_G5BUILDING,    "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_VILLA,         "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma600" },
	{ STAGE_INFILTRATION,  "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma500" },
	{ STAGE_RESCUE,        "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma500" },
	{ STAGE_ESCAPE,        "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma500" },
	{ STAGE_AIRBASE,       "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_AIRFORCEONE,   "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_CRASHSITE,     "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_PELAGIC,       "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_DEEPSEA,       "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_DEFENSE,       "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_ATTACKSHIP,    "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_SKEDARRUINS,   "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700" },
	{ STAGE_MP_SKEDAR,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_RAVINE,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_PIPES,      "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_G5BUILDING, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_SEWERS,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_WAREHOUSE,  "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_BASE,       "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_COMPLEX,    "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_TEMPLE,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_FELICITY,   "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_AREA52,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_GRID,       "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_CARPARK,    "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_RUINS,      "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_FORTRESS,   "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_MP_VILLA,      "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_RUN,      "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_MP2,      "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_MP6,      "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_MP7,      "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_MP8,      "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_MP14,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_MP16,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_MP17,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_MP18,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_MP19,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_MP20,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_ASH,      "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_28,            "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_MBR,           "-ml0 -me0 -mgfx120 -mvtx100 -ma700"            },
	{ STAGE_TEST_SILO,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_24,            "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_MAIANSOS,      "-ml0 -me0 -mgfx120 -mvtx100 -ma500"            },
	{ STAGE_RETAKING,      "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_TEST_DEST,     "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_2B,            "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_WAR,           "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_TEST_UFF,      "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_TEST_OLD,      "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_DUEL,          "-ml0 -me0 -mgfx120 -mvtx100 -ma700"            },
	{ STAGE_TEST_LAM,      "-ml0 -me0 -mgfx120 -mvtx98 -ma400"             },
	{ STAGE_TEST_ARCH,     "-ml0 -me0 -mgfx200 -mvtx200 -ma400"            },
	{ STAGE_TEST_LEN,      "-ml0 -me0 -mgfx120 -mvtx98 -ma300"             },
    // fojo (#352): the title stage hosts the profile picker (a file manager,
    // like CI) over the slow stars, not just logos. vanilla's -mvtx20 / -ma001
    // were overrun every frame the picker was up; give it CI's budget.
    {STAGE_TITLE, "-ml0 -me0 -mgfx120 -mvtx98 -ma400"},
#ifndef PLATFORM_N64
    // GoldenEye X Mod
    {STAGE_EXTRA1, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"},  // Frigate
    {STAGE_EXTRA2, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"},  // Complex
    {STAGE_EXTRA3, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"},  // Train
    {STAGE_EXTRA4, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"},  // Archives
    {STAGE_EXTRA5, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"},  // Aztec
    {STAGE_EXTRA6, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"},  // Tample
    {STAGE_EXTRA7, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"},  // Icicle Pyramid
    {STAGE_EXTRA8, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"},  // Caves
    {STAGE_EXTRA9, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"},  // Library
    {STAGE_EXTRA10, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Facility
    {STAGE_EXTRA11, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Bunker
    {STAGE_EXTRA12, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Caverns
    {STAGE_EXTRA13, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Basement
    {STAGE_EXTRA14, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Egyptian
    {STAGE_EXTRA15, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Stack
    {STAGE_EXTRA16, "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700"}, // Runway
    {STAGE_EXTRA17, "-ml0 -me0 -mgfx110 -mgfxtra80 -mvtx100 -ma700"}, // Control
    // Kakariko Village Mod
    {STAGE_EXTRA18, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Tawfret Ruins
    {STAGE_EXTRA19, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Targitzan's Temple
    // Goldfinger 64 Mod
    {STAGE_EXTRA20, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Junkyard
    {STAGE_EXTRA21, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Steel Mill
    {STAGE_EXTRA22, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Mall
    {STAGE_EXTRA23, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Tunnels
    // Additional
    {STAGE_EXTRA24, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // Rogue
    {STAGE_EXTRA25, "-ml0 -me0 -mgfx120 -mvtx200 -ma400"}, // Paradox
    {STAGE_EXTRA26, "-ml0 -me0 -mgfx200 -mvtx200 -ma400"}, // War Colors
#endif
	{ 0,                   "-ml0 -me0 -mgfx120 -mvtx98 -ma300"             },
};

struct stageallocation g_StageAllocations4Mb[] = {
	{ STAGE_MP_SKEDAR,     "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_PIPES,      "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_AREA52,     "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_RAVINE,     "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_G5BUILDING, "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_SEWERS,     "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_WAREHOUSE,  "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_BASE,       "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_COMPLEX,    "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_TEMPLE,     "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_FELICITY,   "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_GRID,       "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_TEST_RUN,      "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_CARPARK,    "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_RUINS,      "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_MP_FORTRESS,   "-ml0 -me0 -mgfx96 -mvtx96 -ma130"              },
	{ STAGE_MP_VILLA,      "-ml0 -me0 -mgfx96 -mvtx96 -ma140"              },
	{ STAGE_TEST_MP2,      "-ml0 -me0 -mgfx96 -mvtx96 -ma115"              },
	{ STAGE_TEST_MP6,      "-ml0 -me0 -mgfx96 -mvtx96 -ma115"              },
	{ STAGE_TEST_MP7,      "-ml0 -me0 -mgfx96 -mvtx96 -ma115"              },
	{ STAGE_TEST_MP8,      "-ml0 -me0 -mgfx96 -mvtx96 -ma115"              },
	{ STAGE_TEST_MP14,     "-ml0 -me0 -mgfx96 -mvtx96 -ma115"              },
	{ STAGE_TEST_MP16,     "-ml0 -me0 -mgfx96 -mvtx96 -ma115"              },
	{ STAGE_TEST_MP17,     "-ml0 -me0 -mgfx96 -mvtx96 -ma115"              },
	{ STAGE_TEST_MP18,     "-ml0 -me0 -mgfx96 -mvtx96 -ma115"              },
	{ STAGE_TEST_MP19,     "-ml0 -me0 -mgfx96 -mvtx96 -ma115"              },
	{ STAGE_TEST_MP20,     "-ml0 -me0 -mgfx96 -mvtx96 -ma115"              },
	{ STAGE_TEST_LEN,      "-ml0 -me0 -mgfx100 -mvtx96 -ma120"             },
	{ STAGE_4MBMENU,       "-mgfx100 -mvtx50 -ma50"                        },
    // fojo (#352): the title stage hosts the profile picker (a file manager,
    // like CI) over the slow stars, not just logos. vanilla's -mvtx20 / -ma001
    // were overrun every frame the picker was up; give it CI's budget.
    {STAGE_TITLE, "-ml0 -me0 -mgfx120 -mvtx98 -ma400"},
	{ 0,                   "-ml0 -me0 -mgfx100 -mvtx96 -ma300"             },
};

Gfx var8005dcc8[] = {
    gsSPSegment(0x00, 0x00000000), gsSPDisplayList(&var800613a0),
    gsSPDisplayList(&var80061380), gsDPFullSync(),
	gsSPEndDisplayList(),
};

s32 g_MainIsBooting = 1;

void mainInit(void) {
	s32 x;
	s32 i;
	s32 j;
	u32 addr;

	faultInit();
	dmaInit();
	amgrInit();
	varsInit();
  // stagenum init for mod loading
  for (s32 i = 0; i < ARRAYCOUNT(g_ModStageNums); ++i) {
    // Assume any mod-specific stages use the master mod's ssettings
    g_ModStageNums[i] = 0;
  }
	mempInit();
	memaInit();
	joyInit();
	joyReset();

	var8005d9b0 = rmonIsDisabled();

	g_Is4Mb = (osGetMemSize() <= 0x400000);
	g_VmShowStats = 0;

	// no copyright screen
	viSetMode(VIMODE_HI);
	viConfigureForLegal();
	viBlack(true);
	viUpdateMode();

	filesInit();

	if (var8005d9b0) {
		argSetString("          -ml0 -me0 -mgfx100 -mvtx50 -mt700 -ma400");
	}

	mempSetHeap(g_MempHeap, g_MempHeapSize);

	mempResetPool(MEMPOOL_8);
	mempResetPool(MEMPOOL_PERMANENT);
	crashReset();
	challengesInit();
	utilsInit();
	texInit();
  // capture vanilla surface types
  // so we can restore them later if needed
  extern struct texturesurfaceconfig g_VanillaTextures[NUM_TEXTURES];
  for (s32 i = 0; i < NUM_TEXTURES; i++) {
    g_VanillaTextures[i].surfacetype = g_Textures[i].surfacetype;
    g_VanillaTextures[i].soundsurfacetype = g_Textures[i].soundsurfacetype;
  }
  if (fsGetModDir()) {
    modInit();
    // load all mods, then load mod 0 again
    for (s32 i = 0; i < g_NumModDirs; ++i) {
      g_ModNum = i;
      modConfigLoad(MOD_CONFIG_FNAME);
    }
    g_ModNum = 0;
    modConfigLoad(MOD_CONFIG_FNAME);
  }

  // Build the arena list once every modconfig has been read. With no
  // mod-declared MP stage this leaves g_MpArenas on the vanilla table and
  // g_NumMpArenaGroups at 0, which is the unmodded game's exact state.
  mpArenasRebuild();
  modStageRegReport();

	langInit();
	lvInit();
	cheatsInit();
	textInit();
	dhudInit();
	playermgrInit();
	frametimeInit();
	profileInit();
	smokesInit();
	mpInit(true);
	pheadInit();
	paksInit();
	pheadInit2();
	animsInit();
	racesInit();
	bodiesInit();
	titleInit();

	modelSetDistanceChecksDisabled(true); // don't use LODs

	g_MainIsBooting = 0;
}

/*
 * The asset command line: the engine as a file tool.
 *
 *   pd --asset ls   <path>              one item per line: canonical path, size
 *   pd --asset test <path>[,<path>...]  exit 0 if every path exists, 1 if not
 *   pd --asset stat <path>[,<path>...]  one line per path: rc, path, owner, id, sub, exists, size
 *   pd --asset get  <path> [--asset-out <file>]   the bytes, to the file or stdout
 *   pd --asset get  <container> --asset-out <dir>  every item under it, one file each
 *   pd --asset link <path>              what the path links to (stage field, head...)
 *   pd --asset find <drive:[/owner/]glob>  names matching, * and ? wildcards, case-blind
 *   pd --asset count <drive:[/owner]>   how many, and for file: how many per leading letter
 *   pd --asset info                     the build, the ROM, the roster, the rom sources
 *   --asset-json                        stat, ls, find and info emit JSON
 *
 * The verbs are `pdt rom`'s (list, files, extract, info, search, count) over
 * every drive instead of one ROM image, so a Python ROM reader is not
 * needed for anything the engine already knows.
 *
 * Runs once every table the drives read is populated and before any stage
 * loads, then exits. Answers come off the live modloader - the roster, the
 * mounted rom sources, the per-mod filetables - so they are the game's
 * answers, not a ROM parser's. Logs go to stderr so stdout is the result.
 * This is what `pdt asset` calls; --asset-probe is the older spelling of
 * `stat` and stays for the scripts that use it.
 */
struct assetCliLsCtx {
  s32 json;
  s32 count;
};

static void assetCliJsonString(const char *s)
{
  putchar('"');
  for (; s && *s; ++s) {
    if (*s == '"' || *s == '\\') {
      putchar('\\');
    }
    putchar(*s);
  }
  putchar('"');
}

static void assetCliStatLine(const char *given, s32 rc, const struct assetref *ref, s32 json)
{
  char path[160] = "";
  u32 size = 0;
  s32 exists = 0;
  void *data = NULL;

  if (rc == ASSET_OK) {
    assetFormat(ref, path, sizeof(path));
    exists = assetExists(ref);
    data = assetLoad(ref, &size);
  }

  if (json) {
    printf("{\"given\":");
    assetCliJsonString(given);
    printf(",\"rc\":%d,\"path\":", rc);
    assetCliJsonString(path[0] ? path : NULL);
    printf(",\"owner\":%d,\"id\":%d,\"sub\":%d,\"via\":%d,\"exists\":%d,\"load\":%s,\"size\":%u}\n",
        ref->owner, ref->id, ref->sub, ref->via, exists, data ? "true" : "false", size);
  } else {
    printf("%s\trc=%d\tpath=%s\towner=%d\tid=%d\tsub=%d\texists=%d\tload=%s\tsize=%u\n",
        given, rc, path[0] ? path : "-", ref->owner, ref->id, ref->sub, exists,
        data ? "yes" : "no", size);
  }
}

static s32 assetCliLsVisit(const struct assetref *ref, const char *name, void *vctx)
{
  struct assetCliLsCtx *ctx = (struct assetCliLsCtx *)vctx;
  char path[160] = "";

  assetFormat(ref, path, sizeof(path));
  ctx->count++;

  if (ctx->json) {
    printf("{\"path\":");
    assetCliJsonString(path);
    printf(",\"name\":");
    assetCliJsonString(name);
    printf(",\"owner\":%d,\"id\":%d,\"sub\":%d}\n", ref->owner, ref->id, ref->sub);
  } else {
    printf("%s\n", path[0] ? path : name);
  }

  return 1;
}

/* walk a comma-separated list; fn returns 0 to make the whole run fail */
static s32 assetCliEach(const char *list, s32 (*fn)(const char *path, void *ctx), void *ctx)
{
  char buf[2048];
  char *cursor = buf;
  s32 ok = 1;

  snprintf(buf, sizeof(buf), "%s", list);

  while (cursor && *cursor) {
    char *comma = strchr(cursor, ',');

    if (comma) {
      *comma = '\0';
    }

    if (!fn(cursor, ctx)) {
      ok = 0;
    }

    cursor = comma ? comma + 1 : NULL;
  }

  return ok;
}

static s32 assetCliStatOne(const char *path, void *ctx)
{
  struct assetref ref;
  s32 rc = assetResolve(path, &ref);

  assetCliStatLine(path, rc, &ref, *(s32 *)ctx);
  return 1;
}

static s32 assetCliTestOne(const char *path, void *ctx)
{
  struct assetref ref;
  s32 ok = assetResolve(path, &ref) == ASSET_OK && assetExists(&ref) == 1;

  (void)ctx;
  printf("%s\t%s\n", ok ? "yes" : "no", path);
  return ok;
}

static s32 assetCliLinkOne(const char *path, void *ctx)
{
  struct assetref ref;
  struct assetref target;
  char out[160] = "";
  s32 rc = assetResolve(path, &ref);

  (void)ctx;

  if (rc == ASSET_OK && assetLink(&ref, &target) == ASSET_OK) {
    assetFormat(&target, out, sizeof(out));
  }

  printf("%s\t%s\n", path, out[0] ? out : "-");
  return out[0] != '\0';
}

/* * and ? only, case-blind; no character classes, no escapes. Enough for
 * "Chead*", "*setup*Z", "bg_mp?_*" and the like, and one function instead
 * of fnmatch on a platform set that includes MSVC. */
static s32 assetCliGlob(const char *pat, const char *s)
{
  while (*pat) {
    if (*pat == '*') {
      while (*pat == '*') {
        pat++;
      }

      if (!*pat) {
        return 1;
      }

      for (; *s; ++s) {
        if (assetCliGlob(pat, s)) {
          return 1;
        }
      }

      return 0;
    }

    if (!*s) {
      return 0;
    }

    if (*pat != '?' && tolower((unsigned char)*pat) != tolower((unsigned char)*s)) {
      return 0;
    }

    pat++;
    s++;
  }

  return *s == '\0';
}

struct assetCliFindCtx {
  const char *glob;
  s32 json;
  s32 count;
};

static s32 assetCliFindVisit(const struct assetref *ref, const char *name, void *vctx)
{
  struct assetCliFindCtx *ctx = (struct assetCliFindCtx *)vctx;
  const char *base = strrchr(name, '/');

  /* match the whole name and, separately, its basename: a vanilla file is
   * "bgdata/bg_mp8.seg" and a modder types "bg_mp8*" */
  if (!assetCliGlob(ctx->glob, name) && !(base && assetCliGlob(ctx->glob, base + 1))) {
    return 1;
  }

  {
    struct assetCliLsCtx ls = { ctx->json, 0 };
    assetCliLsVisit(ref, name, &ls);
  }

  ctx->count++;
  return 1;
}

struct assetCliCountCtx {
  s32 total;
  s32 byLetter[128];
};

static s32 assetCliCountVisit(const struct assetref *ref, const char *name, void *vctx)
{
  struct assetCliCountCtx *ctx = (struct assetCliCountCtx *)vctx;
  const char *base = strrchr(name, '/');
  unsigned char c;

  (void)ref;
  ctx->total++;
  c = (unsigned char)(base ? base[1] : name[0]);

  if (c < 128) {
    ctx->byLetter[c]++;
  }

  return 1;
}

struct assetCliGetAllCtx {
  const char *dir;
  s32 written;
  s32 failed;
};

/* An item name can contain '/', and the part before it can itself be an
 * item: mod_fojo has the head "CheadX" AND its textures "CheadX/0116.bin",
 * which no filesystem can hold as a file and a directory of one name. So
 * the export is flat and the '/' becomes "__": CheadX and CheadX__0116.bin
 * side by side, every head's 0116.bin distinct. The same rule as pdt rom's
 * extract, which is flat too. */
static void assetCliFlatten(const char *name, char *dst, u32 len)
{
  u32 w = 0;

  for (const char *r = name; *r && w + 3 < len; ++r) {
    if (*r == '/') {
      dst[w++] = '_';
      dst[w++] = '_';
    } else {
      dst[w++] = *r;
    }
  }

  dst[w] = '\0';
}

static s32 assetCliGetAllVisit(const struct assetref *ref, const char *name, void *vctx)
{
  struct assetCliGetAllCtx *ctx = (struct assetCliGetAllCtx *)vctx;
  char out[FS_MAXPATH];
  u32 size = 0;
  void *data = assetLoad(ref, &size);
  FILE *f;

  if (!data) {
    /* a stage row, a mod entry, a texture with nothing behind it: not
     * bytes, not a failure */
    return 1;
  }

  {
    char flat[FS_MAXPATH];

    assetCliFlatten(name, flat, sizeof(flat));
    snprintf(out, sizeof(out), "%s/%s", ctx->dir, flat);
  }

  f = fopen(out, "wb");

  if (!f || fwrite(data, 1, size, f) != size) {
    fprintf(stderr, "--asset get: could not write %s\n", out);
    ctx->failed++;
  } else {
    ctx->written++;
  }

  if (f) {
    fclose(f);
  }

  return 1;
}

static s32 assetCliInfoCount(const char *root)
{
  struct assetCliCountCtx ctx;
  memset(&ctx, 0, sizeof(ctx));
  return assetEnumerate(root, assetCliCountVisit, &ctx) >= 0 ? ctx.total : 0;
}

static void assetCliInfo(s32 json)
{
  static const char *const roots[] = { "file:/vanilla", "file:", "tex:", "stage:", "head:", "body:", "hand:", "seg:", "rom:", "mod:" };
  s32 counts[10];
  const char *version =
#ifdef VERSION_HASH
    VERSION_BRANCH " " VERSION_HASH " (" VERSION_TARGET ")";
#else
    "unknown";
#endif

  for (u32 i = 0; i < 10; ++i) {
    counts[i] = assetCliInfoCount(roots[i]);
  }

  if (json) {
    printf("{\"version\":");
    assetCliJsonString(version);
    printf(",\"basedir\":");
    assetCliJsonString(fsGetBaseDir());
    printf(",\"rom\":{\"present\":%s,\"size\":%u},\"mods\":[", g_RomFile ? "true" : "false", g_RomFileSize);

    for (u32 i = 0; i < g_NumModDirs; ++i) {
      printf("%s", i ? "," : "");
      assetCliJsonString(modDirs[i]);
    }

    printf("],\"romsources\":[");

    for (s32 i = 0; i < romsourceCount(); ++i) {
      const char *id = NULL;
      const char *file = NULL;
      u8 mounted = 0;

      romsourceInfo(i, &id, &file, &mounted);
      printf("%s{\"id\":", i ? "," : "");
      assetCliJsonString(id);
      printf(",\"file\":");
      assetCliJsonString(file);
      printf(",\"mounted\":%s}", mounted ? "true" : "false");
    }

    printf("],\"counts\":{");

    for (u32 i = 0; i < 10; ++i) {
      printf("%s", i ? "," : "");
      assetCliJsonString(roots[i]);
      printf(":%d", counts[i]);
    }

    printf("}}\n");
    return;
  }

  printf("version\t%s\n", version);
  printf("basedir\t%s\n", fsGetBaseDir());
  printf("rom\t%s\t%u bytes\n", g_RomFile ? "loaded" : "none", g_RomFileSize);

  for (u32 i = 0; i < g_NumModDirs; ++i) {
    printf("mod\t%u\t%s\n", i, modDirs[i]);
  }

  for (s32 i = 0; i < romsourceCount(); ++i) {
    const char *id = NULL;
    const char *file = NULL;
    u8 mounted = 0;

    romsourceInfo(i, &id, &file, &mounted);
    printf("romsource\t%s\t%s\t%s\n", id, mounted ? "mounted" : "missing", file);
  }

  for (u32 i = 0; i < 10; ++i) {
    printf("count\t%s\t%d\n", roots[i], counts[i]);
  }
}

static void assetCliFromArgs(void)
{
  const char *verb = sysArgGetString("--asset");
  const char *probe = sysArgGetString("--asset-probe");
  const char *out = sysArgGetString("--asset-out");
  const s32 json = sysArgCheck("--asset-json");
  const char *arg;
  s32 status = 0;

  if (probe && probe[0]) {
    /* the older spelling: stat, text, and the name it had */
    s32 j = json;
    assetCliEach(probe, assetCliStatOne, &j);
    fflush(stdout);
    // _exit, not exit: the atexit cleanup writes pd.ini and this runs before
    // the guest players' [MpPlayer.PlayerN] sections are bound, so their
    // properties would be dropped. See mpsetupProbeFromArgs.
    _exit(0);
  }

  if (!verb || !verb[0]) {
    return;
  }

  arg = sysArgGetString2("--asset");

  if (!strcmp(verb, "info")) {
    assetCliInfo(json);
    fflush(stdout);
    _exit(0);
  }

  if (!arg) {
    fprintf(stderr, "--asset %s: a path is required\n", verb);
    _exit(2);
  }

  if (!strcmp(verb, "ls")) {
    struct assetCliLsCtx ctx = { json, 0 };
    s32 n = assetEnumerate(arg, assetCliLsVisit, &ctx);

    if (n < 0) {
      fprintf(stderr, "--asset ls %s: rc=%d\n", arg, n);
      status = 1;
    }
  } else if (!strcmp(verb, "stat")) {
    s32 j = json;
    assetCliEach(arg, assetCliStatOne, &j);
  } else if (!strcmp(verb, "test")) {
    status = assetCliEach(arg, assetCliTestOne, NULL) ? 0 : 1;
  } else if (!strcmp(verb, "link")) {
    status = assetCliEach(arg, assetCliLinkOne, NULL) ? 0 : 1;
  } else if (!strcmp(verb, "find")) {
    /* drive:[/owner/]glob - the glob is the last segment unless the path
     * is a bare drive, and the container it is searched under is the rest */
    char root[256];
    const char *slash = strrchr(arg, '/');
    struct assetCliFindCtx ctx = { NULL, json, 0 };
    s32 n;

    if (slash && slash[1]) {
      u32 len = (u32)(slash - arg);

      if (len >= sizeof(root)) {
        fprintf(stderr, "--asset find: path too long\n");
        _exit(2);
      }

      memcpy(root, arg, len);
      root[len] = '\0';
      ctx.glob = slash + 1;

      /* "file:/Chead*" - the segment before the glob was the drive, not an
       * owner; assetEnumerate wants "file:" or "file:/" for the root and
       * would otherwise read "Chead*" as an owner it cannot find */
    } else {
      snprintf(root, sizeof(root), "%s", arg);
      ctx.glob = "*";
    }

    n = assetEnumerate(root, assetCliFindVisit, &ctx);

    if (n < 0) {
      /* the segment before the glob may have been an owner the enumerate
       * could not split; try the whole thing as a root with no glob */
      fprintf(stderr, "--asset find %s: rc=%d under %s\n", arg, n, root);
      status = 1;
    } else if (!ctx.count) {
      status = 1;
    }
  } else if (!strcmp(verb, "count")) {
    struct assetCliCountCtx ctx;
    s32 n;

    memset(&ctx, 0, sizeof(ctx));
    n = assetEnumerate(arg, assetCliCountVisit, &ctx);

    if (n < 0) {
      fprintf(stderr, "--asset count %s: rc=%d\n", arg, n);
      status = 1;
    } else if (json) {
      s32 first = 1;

      printf("{\"path\":");
      assetCliJsonString(arg);
      printf(",\"total\":%d,\"byLetter\":{", ctx.total);

      for (s32 c = 0; c < 128; ++c) {
        if (ctx.byLetter[c]) {
          printf("%s\"%c\":%d", first ? "" : ",", (char)c, ctx.byLetter[c]);
          first = 0;
        }
      }

      printf("}}\n");
    } else {
      printf("total\t%d\n", ctx.total);

      for (s32 c = 0; c < 128; ++c) {
        if (ctx.byLetter[c]) {
          printf("%c\t%d\n", (char)c, ctx.byLetter[c]);
        }
      }
    }
  } else if (!strcmp(verb, "get") && out && out[0] && strcmp(out, "-") && assetEnumerate(arg, assetCliCountVisit, &(struct assetCliCountCtx){0}) > 0) {
    /* a container: every item under it, one file each, into the dir */
    struct assetCliGetAllCtx ctx = { out, 0, 0 };

    /* mkdir's EEXIST is fine; a dir that cannot be made shows up as write
     * failures below, one per file */
    fsCreateDir(out);
    assetEnumerate(arg, assetCliGetAllVisit, &ctx);
    fprintf(stderr, "%s: %d file(s) -> %s%s\n", arg, ctx.written, out,
        ctx.failed ? " (with failures)" : "");
    status = ctx.failed ? 1 : 0;
  } else if (!strcmp(verb, "get")) {
    struct assetref ref;
    u32 size = 0;
    void *data = NULL;
    s32 rc = assetResolve(arg, &ref);

    if (rc == ASSET_OK) {
      data = assetLoad(&ref, &size);
    }

    if (!data) {
      fprintf(stderr, "--asset get %s: rc=%d, nothing to load\n", arg, rc);
      status = 1;
    } else if (out && out[0] && strcmp(out, "-")) {
      FILE *f = fopen(out, "wb");

      if (!f || fwrite(data, 1, size, f) != size) {
        fprintf(stderr, "--asset get %s: could not write %s\n", arg, out);
        status = 1;
      } else {
        fprintf(stderr, "%s: %u bytes -> %s\n", arg, size, out);
      }

      if (f) {
        fclose(f);
      }
    } else {
      fwrite(data, 1, size, stdout);
    }
  } else {
    fprintf(stderr, "--asset %s: unknown verb (ls, stat, test, link, get, find, count, info)\n", verb);
    status = 2;
  }

  fflush(stdout);
  _exit(status);
}

void mainProc(void) {
	mainInit();
	modScanAllMods();
  modCacheAllConfigs();
  modStageDumpOwnership("scan");
  for (s32 i = 0; i < g_NumModDirs; i++) {
    sysLogPrintf(LOG_NOTE, "mainProc: initial modSwitch for mod %d", i);
    modSwitch(i, -1);
  }
  sysLogPrintf(LOG_NOTE, "mainProc: caching all mod configs");
  sysLogPrintf(LOG_NOTE, "mainProc: initial modSwitch for mod 0");
  modSwitch(0, -1);
  assetCliFromArgs();
  mpsetupProbeFromArgs();
  soloProgressProbeFromArgs();
	rdpInit();
	sndInit();

	while (true) {
		mainLoop();
	}
}

/**
 * It's suspected that this function would have allowed developers to override
 * the value of variables while the game is running in order to view their
 * effects immediately rather than having to recompile the game each time.
 *
 * The developers would have used rmon to create a table of name/value pairs,
 * then this function would have looked up the given variable name in the table
 * and written the new value to the variable's address.
 */
void mainOverrideVariable(char *name, void *value) {
	// empty
}

/**
 * This function enters an infinite loop which iterates once per stage load.
 * Within this loop is an inner loop which runs very frequently and decides
 * whether to run mainTick on each iteration.
 *
 * NTSC beta checks two shorts at an offset 64MB into the development board
 * and refuses to continue if they are not any of the allowed values.
 * Decomp patches these reads in its build system so it can be played
 * without the development board.
 */
void mainLoop(void) {
	s32 ending = false;
	s32 index;
	s32 numplayers;
	u32 stack;

	func0f175f98();

	var8005d9c4 = 0;
	argGetLevel(&g_StageNum);

	if (g_DoBootPakMenu) {
		g_Vars.pakstocheck = 0xfd;
		g_StageNum = STAGE_BOOTPAKMENU;
	}

	if (g_StageNum != STAGE_TITLE) {
		titleSetNextStage(g_StageNum);

		if (g_StageNum < STAGE_TITLE) {
			func0f01b148(0);

			if (argFindByPrefix(1, "-hard")) {
				lvSetDifficulty(argFindByPrefix(1, "-hard")[0] - '0');
			}
		}
	}

	if (g_StageNum == STAGE_CITRAINING && IS4MB()) {
		g_StageNum = STAGE_4MBMENU;
	}
  rngSetSeed(detBootSeed(osGetCount()));
  rngCosmeticSetSeed(osGetCount()); // netplay: cosmetic stream, unsynced, may diverge

	// Outer loop - this is infinite because ending is never changed
	while (!ending) {
		g_MainNumGfxTasks = 0;
		g_MainGameLogicEnabled = true;
		g_MainIsEndscreen = false;

		if (var8005d9b0 && var8005d9c4 == 0) {
			index = -1;

			if (IS4MB()) {
				if (g_StageNum < STAGE_TITLE && getNumPlayers() >= 2) {
          index = 0;
          while (g_StageAllocations4Mb[index].stagenum) {
            if (g_StageAllocations4Mb[index].stagenum == g_StageNum + 400) {
              break;
            }
						index++;
					}

					if (g_StageAllocations4Mb[index].stagenum == 0) {
						index = -1;
					}
				}

        if (index)
          ;

				if (index < 0) {
					index = 0;
					while (g_StageAllocations4Mb[index].stagenum) {
						if (g_StageNum == g_StageAllocations4Mb[index].stagenum) {
							break;
						}

						index++;
					}
				}

				argSetString(g_StageAllocations4Mb[index].string);
			} else {
				// 8MB
				if (g_StageNum < STAGE_TITLE && getNumPlayers() >= 2) {
          index = 0;
          while (g_StageAllocations8Mb[index].stagenum) {
            if (g_StageNum + 400 == g_StageAllocations8Mb[index].stagenum) {
              break;
            }
						index++;
					}

					if (g_StageAllocations8Mb[index].stagenum == 0) {
						index = -1;
					}
				}

				if (index < 0) {
					index = 0;

					while (g_StageAllocations8Mb[index].stagenum) {
						if (g_StageNum == g_StageAllocations8Mb[index].stagenum) {
							break;
						}

						index++;
					}
				}

        // A modconfig's `allocation` for this stage wins over the table. The
        // table has rows for STAGE_EXTRA1..26 only; a level row past that used
        // to run on the terminator's string (-ma300), and the key was refused
        // for it. Now the key stores here, and a level row with no entry and
        // no key gets the MP string every authored MP row carries.
        if (stageGetModAllocation(g_StageNum)) {
          sysLogPrintf(LOG_NOTE, "stage 0x%02x allocation from its modconfig: %s", g_StageNum, stageGetModAllocation(g_StageNum));
          argSetString((char *)stageGetModAllocation(g_StageNum));
        } else if (g_StageAllocations8Mb[index].stagenum == 0 && g_StageNum < STAGE_TITLE) {
          argSetString(STAGE_ALLOCATION_MP_DEFAULT);
        } else {
				argSetString(g_StageAllocations8Mb[index].string);
        }
			}
		}

		var8005d9c4 = 0;

		mempResetPool(MEMPOOL_7);
		mempResetPool(MEMPOOL_STAGE);
		filesStop(4);

    // g_Rooms lived in the pool that just went, and the stage about to load
    // may build no rooms at all - a menu stage builds none. The pointer is
    // left where it is, because the game reads it in plenty of places that
    // never ran outside a level, but the length is now zero and says so to
    // anything that asks before bgBuildTables() runs.
    //
    // Dab's fix puts this in src/lib/main.c's mainLoop; that file is not in
    // this build's SRC_LIB and is never compiled, so the port's own copy of
    // the stage-change path is where it goes.
    g_NumRoomsAllocated = 0;

		if (argFindByPrefix(1, "-ma")) {
			g_MainMemaHeapSize = strtol(argFindByPrefix(1, "-ma"), NULL, 0) * 1024;
		}

    memaReset(mainMemaHeap(g_MainMemaHeapSize), g_MainMemaHeapSize);
		langReset(g_StageNum);
		playermgrReset();

		if (g_StageNum >= STAGE_TITLE) {
			numplayers = 0;
		} else {
				numplayers = getNumPlayers();
		}

		if (numplayers < 2) {
      playermgrDisableTeamPlayers(false);
		}

    // fojo: the roles decide, not the flag alone. The Team Missions accept
    // sets the roles, the player numbers and the player count; if isteam is
    // lost between there and here, AllocatePlayers(n) seats the players and
    // wires no coop/anti pointers while currentcoopplayernum still says there
    // is one, and the first AI command that reads g_Vars.coop faults.
    if (!g_MissionConfig.isteam && !g_MissionConfig.iscoop && !g_MissionConfig.isanti
        && !g_Vars.perfectbuddynum && numplayers >= 2 && playermgrHasTeamRoles()) {
      sysLogPrintf(LOG_WARNING, "stage 0x%02x: team roles set but isteam was cleared before load - restoring it", g_StageNum);
      BRIEFDIAG("isteam restored from playerroles at stage load 0x%02x", g_StageNum);
      g_MissionConfig.isteam = true;
		}

    if (g_MissionConfig.isteam) {
      numplayers = playermgrAllocatePlayers(-1);
    } else {
      playermgrAllocatePlayers(numplayers);
			}

    BRIEFDIAG("stage load 0x%02x numplayers=%d isteam=%d perfectbuddy=%d lvmpbotlevel=%d mplayerisrunning=%d",
              g_StageNum, numplayers, g_MissionConfig.isteam, g_Vars.perfectbuddynum, g_Vars.lvmpbotlevel, g_Vars.mplayerisrunning);

    if (g_MissionConfig.isteam || g_Vars.perfectbuddynum) {
      BRIEFDIAG("mpReset via isteam/perfectbuddy");
			mpReset();
    } else if (g_Vars.mplayerisrunning == false &&
               (numplayers >= 2 || g_Vars.lvmpbotlevel)) {
			g_MpSetup.chrslots = 1;

			if (numplayers >= 2) {
				g_MpSetup.chrslots |= 1 << 1;
			}

			if (numplayers >= 3) {
				g_MpSetup.chrslots |= 1 << 2;
			}

			if (numplayers >= 4) {
				g_MpSetup.chrslots |= 1 << 3;
			}

			g_MpSetup.stagenum = g_StageNum;
      BRIEFDIAG("mpReset via numplayers/lvmpbotlevel");
			mpReset();
		}

		gfxReset();
		joyReset();
		dhudReset();
		zbufReset(g_StageNum);
    langReset(g_StageNum);
		lvReset(g_StageNum);
		viReset(g_StageNum);
		frametimeCalculate();
		profileReset();

		while (g_MainChangeToStageNum < 0) {
			const s32 cycles = osGetCount() - g_Vars.thisframestartt;
      if (!g_Vars.mininc60 || (cycles >= g_Vars.mininc60 * CYCLES_PER_FRAME -
                                             CYCLES_PER_FRAME / 2)) {
				schedStartFrame(&g_Sched);
				mainTick();
				schedEndFrame(&g_Sched);
        // zone profiler: the frame is netStartFrame .. netEndFrame inclusive;
        // commit its table and write the frame mark
        profFrameEnd((u32)g_Vars.lvframenum);
			}

      // The frame is presented and audio is queued; the loop is about to idle.
      // If anything is waiting to be written, this is where it goes.
      saveQueueTick();

      // A close or a signal asked to quit; this is the end of a frame, so
      // nothing is half-written. exit() runs main.c's cleanup, which flushes.
      if (sysQuitRequested() != SYS_QUIT_NONE) {
        nameTracef("quit honoured at end of frame, reason=%d", sysQuitRequested());
        sysLogPrintf(LOG_NOTE, "quit: %s, leaving at the end of the frame",
                     sysQuitRequested() == SYS_QUIT_SIGNAL ? "signal" : "window closed");
        exit(0);
      }

			if (g_TickExtraSleep) {
				sysSleep(EXTRA_SLEEP_TIME);
			}
		}

    // saveQueueTick stops running for the duration of the teardown and load,
    // which is far longer than the deadline, so commit before leaving.
    saveQueueFlush();

		lvStop();
		mempDisablePool(MEMPOOL_STAGE);
		mempDisablePool(MEMPOOL_7);
		filesStop(4);
		viBlack(true);
		pak0f116994();

    if (g_MainChangeToStageNum == STAGE_TITLE) {
      // Switch to boot mod (mod_fojo)
      s32 bootMod = 0;
      for (s32 i = 0; i < g_NumModDirs; ++i) {
        if (strstr(modDirs[i], "mod_fojo")) {
          bootMod = i;
          break;
        }
      }
      modSwitch(bootMod, -1);
    } else {
      sysLogPrintf(LOG_NOTE, "mainLoop: switching to stage 0x%02x",
                   g_MainChangeToStageNum);
      // Switch to the mod that owns this stage
      modSwitch(-1, g_MainChangeToStageNum);
    }

		g_StageNum = g_MainChangeToStageNum;
    sysLogPrintf(LOG_NOTE,
                 "mainLoop: clearing g_MainChangeToStageNum (was 0x%02x)",
                 g_MainChangeToStageNum);
		g_MainChangeToStageNum = -1;
	}
}

#ifndef PLATFORM_N64
/**
 * The blind dedicated server's stand-in for lvRender (--dedicated,
 * g_NetDedicatedMode == 1).
 *
 * lvRender is not only drawing. Its per-player loop owns gameplay: the prop
 * tick (which is where chrs, objs and the AI behind them advance), the attack
 * dispatch, pickups, interact and reload, and through playerRenderHud the
 * objective check and a dead player's way back. A server that does not draw
 * still owes all of that, so it runs here, once per seat, with no display
 * list kept.
 *
 * The shape and most of the reasoning are Kai's (murkantor/Perfect-Dark-Kai,
 * port/src/pdmain.c, and docs/PORT_HEADLESS_BLIND_SERVER.md there, which is
 * the map of what a sighted host provides). What is fojo's:
 *
 * - the host has a pawn. Kai's dedicated host is a pawnless spectator and
 *   every seat is remote; fojo's host keeps seat 0 as a ghost (netGhostTick),
 *   so this loop ticks a local seat too. The ghost is invincible, so only a
 *   remote seat needs its death advanced here.
 * - the host runs a mission, not only a combat simulator match: the
 *   objective check comes along (objectivesCheckAll), and respawn goes
 *   through playerTickRespawnRules, which is the team mission lives rules
 *   and the buddy's health to borrow, not Kai's copy of vanilla co-op.
 * - lookingatprop is worked out for every co-op and counter-op seat, as
 *   lvRender does, because mission scripts ask what a player is looking at.
 *
 * Left out on purpose, all draw-tier: envTick, the sky, bgTick's room
 * graphics load/unload, lightsTick, autoaim, glares, the drug blur's decay,
 * the first-frames lock screen, artifactsTick, the eyespy camera button.
 */
static Gfx *mainTickBlind(Gfx *gdl)
{
	const s32 playercount = PLAYERCOUNT();
	s32 j;

	// the engine's own escape hatch for "nothing is on screen": every active
	// prop counts as foreground in propsTickPlayer, so chrs and objs tick
	// without ROOMFLAG_ONSCREEN ever having been set by a draw
	g_Vars.alwaystick = 1;

	for (j = 0; j < playercount; j++) {
		struct player *pl;
		bool cam_primed = false;

		setCurrentPlayerNum(playermgrGetPlayerAtOrder(j));
		pl = g_Vars.currentplayer;

		// a remote pawn can be torn down between tick and here (round
		// transition, a wire free); lvRender skips the slot the same way
		if (!pl || !pl->prop || !pl->prop->chr) {
			continue;
		}

		// an open modal menu stops the per-player gameplay on a drawing
		// host as well
		if (g_IsModalMenuMode) {
			continue;
		}

		// the gun-load kick. bgunLoadAll's only caller is lvRender; without
		// it loadall stays set, the master load never claims the gun memory
		// and no fire state machine runs for the seat (kai's "client shoots
		// nothing" root).
		if (pl->gunctrl.loadall
				&& pl->cameramode != CAMERAMODE_THIRDPERSON
				&& pl->cameramode != CAMERAMODE_EYESPY) {
			pl->gunctrl.loadall = bgunLoadAll();
		}

		// this seat's camera, for real: playerTick (tick path) keeps
		// cam_pos / cam_look / cam_up / cam_room per pawn, so the same four
		// calls lvRender makes build true matrices, and bgTickPortalsBlind floods
		// room visibility from them. vi0000b1d0 must come before
		// playerAllocateMatrices. Its display list lands in the master list,
		// which is never submitted.
		if (pl->cam_room >= 1 && pl->cam_room < g_Vars.roomcount) {
			viSetViewPosition(pl->viewleft, pl->viewtop);
			viSetFovAspectAndSize(pl->fovy, pl->aspect, pl->viewwidth, pl->viewheight);
			mtx00016748(g_Vars.currentplayerstats->scale_bg2gfx);
			gdl = vi0000b1d0(gdl);
			playerAllocateMatrices(&pl->cam_pos, &pl->cam_look, &pl->cam_up);
			g_CamRoom = pl->cam_room;
			bgTickPortalsBlind();
			cam_primed = true;
		}

		PROF_BEGIN(PROF_Z_PROPSTICK);
		propsTickPlayer(j == playercount - 1);
		PROF_END();
		scenarioTickChr(NULL);
		propsSort();

		// the gun-load ticker and the per-hand housekeeping (muzzle position)
		// live in bgunTickGameplay2, whose only caller is playerRenderHud. It
		// transforms through this seat's projection, hence the prime.
		if (cam_primed
				&& pl->cameramode != CAMERAMODE_THIRDPERSON
				&& pl->cameramode != CAMERAMODE_EYESPY) {
			bgunTickGameplay2();
		}

		if (cam_primed) {
			s32 pj;

			// every pawn's body matrices in this seat's camera space. chrTick
			// builds them for chrs inside propsTickPlayer, but a PLAYER prop
			// gets its from chrRender, which never runs here; hit traces and
			// the lag-comp rewind against a player would read an unbuilt
			// pointer.
			for (pj = 0; pj < playercount; pj++) {
				struct player *pp = g_Vars.players[pj];
				struct model *bodymodel;
				struct modelrenderdata mrd = {0, 1, 3};

				if (!pp || !pp->haschrbody || !pp->prop || !pp->prop->chr) {
					continue;
				}

				bodymodel = pp->prop->chr->model;

				if (!bodymodel || !bodymodel->definition) {
					continue;
				}

				mrd.unk10 = gfxAllocate(bodymodel->definition->nummatrices * sizeof(Mtxf));

				if (!mrd.unk10) {
					continue;
				}

				mrd.unk00 = camGetWorldToScreenMtxf();
				modelSetMatricesWithAnim(&mrd, bodymodel);
			}

			// the attack dispatcher: thrown and fired projectiles are host
			// spawns, so without this a client's grenade exists only for the
			// client. The shot trace projects through this seat's matrices.
			PROF_BEGIN(PROF_Z_HANDSATTACK);
			handsTickAttack();
			PROF_END();

			// what this seat is looking at, as lvRender works it out
			if (playercount == 1
					|| g_Vars.currentcoopplayernum >= 0
					|| g_Vars.currentantiplayernum >= 0
					|| (weaponHasFlag(bgunGetWeaponNum(HAND_RIGHT), WEAPONFLAG_AIMTRACK) && bmoveIsInSightAimMode())) {
				pl->lookingatprop.prop = propFindAimingAt(HAND_RIGHT, false, FINDPROPCONTEXT_QUERY);

				if (pl->lookingatprop.prop) {
					struct prop *lp = pl->lookingatprop.prop;

					if (lp->type == PROPTYPE_CHR || lp->type == PROPTYPE_PLAYER) {
						if (lp->chr && (lp->chr->hidden & CHRHFLAG_CLOAKED) && !USINGDEVICE(DEVICE_IRSCANNER)) {
							pl->lookingatprop.prop = NULL;
						}
					} else if (lp->type == PROPTYPE_OBJ || lp->type == PROPTYPE_WEAPON || lp->type == PROPTYPE_DOOR) {
						struct defaultobj *obj = lp->obj;

						if ((obj->flags3 & OBJFLAG3_REACTTOSIGHT) == 0) {
							if (g_Vars.stagenum != STAGE_CITRAINING
									|| (obj->modelnum != MODEL_TARGET
										&& obj->modelnum != MODEL_CIHUB
										&& obj->modelnum != MODEL_COMHUB)) {
								pl->lookingatprop.prop = NULL;
							}
						}
					} else {
						pl->lookingatprop.prop = NULL;
					}
				}
			} else {
				pl->lookingatprop.prop = NULL;
			}

			// the lock-on slots a targeted rocket reads at fire time
			if (weaponHasFlag(bgunGetWeaponNum(HAND_RIGHT), WEAPONFLAG_AIMTRACK)) {
				s32 tj;

				if (lvUpdateTrackedProp(&pl->lookingatprop, -1) == 0) {
					pl->lookingatprop.prop = NULL;
				}

				for (tj = 0; tj < ARRAYCOUNT(pl->trackedprops); tj++) {
					if (!lvUpdateTrackedProp(&pl->trackedprops[tj], tj)) {
						pl->trackedprops[tj].x1 = -1;
						pl->trackedprops[tj].x2 = -2;
					}
				}
			}
		}

		// doors, lifts, pickup by activate, and reload
		PROF_BEGIN(PROF_Z_INTERACT);
		if (pl->bondactivateorreload & JO_ACTION_ACTIVATE) {
			if (!currentPlayerInteract(false)) {
				if (!PLAYER_EXTCFG().extcontrols || PLAYER_EXTCFG().usereloads) {
					pl->bondactivateorreload &= ~JO_ACTION_RELOAD;
				}
			}
		}

		if (pl->bondactivateorreload & JO_ACTION_RELOAD) {
			if (pl->hands[HAND_RIGHT].state != HANDSTATE_RELOAD) {
				bgunReloadIfPossible(HAND_RIGHT);
			}
			if (pl->hands[HAND_LEFT].state != HANDSTATE_RELOAD) {
				bgunReloadIfPossible(HAND_LEFT);
			}
			pl->bondactivateorreload &= ~JO_ACTION_RELOAD;
		}

		propsTestForPickup();
		PROF_END();

		// from playerRenderHud: a mission's objectives are checked per seat
		if (g_Vars.normmplayerisrunning == false) {
			objectivesCheckAll();
		}

		// from playerRenderHud: the death machine. There is no death
		// animation or fade to wait out here, so a remote seat's terminal
		// state is set at once; lvTickPlayer counts a dead player whose
		// flags have not advanced as still dying and never ends the stage.
		// Then the same respawn rules a drawing host runs.
		if (pl->isdead) {
			pl->coopcanrestart = false;

			if (pl->isremote) {
				if (pl->isdead == 1) {
					pl->isdead = 2;
				}
				pl->deathanimfinished = true;
				pl->redbloodfinished = true;
				if (pl->colourfadetimemax60 >= 0) {
					pl->colourfadetimemax60 = -1;
				}
				playerTickRespawnRules();
			}
		}

		if (pl->dostartnewlife) {
			playerStartNewLife();
		}
	}

	return gdl;
}
#endif

void mainTick(void) {
	Gfx *gdl = NULL;
	Gfx *gdlstart = NULL;
	OSScMsg msg = {OS_SC_DONE_MSG};
	s32 i;

  g_WatchdogFrame++;

  // --add-player / --add-reality: makes its files once the paks are up, then exits
  saveAddTick();

  {
    // netplay diag: a frame that took seconds says what the sim was fed.
    static u64 s_lastus = 0;
    const u64 nowus = sysGetMicroseconds();
    if (s_lastus && nowus - s_lastus > 2000000ull) {
      sysLogPrintf(LOG_WARNING, "mainTick: previous frame took %.1f s (stage 0x%02x lvupdate240 %d diffframe240 %d players %d chrs %d)",
          (nowus - s_lastus) / 1e6, g_StageNum, g_Vars.lvupdate240, g_Vars.diffframe240, PLAYERCOUNT(), g_NumChrs);
    }
    s_lastus = nowus;
  }

	if (g_MainChangeToStageNum < 0) {
    if (inputKeyJustPressed(VK_F2) && inputGetKeyModState() & KM_SHIFT) {
      bool enabled = videoGetExternalTextures();
      videoSetExternalTextures(!enabled);
    }

		frametimeCalculate();
	profile00009a98();
		profileReset();
		profileSetMarker(PROFILE_MAINTICK_START);
		joyDebugJoy();
		schedSetCrashEnable2(false);

		if (g_MainGameLogicEnabled) {
			gdl = gdlstart = gfxGetMasterDisplayList();

      gDPSetTile(gdl++, G_IM_FMT_RGBA, G_IM_SIZ_16b, 0, 0x0000, G_TX_LOADTILE,
                 0, G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMASK, G_TX_NOLOD,
                 G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMASK, G_TX_NOLOD);
      gDPSetTile(gdl++, G_IM_FMT_RGBA, G_IM_SIZ_4b, 0, 0x0100, 6, 0,
                 G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMASK, G_TX_NOLOD,
                 G_TX_NOMIRROR | G_TX_WRAP, G_TX_NOMASK, G_TX_NOLOD);

      // Determinism harness: capture (record) or overwrite (replay) this
      // frame's joy ring, after joyDebugJoy consumed it and before anything
      // reads it. No-op unless --detrec / --detplay.
      detFrameBegin();

      PROF_BEGIN(PROF_Z_FRAME_TICK);
			lvTick();
			playermgrShuffle();
      PROF_END();

			if (g_StageNum < STAGE_TITLE) {
        // Lua possession (controllable cube, pd.possess_spawn) freecam input —
        // once per frame; no-op unless possession is active. (Kai be46717.)
        luaPossessReadInput();

				for (i = 0; i < PLAYERCOUNT(); i++) {
					setCurrentPlayerNum(playermgrGetPlayerAtOrder(i));

					if (g_StageNum != STAGE_TEST_OLD || !titleIsKeepingMode()) {
            viSetViewPosition(g_Vars.currentplayer->viewleft,
                              g_Vars.currentplayer->viewtop);
            viSetFovAspectAndSize(g_Vars.currentplayer->fovy,
                                  g_Vars.currentplayer->aspect,
                                  g_Vars.currentplayer->viewwidth,
                                  g_Vars.currentplayer->viewheight);
					}

          PROF_BEGIN(PROF_Z_TICKPLAYER);
					lvTickPlayer();

          // Possession: after the body ticks, override this player's camera to
          // follow the controllable cube's fly pose. No-op unless possession is
          // active.
          luaPossessApplyCamera();
          PROF_END();
				}
			}

      // Determinism harness: the sim for this frame is done; write the
      // {inputs, hash} record, or compare against the recording.
      detEndTick();

      PROF_BEGIN(PROF_Z_LVRENDER);
			if (g_NetDedicatedMode == 1) {
				// the blind server: lvRender's gameplay without lvRender. Only
				// a normal stage has any; the title and credits are all draw.
				if (g_StageNum < STAGE_TITLE) {
					gdl = mainTickBlind(gdl);
				}
			} else {
				gdl = lvRender(gdl);
			}
      PROF_END();

			if (g_NetDedicatedMode != 1) {
				if (debugGetProfileMode() >= 2) {
					gdl = profileRender(gdl);
				}

				gdl = luaHudRender(gdl); // Lua overlays; returns at once when Lua is off
			}

			gDPFullSync(gdl++);
			gSPEndDisplayList(gdl++);
		}

		if (g_MainGameLogicEnabled) {
      PROF_BEGIN(PROF_Z_GFXSWAP);
			// resets the per-frame gfx pool, which tick-path code allocates
			// from (matrices): it runs on the blind server too
			gfxSwapBuffers();
      PROF_END();
			if (g_NetDedicatedMode != 1) {
				viUpdateMode();
			}
		}

		if (g_NetDedicatedMode != 1) {
			rdpCreateTask(gdlstart, gdl, 0, (uintptr_t) &msg);
		}
		memaPrint();
		profileSetMarker(PROFILE_MAINTICK_END);
	}

	if (g_NetDedicatedMode == 1) {
		// nothing swaps, so nothing paces: hold the loop to the 60 Hz the
		// net tick advances at
		headlessPace(60);
	}
}

void mainEndStage(void) {
	sndStopNosedive();

  // netplay: stop any spectate before the stage tears down (no-op otherwise)
  netSpectateStop();

	if (!g_MainIsEndscreen) {
		pak0f11c6d0();
		joyDisableTemporarily();

    if (g_MissionConfig.isteam) {
			s32 prevplayernum = g_Vars.currentplayernum;
			s32 i;

			for (i = 0; i < PLAYERCOUNT(); i++) {
				setCurrentPlayerNum(i);

        teamCalculateAwards();
        // netplay: awards are tallied for every seat (the host owns the
        // stats), but only a LOCAL seat gets an endscreen pushed here - a
        // remote pawn's menu is never drawn on this machine.
        if (g_NetMode && g_Vars.currentplayer->isremote) {
          continue;
			}
        printf("mainEndStage: before endscreenPushTeam (player %d)\n", i);
        endscreenPushTeam();
			}

			setCurrentPlayerNum(prevplayernum);
			// netplay: a client's pawn sat at its wire seat, away from its file
			netNoteLocalStats();
			musicStartMenu();
		} else if (g_Vars.normmplayerisrunning) {
			mpEndMatch();
			netNoteLocalStats();
		} else {
			endscreenPrepare();
			musicStartMenu();
		}

    // netplay: the host tells every client the stage is over (SVC_STAGE_END)
    netServerStageEnd();
	}

	g_MainIsEndscreen = true;
}

/**
 * Change to the given stage at the end of the current frame.
 */
void mainChangeToStage(s32 stagenum) {
	pak0f11c6d0();

  // If returning to title screen, ensure we reload the boot mod (mod_fojo)
  if (stagenum == STAGE_TITLE) {
    // Find mod_fojo index
    s32 fojoIndex = -1;
    for (s32 i = 0; i < g_NumModDirs; ++i) {
      if (strstr(modDirs[i], "mod_fojo")) {
        fojoIndex = i;
        break;
      }
    }

    if (fojoIndex >= 0) {
      // Switch to mod_fojo, no specific level (will go to title)
      modSwitch(fojoIndex, -1);
    }
  }

	g_MainChangeToStageNum = stagenum;
}

s32 mainGetStageNum(void) { return g_StageNum; }

void func0000e990(void) {
  objectivesCheckAll();
  objectivesDisableChecking();

  // netplay: the mission end is HOST-authoritative. A client that genuinely
  // completed only tells the host (CLC_STAGE_COMPLETE) and waits for
  // SVC_STAGE_END; the host's outro plays for everyone via SVC_CUTSCENE and
  // its mainEndStage ends the stage for all. A client reaching here with
  // objectives incomplete is aborting or dying out: leave the session and end
  // its own stage as plain solo.
  if (g_NetMode == NETMODE_CLIENT && NET_COOP_GAME()) {
    if (objectiveIsAllComplete()) {
      netClientStageComplete();
      return;
    }
    netDisconnect();
}

	mainEndStage();
}

#ifndef _IN_FOJOS_H
#define _IN_FOJOS_H

/**
 * How a window, a bar command or an after-render job gets into the debugger.
 *
 * The shell owns the window manager, the bar and the frame. It does not know
 * what a texture panel or a netplay window is: whoever owns one registers it
 * here, before the first frame, and the shell lists, places, searches and
 * draws whatever it was given, in the order it was given it.
 *
 * C++ only for now. Every panel is a .cpp, and `bool` is not the same size on
 * the two sides of this tree (the game's is an s32).
 */

#include <PR/ultratypes.h>

struct coord;
struct chrdata;

// one bit per window in the settings change mask
#define FOJOS_MAX_WINDOWS      32
#define FOJOS_MAX_COMMANDS     128
#define FOJOS_MAX_AFTER_RENDER 16

struct fojosWindow {
	s32 order;              // menu and draw position, lowest first; ties keep registration order
	const char *key;        // ini key under [Windows]; also how other code names the window
	const char *title;      // ImGui window name
	bool *open;             // the owner's flag; the shell reads and writes it
	void (*draw)(void);
	f32 defaultW;
	f32 defaultH;
	f32 xAnchor;
	f32 yAnchor;
	bool (*gate)(void);     // NULL when the window is always available
	bool dev;               // hidden unless developer mode is on
};

// what a bar command wants after it is picked: nothing, a place, or a
// catalog entry and then a place
enum {
	FOJOS_ARG_NONE,
	FOJOS_ARG_ANCHOR,
	FOJOS_ARG_PICK,
};

struct fojosCommand {
	s32 order;              // position in the bar's list, lowest first
	const char *name;
	void (*run)(void);
	s32 argKind;
	void (*runArg)(const struct coord *where, bool eye, const char *label);
	s32 pickKind;           // FOJOS_ARG_PICK only: which catalog
};

// Both copy the row and keep its strings by pointer, so pass literals or
// statics. Rows sort by `order`, so who registers first does not matter; two
// draw orders are load-bearing and are kept by the numbers (see the window
// table in imgui_overlay.cpp). Register before the first frame: row indices
// are handed out to the bar after that. Return 0, or -1 when the table is
// full or the row is incomplete.
s32 fojosRegisterWindow(const struct fojosWindow *window);
s32 fojosRegisterCommand(const struct fojosCommand *command);

// Run once a frame after the overlay has rendered, in registration order: for
// work a panel asked for that must not happen half way through a frame.
void fojosRegisterAfterRender(void (*run)(void));

// Run once a frame just before the overlay renders, whether or not the
// panels are up: for readouts drawn over the game on ImGui's foreground list.
void fojosRegisterOverlayDraw(void (*draw)(void));

// ---- hooks -----------------------------------------------------------------
// The shell's own panels, lists and events have places where a layer above
// can add to them. Same rule as the tables: register before the first frame.

// Rows inside one of the shell's panels, at a named place. The places:
//   "Runtime/stage"    under the stage number
//   "Runtime/view"     under the window size
//   "Runtime/editor"   above Time
//   "Stage/geometry"   above the render bg toggle
void fojosRegisterSection(const char *slot, void (*draw)(void));

// Lines of fojo-imgui.ini that belong to a panel the shell does not own.
// readLine sees every line of the section and takes the ones it knows.
struct ImGuiTextBuffer;
void fojosRegisterSettings(void (*readLine)(const char *line), void (*writeAll)(struct ImGuiTextBuffer *out));

// Run when the debugger shuts down, before ImGui goes away.
void fojosRegisterShutdown(void (*run)(void));

// An entry in the right-click menu of a chr in the Entities lists.
void fojosRegisterChrAction(const char *label, void (*run)(struct chrdata *chr));

// Told when the shell focuses a chr (a click in the world, Show in Characters).
void fojosRegisterChrFocus(void (*focused)(struct chrdata *chr));

// A file dropped on the game window. Return true to take it; the debugger
// then shows itself. First taker wins.
void fojosRegisterDropHandler(bool (*take)(const char *path));

// Open a registered window by its key. bringHere also moves it to the floor
// on screen. False when nobody registered that key.
bool fojosOpenWindow(const char *key, bool bringHere);

// Names and state the shell has no way to know. One provider each; unset, the
// shell says "unknown" / "unregistered" / no.
void fojosSetHeadBodyNamer(const char *(*name)(s32 headbodyindex));
void fojosSetFileNamer(const char *(*name)(s32 fileid));
void fojosSetFreeCamQuery(bool (*isOn)(void));

// ---- things by reference ---------------------------------------------------
// What a bar hit or a register points at when it is not a prop. The shell
// reads one kind itself: a pad of the running stage. Every other kind
// belongs to whoever emitted it, and the shell only carries it back to them.
struct fojosRef {
	u8 drive;   // FOJOS_REF_PAD, or the emitter's own number
	s8 owner;
	s32 id;     // pad: the stagenum
	s32 sub;    // pad: the pad number
	s32 via;
};

#define FOJOS_REF_PAD 10

// The shell reads pads straight from the loaded pad file and calls them by
// number. Whoever knows better names says so here: `name` is what lists and
// the bar show, `symbol` what a setup line wants. NULL from either means
// "no opinion".
void fojosSetPadNamer(const char *(*name)(s32 stagenum, s32 padnum), const char *(*symbol)(s32 stagenum, s32 padnum));

// ---- the bar ----------------------------------------------------------------
// A corpus the bar searches when the query starts with its sigil. search is
// handed the query without the sigil and calls fojosBarEmit for each hit;
// activate gets the ref and label of the hit that was entered.
struct fojosBarCorpus {
	char sigil;
	void (*search)(const char *query, s32 corpus);
	void (*activate)(const struct fojosRef *ref, const char *label);
};

// Returns the corpus number search will be called with, or -1.
s32 fojosRegisterBarCorpus(const struct fojosBarCorpus *corpus);
void fojosBarEmit(s32 corpus, s32 score, const char *label, const char *detail, const struct fojosRef *ref);
// the bar's own matcher: every query character in order, not adjacently
bool fojosBarFuzzy(const char *candidate, const char *query, s32 *score);

// The lists a FOJOS_ARG_PICK command chooses from, by its pickKind. One
// provider. detail fills the dim text beside a row; hereDetail, if set, is
// the dim text beside "crosshair" in the place stage.
struct fojosPickCatalog {
	s32 (*count)(s32 kind);
	const char *(*name)(s32 kind, s32 index);
	void (*detail)(s32 kind, s32 index, char *out, u32 len);
	const char *(*hereDetail)(void);
};
void fojosSetPickCatalog(const struct fojosPickCatalog *catalog);

#endif

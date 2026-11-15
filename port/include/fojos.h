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

#endif

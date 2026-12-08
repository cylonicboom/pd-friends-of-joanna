#ifndef _IN_FOJOS_THEME_H
#define _IN_FOJOS_THEME_H

// Status colours for text, taken from the game's own dialog palettes so they
// sit with the native theme: the red dialog's item colour for trouble, the
// green dialog's for good news, the yellow both of those title their bars in
// for a caution, and the blue dialog's disabled item for something to read
// past. Read live from g_MenuColours, like the theme itself.
//
// Markers drawn over the world, the profiler's bars and the skin match layers
// keep their own colours: they are read against the game, not against a panel.

#include "imgui.h"

ImVec4 imguiOverlayColourWarn(void);
ImVec4 imguiOverlayColourBad(void);
ImVec4 imguiOverlayColourGood(void);
ImVec4 imguiOverlayColourDim(void);

// A line of text for a place that may be too narrow for it. Where it fits it
// is plain text. Where it does not it slides, the way a long line in one of
// the game's own menus does: it holds, runs to its end, holds, and starts
// over.
void imguiOverlayTextMarquee(const char *text);

#endif

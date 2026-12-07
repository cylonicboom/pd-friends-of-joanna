#ifndef _IN_FOJOS_MONO_H
#define _IN_FOJOS_MONO_H

// Text in the native theme's monospaced face, for anything that is nothing but
// numbers: ids, hex, sizes, timings. The UI face has digits and a-f of several
// widths, so a column of them has no right edge; this one does.
//
// These are ImGui::Text, TextDisabled and TextColored with the face swapped,
// sized so its digits stand as tall as the UI face's and dropped so the two
// sit on one baseline. With the mono face missing they are the plain calls.

#include "imgui.h"

void imguiOverlayTextMono(const char *fmt, ...) IM_FMTARGS(1);
void imguiOverlayTextMonoDisabled(const char *fmt, ...) IM_FMTARGS(1);
void imguiOverlayTextMonoColored(const ImVec4 &col, const char *fmt, ...) IM_FMTARGS(2);

#endif

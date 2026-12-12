#ifndef FOJO_IMGUI_OVERLAY_H
#define FOJO_IMGUI_OVERLAY_H

#include <stdbool.h>

union SDL_Event;

#ifdef __cplusplus
extern "C" {
#endif

void imguiOverlayInit(void *window);
void imguiOverlayShutdown(void);
void imguiOverlayProcessEvent(const union SDL_Event *event);
void imguiOverlayStartFrame(void);
void imguiOverlayRender(void);
bool imguiOverlayCapturesKeyboard(void);
bool imguiOverlayCapturesMouse(void);
// true while pad `idx` belongs to the overlay and not to the game: it opened
// the overlay and the overlay is still up, or it just closed it and has not
// let go of every button yet
bool imguiOverlayCapturesPad(s32 idx);
// the pads in controller slots a and b traded places (inputSwapSlots)
void imguiOverlayPadSlotsSwapped(s32 a, s32 b);

#ifdef __cplusplus
}
#endif

#endif
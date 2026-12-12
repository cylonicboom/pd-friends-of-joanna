#ifndef FOJO_IMGUI_PROFILES_H
#define FOJO_IMGUI_PROFILES_H

// Profile manager (imgui_profiles.cpp): create, rename and delete MP
// profiles on the gamepak, move them between paks, and set their head and
// body, seated or not.
void imguiProfilesDrawPanel(void);

// Pak moves asked for in the panel, run after the overlay has rendered.
// Seating a profile is the Seats window's (fojos_port4p.cpp).
void imguiProfilesRunRequests(void);

// what an MPPROFILE_SEAT_* failure means, for a person
const char *imguiProfilesSeatError(s32 ret);

#endif

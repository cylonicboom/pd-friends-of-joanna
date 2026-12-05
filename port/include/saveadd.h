#ifndef _IN_SAVEADD_H
#define _IN_SAVEADD_H

#include <PR/ultratypes.h>

// --add-player <name> / --add-reality <name>: make the file in the save dir
// and exit. See saveadd.c.
void saveAddInitFromArgs(void);
s32 saveAddActive(void);
void saveAddTick(void);

#endif

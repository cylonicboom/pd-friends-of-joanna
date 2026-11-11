#ifndef _IN_FS_H
#define _IN_FS_H

#include <stdio.h>
#include <PR/ultratypes.h>

#define FS_MAXPATH 1024

s32 fsInit(void);

const char *fsFullPath(const char *relPath);

s32 fsPathIsAbsolute(const char *path);
s32 fsPathIsCwdRelative(const char *path);

void *fsFileLoad(const char *name, u32 *outSize);
s32 fsFileLoadTo(const char *name, void *dst, u32 dstSize);
s32 fsFileSize(const char *name);

FILE *fsFileOpenWrite(const char *name);
FILE *fsFileOpenRead(const char *name);
void fsFileFree(FILE *f);

// write <name>.tmp, then fsFileCommitAtomic flushes it and renames it over
// <name>: the old file survives any failure before the rename
FILE *fsFileOpenWriteAtomic(const char *name);
s32 fsFileCommitAtomic(FILE *f, const char *name);

const char *fsGetModDir(void);
s32 fsCreateDir(const char *path);

#endif

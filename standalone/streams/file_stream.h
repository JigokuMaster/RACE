/* Stand-in for libretro-common's streams/file_stream.h: the four calls flash.c and main.c use,
 * implemented on plain stdio. */
#ifndef RACE_SHIM_FILE_STREAM_H
#define RACE_SHIM_FILE_STREAM_H

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include "retro_inline.h"

typedef struct RFILE RFILE;                 /* really a FILE* */

#define RETRO_VFS_FILE_ACCESS_READ            (1 << 0)
#define RETRO_VFS_FILE_ACCESS_WRITE           (1 << 1)
#define RETRO_VFS_FILE_ACCESS_READ_WRITE      (RETRO_VFS_FILE_ACCESS_READ | RETRO_VFS_FILE_ACCESS_WRITE)
#define RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING (1 << 2)
#define RETRO_VFS_FILE_ACCESS_HINT_NONE       0

static INLINE RFILE *filestream_open(const char *path, unsigned mode, unsigned hints)
{
   const char *m;
   (void)hints;
   if (mode & RETRO_VFS_FILE_ACCESS_WRITE)
      m = (mode & RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING) ? "r+b" : "wb";
   else
      m = "rb";
   return (RFILE *)fopen(path, m);
}

static INLINE int64_t filestream_read(RFILE *f, void *buf, int64_t len)
{
   return (int64_t)fread(buf, 1, (size_t)len, (FILE *)f);
}

static INLINE int64_t filestream_write(RFILE *f, const void *buf, int64_t len)
{
   return (int64_t)fwrite(buf, 1, (size_t)len, (FILE *)f);
}

static INLINE int filestream_close(RFILE *f)
{
   return fclose((FILE *)f);
}

#endif

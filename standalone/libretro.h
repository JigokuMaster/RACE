/* Stand-in for <libretro.h> when the core is built without libretro (make STANDALONE=1).
 * main.c only needs the log callback type from it. */
#ifndef RACE_SHIM_LIBRETRO_H
#define RACE_SHIM_LIBRETRO_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <limits.h>

enum retro_log_level
{
   RETRO_LOG_DEBUG = 0,
   RETRO_LOG_INFO,
   RETRO_LOG_WARN,
   RETRO_LOG_ERROR,
   RETRO_LOG_DUMMY = INT_MAX
};

typedef void (*retro_log_printf_t)(enum retro_log_level level, const char *fmt, ...);

#endif

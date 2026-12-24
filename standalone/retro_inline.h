/* Stand-in for libretro-common's retro_inline.h (INLINE macro only). */
#ifndef RACE_SHIM_RETRO_INLINE_H
#define RACE_SHIM_RETRO_INLINE_H

#include <stdint.h>

#ifndef INLINE
#if defined(__GNUC__) || (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L)
#define INLINE inline
#else
#define INLINE __inline
#endif
#endif

#endif

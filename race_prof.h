#ifndef RACE_PROF_H__
#define RACE_PROF_H__
/* Optional per-frame profiling counters, enabled with -DRACE_PROFILE.
 * gfx = time inside myGraphicsBlitLine (includes the frontend's video callback),
 * snd = time spent synthesizing the frame's audio. */
#ifdef RACE_PROFILE
#include <sys/time.h>
extern unsigned long long race_prof_gfx_us, race_prof_snd_us;
static inline unsigned long long race_now_us(void)
{
   struct timeval tv;
   gettimeofday(&tv, 0);
   return (unsigned long long)tv.tv_sec * 1000000ULL + tv.tv_usec;
}
#define RACE_PROF_START()   unsigned long long race_t0_ = race_now_us()
#define RACE_PROF_ADD(acc)  ((acc) += race_now_us() - race_t0_)
#else
#define RACE_PROF_START()   do {} while (0)
#define RACE_PROF_ADD(acc)  do {} while (0)
#endif
#endif

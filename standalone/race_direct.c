/*
 * race_direct.c - glue between the RACE core and a plain C frontend, without libretro.
 * Derived from libretro/libretro.c and libretro/log.c, with the libretro API removed.
 * Compiled only for STANDALONE builds.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "race_direct.h"

#include "../types.h"
#include "../main.h"
#include "../state.h"
#include "../neopopsound.h"
#include "../neopop_blip.h"
#include "../sound.h"
#include "../flash.h"
#include "../tlcs900h.h"
#include "../race-memory.h"
#include "../graphics.h"
#include "../race_prof.h"

#ifndef _MAX_PATH
#define _MAX_PATH 2048
#endif

/* ------------------------------------------------------------ symbols the core expects */
int race_mute = 0;
#ifdef RACE_PROFILE
unsigned long long race_prof_gfx_us, race_prof_snd_us;
#endif

struct ngp_screen *screen;
int setting_ngp_language;      /* 0x6F87 - language: 0 English, 1 Japanese */
int gfx_hacks = 0;
int tipo_consola = 0;          /* 0x6F91 - OS version */
uint8_t ngpInputState = 0;
char retro_save_directory[2048];   /* flash.c: where the .ngf files go (ends with a slash) */

/* log.c replacement: main.c and the error helpers write through log_cb */
retro_log_printf_t log_cb;

void handle_error(const char *error)
{
   if (error && log_cb)
      log_cb(RETRO_LOG_ERROR, "Error: %s\n", error);
}

void handle_info(const char *info)
{
   if (info && log_cb)
      log_cb(RETRO_LOG_INFO, "Info: %s\n", info);
}

/* ------------------------------------------------------------ state */
#define FB_WIDTH  RACE_SCREEN_W
#define FB_HEIGHT RACE_SCREEN_H

/* The buffers are sized for the highest supported rate, plus a guard: the CPU loop overshoots its per-frame
 * budget a little, so a frame can produce a few more samples than rate/60. */
#define AUDIO_MAX_SAMPLE_RATE     48000
#define AUDIO_FRAME_GUARD         128
#define AUDIO_SAMPLES_PER_FRAME   ((AUDIO_MAX_SAMPLE_RATE / 60) + AUDIO_FRAME_GUARD)
#define CPU_FREQ 6144000

static race_video_cb video_cb;
static race_audio_cb audio_cb;
static int sample_rate = 44100;

void graphics_paint(unsigned char render)
{
   if (video_cb)
      video_cb((int)render ? screen->pixels : NULL, screen->w, screen->h, FB_WIDTH << 1);
}

void race_set_callbacks(race_video_cb video, race_audio_cb audio, retro_log_printf_t log)
{
   video_cb = video;
   audio_cb = audio;
   log_cb   = log;
}

static int rate_ok(int rate)
{
   return rate == 8000 || rate == 11025 || rate == 16000 || rate == 22050 ||
          rate == 32000 || rate == 44100 || rate == 48000;
}

int race_init(const char *save_dir, int rate)
{
   if (!rate_ok(rate))
      rate = 44100;
   sample_rate = rate;

   retro_save_directory[0] = '\0';
   if (save_dir && *save_dir)
      snprintf(retro_save_directory, sizeof(retro_save_directory), "%s%c", save_dir, path_default_slash_c());
   if (log_cb)
      log_cb(RETRO_LOG_INFO, "[RACE]: Save directory: %s.\n", retro_save_directory);

   /* the former core options, at their defaults */
   setting_ngp_language = 0;               /* English */
   graphicsSetDarkFilterLevel(0);
   rtc_deterministic    = 1;
   neopop_audio_accurate = 0;              /* fast per-sample audio path */
   return 1;
}

void (*race_trace_cb)(const char *where);
#define TRACE(w) do { if (race_trace_cb) race_trace_cb(w); } while (0)

static int load_common(const char *rom_path, const unsigned char *data, int size)
{
   if (!rom_path)
      return 0;

   if (screen)
   {
      free(screen->pixels);
      free(screen);
      screen = NULL;
   }
   screen = (struct ngp_screen *)calloc(1, sizeof(*screen));
   if (!screen)
      return 0;
   screen->w      = FB_WIDTH;
   screen->h      = FB_HEIGHT;
   screen->pixels = calloc(1, FB_WIDTH * FB_HEIGHT * 2);
   if (!screen->pixels)
   {
      free(screen);
      screen = NULL;
      return 0;
   }

   TRACE("load: buffers");
   mainemuinit();
   TRACE("load: emuinit");
   if (!handleInputFile(rom_path, data, size))
   {
      handle_error("ERROR handleInputFile");
      free(screen->pixels);
      free(screen);
      screen = NULL;
      return 0;
   }
   TRACE("load: rom read");
   system_sound_chipreset(sample_rate);
   TRACE("load: sound");
   return 1;
}

int race_load(const char *rom_path)
{
   return load_common(rom_path, NULL, 0);
}

/* ROM already in memory (e.g. from a zip); name is only used to build the .ngf save name. Data is copied. */
int race_load_mem(const char *name, const unsigned char *data, int size)
{
   if (!data || size <= 0)
      return 0;
   return load_common(name, data, size);
}

/* directory for the .ngf flash saves (the core builds <dir><rom name>.ngf at load time); keeps a trailing slash */
void race_set_save_dir(const char *dir)
{
   if (dir && *dir)
      snprintf(retro_save_directory, sizeof(retro_save_directory), "%s%c", dir, path_default_slash_c());
}

void race_reset(void)
{
   flashShutdown();
   system_sound_chipreset(sample_rate);
   mainemuinit();
}

void race_set_buttons(unsigned ngp_mask)
{
   ngpInputState = (uint8_t)ngp_mask;
}

void race_run_frame(int skip_video)
{
   static int16_t sampleBuffer[AUDIO_SAMPLES_PER_FRAME];
   static int16_t stereoBuffer[AUDIO_SAMPLES_PER_FRAME * 2];
   unsigned i;
   uint16_t samplesPerFrame;
   int16_t *p;

   /* advance the deterministic RTC by one frame */
   rtc_tick_frame();

   tlcs_execute(CPU_FREQ / 60, skip_video ? 1 : 0);

   if (race_mute || !audio_cb)
      return;

   samplesPerFrame = (uint16_t)(sample_rate / 60);
   {
      RACE_PROF_START();
      if (neopop_audio_accurate)
      {
         int n = neopop_blip_flush(stereoBuffer, AUDIO_SAMPLES_PER_FRAME);
         if (n > 0)
            audio_cb(stereoBuffer, (size_t)n);
      }
      else
      {
         /* sound_update overwrites every sample; dac_update mixes the DAC channel on top */
         sound_update((uint16_t *)sampleBuffer, samplesPerFrame * sizeof(int16_t));
         dac_update((uint16_t *)sampleBuffer, samplesPerFrame * sizeof(int16_t));

         p = stereoBuffer;
         for (i = 0; i < samplesPerFrame; i++)
         {
            p[0] = sampleBuffer[i];
            p[1] = sampleBuffer[i];
            p += 2;
         }
         RACE_PROF_ADD(race_prof_snd_us);
         audio_cb(stereoBuffer, samplesPerFrame);
      }
   }
}

void race_unload(void)
{
   flashShutdown();
   if (screen)
   {
      free(screen->pixels);
      free(screen);
      screen = NULL;
   }
   ngpInputState = 0;
}

size_t race_state_size(void)
{
   return (size_t)state_get_size();
}

int race_state_store(void *buf)
{
   return state_store_mem(buf) ? 1 : 0;
}

int race_state_restore(const void *buf)
{
   int ok = state_restore_mem((void *)buf) == 1;
   if (ok)
      sound_set_rate(sample_rate);        /* the state holds the chip periods of the rate it was saved at */
   return ok;
}

/* change the audio output rate while a game runs (call between frames; the host reopens its device) */
int race_set_rate(int rate)
{
   if (!rate_ok(rate))
      return 0;
   sample_rate = rate;
   sound_set_rate(rate);
   return 1;
}

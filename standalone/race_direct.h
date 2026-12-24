/*
 * race_direct: use the RACE core without libretro.
 *
 * Build with -DRACE_STANDALONE (Makefile.e5: make STANDALONE=1).  Replaces libretro/libretro.c and
 * libretro/log.c; there is no environment callback, no core options and no libretro-common code.
 * Options that were libretro core options are fixed to the core's defaults (English, deterministic RTC,
 * fast audio path, no dark filter); the sample rate is a parameter of race_init().
 *
 * Call order:  race_set_callbacks, race_init, race_load, then per frame: race_set_buttons, race_run_frame.
 */
#ifndef RACE_DIRECT_H
#define RACE_DIRECT_H

#include <stddef.h>
#include <stdint.h>
#include "libretro.h"          /* the small shim in standalone/: only the log level + callback type */

#ifdef __cplusplus
extern "C" {
#endif

#define RACE_FPS        60.25
#define RACE_SCREEN_W   160
#define RACE_SCREEN_H   152

/* pixels: RGB565, RACE_SCREEN_W x RACE_SCREEN_H, or NULL for a skipped frame */
typedef void   (*race_video_cb)(const void *pixels, unsigned w, unsigned h, size_t pitch);
/* interleaved stereo int16 frames; the return value is ignored */
typedef size_t (*race_audio_cb)(const int16_t *frames, size_t nframes);

/* NGP button bits for race_set_buttons() */
#define RACE_BTN_UP      0x01
#define RACE_BTN_DOWN    0x02
#define RACE_BTN_LEFT    0x04
#define RACE_BTN_RIGHT   0x08
#define RACE_BTN_B       0x10
#define RACE_BTN_A       0x20
#define RACE_BTN_OPTION  0x40

extern int race_mute;          /* 1 = skip sound synthesis entirely (no audio callback calls) */

void race_set_callbacks(race_video_cb video, race_audio_cb audio, retro_log_printf_t log);
/* save_dir: where the .ngf flash saves go; sample_rate: 8000, 11025, 16000, 22050, 32000, 44100 or 48000 */
int  race_init(const char *save_dir, int sample_rate);
int  race_set_rate(int sample_rate);   /* 8000..48000 (see race_init); keeps the sound chip state */
extern void (*race_trace_cb)(const char *where);   /* optional debug hook, called at steps of race_load */
int  race_load(const char *rom_path);
int  race_load_mem(const char *name, const unsigned char *data, int size);
void race_set_save_dir(const char *dir);   /* where .ngf flash saves go; call before race_load */
void race_reset(void);
void race_set_buttons(unsigned ngp_mask);
/* Runs one 1/60 s frame.  skip_video != 0: run the emulation but do not render (video callback gets NULL). */
void race_run_frame(int skip_video);
void race_unload(void);
/* save states: store/restore into a buffer of race_state_size() bytes; both return 1 on success */
size_t race_state_size(void);
int  race_state_store(void *buf);
int  race_state_restore(const void *buf);

#ifdef __cplusplus
}
#endif

#endif

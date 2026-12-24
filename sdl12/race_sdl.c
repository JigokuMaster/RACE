/*
 * Minimal libretro frontend for SDL 1.2 (video + audio + keyboard).
 * Statically linked with the RACE core: no dlopen, no config system.
 *
 *   race_sdl [options] rom.ngc
 *
 *  -s N   scale: 0 = 1x (160x152), 1 = 1.5x (240x228, default), 2 = stretch to the whole screen,
 *         3 = largest picture that keeps the aspect ratio
 *  -S D   directory for flash saves (default ".")
 *  -k F   key binding file, lines "name sdlkeycode"
 *         (names: up down left right a b option quit scale menu shot)
 *         Esc / m (action "menu") opens the menu: load ROM, save/load state, reset, settings.
 *         q (action "quit") quits.  With no ROM argument the menu opens at start.
 *  -v     print SDL key codes + audio/video device info to stderr
 *  -n     no audio: audio device not opened and the core skips sound synthesis
 *  -u     unlimited speed: no frame pacing (shows the real max fps)
 *  -f     draw "fps  busy-ms" in the top-left corner
 *  -p     print a timing breakdown to stderr once per second
 *         (cpu/gfx/snd split needs a build with PROFILE=1)
 *  -r R   audio sample rate: 11025, 16000, 22050, 32000, 44100 (default; 22050 on Symbian) or 48000
 *         (also in Settings > Audio rate)
 *  -F     auto frameskip (skips rendering when the audio buffer runs low)
 *  -w     force a software (shadow) surface: SDL then copies the whole screen to
 *         /dev/fb pixel by pixel, which is very slow on the E5.  For A/B tests only.
 *  -i     disable idle-loop skipping in the core (for A/B tests)
 *  -P F   PC-sampling profiler: write sampled program counters to file F on exit
 *         (analyse with pcprof.py; ARM builds only)
 */
#include <SDL/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(USE_DIRECTAUDIO) && !defined(__SYMBIAN32__)
#error USE_DIRECTAUDIO is only for the Symbian build (SysAudioStream.cpp)
#endif
#include <stdarg.h>
#include <stdint.h>
#include <sys/time.h>
#ifdef __linux__
#include <sys/resource.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/fb.h>
#include <fcntl.h>
#include <unistd.h>
#endif
#if defined(__arm__) && defined(__linux__)
#include <signal.h>
#include <ucontext.h>
#endif

#include "libretro.h"        /* full libretro API, or the tiny standalone/libretro.h with RACE_STANDALONE */
#ifdef RACE_STANDALONE
#include "race_direct.h"      /* the core without libretro: see standalone/race_direct.h */
#endif

#define SCREEN_W 320
#define SCREEN_H 240
#define RING_FRAMES 4096            /* stereo frames, power of two */

/* set by the core */
extern int race_mute;               /* libretro.c: 1 = skip sound synthesis */
extern int race_idle_skip;          /* tlcs900h.c: 1 = skip polling loops */
#ifdef RACE_PROFILE
extern unsigned long long race_prof_gfx_us, race_prof_snd_us;
#endif

static SDL_Surface *screen;
static const char *save_dir = ".";
static int opt_sw, opt_noidle;
static int verbose, opt_mute, opt_unlimited, opt_fps, opt_stats, opt_frameskip;
static int scale_mode = 1;
static int opt_novideo, opt_vskip = 1;   /* -N: draw nothing; -V n: show every n-th frame */
#ifdef __SYMBIAN32__
static int core_rate = 22050;               /* the phones are slow: half the samples to synthesise and write */
#else
static int core_rate = 44100;
#endif
static int quit_flag, menu_req, var_update, shot_req, vol_req;
static int native_w = SCREEN_W, native_h = SCREEN_H;   /* display size, for the menu */

static int opt_volume = 4;                  /* 0..10 (menu), default 4: the full-scale PSG is loud */
static int opt_smooth = 1;                  /* bilinear filter: 0 = off, 1 = Full/Fit modes, 2 = every scaled mode incl. 1.5x */
static int smooth_on;                       /* resolved by scaler_set for the current mode */
static int vol_gain = 256;                  /* software gain, 256 = unity; unused on Symbian (system volume) */
static const void *last_frame;              /* core frame buffer as of the last drawn frame, for state thumbnails */
static size_t last_pitch;
static Uint32 next_tick;
static const char *prof_path;

static double core_fps = 60.25;

static unsigned long long now_us(void)
{
   struct timeval tv;
   gettimeofday(&tv, NULL);
   return (unsigned long long)tv.tv_sec * 1000000ULL + tv.tv_usec;
}

#ifdef __SYMBIAN32__
extern void race_sym_heap(int *size, int *free_total, int *largest);   /* RaceFs.cpp: heap of the calling thread */
static void trace_heap(const char *where)
{
   int sz = 0, fr = 0, big = 0;
   race_sym_heap(&sz, &fr, &big);
   fprintf(stderr, "heap@%s: size %d free %d largest free block %d\n", where, sz, fr, big);
}
#else
#define trace_heap(w) ((void)0)
#endif

/* ------------------------------------------------ PC sampling profiler */
#if defined(__arm__) && defined(__linux__)
#define PC_MAX 400000
static unsigned long pc_buf[PC_MAX];
static volatile unsigned pc_n;

static void prof_handler(int sig, siginfo_t *si, void *ctx)
{
   ucontext_t *u = (ucontext_t *)ctx;
   (void)sig; (void)si;
   if (pc_n < PC_MAX)
      pc_buf[pc_n++] = u->uc_mcontext.arm_pc;
}

static void prof_start(void)
{
   struct sigaction sa;
   struct itimerval it;
   memset(&sa, 0, sizeof(sa));
   sa.sa_sigaction = prof_handler;
   sa.sa_flags = SA_SIGINFO | SA_RESTART;
   sigaction(SIGPROF, &sa, NULL);
   it.it_interval.tv_sec = 0; it.it_interval.tv_usec = 1000;   /* rounded up to the kernel tick */
   it.it_value = it.it_interval;
   setitimer(ITIMER_PROF, &it, NULL);
}

static void video_refresh(const void *data, unsigned w, unsigned h, size_t pitch);

static void prof_dump(const char *path)
{
   struct itimerval off;
   FILE *f;
   unsigned i;
   memset(&off, 0, sizeof(off));
   setitimer(ITIMER_PROF, &off, NULL);
   f = fopen(path, "w");
   if (!f) { perror(path); return; }
   fprintf(f, "video_refresh %lx\n", (unsigned long)&video_refresh);  /* run-time address: lets the script undo PIE */
   for (i = 0; i < pc_n; i++)
      fprintf(f, "%lx\n", pc_buf[i]);
   fclose(f);
   fprintf(stderr, "profile: %u samples written to %s\n", pc_n, path);
}
#else
static void prof_start(void) { fprintf(stderr, "-P: ARM only\n"); }
static void prof_dump(const char *path) { (void)path; }
#endif

/* ---------------------------------------------------------------- log */
static void log_printf(enum retro_log_level level, const char *fmt, ...)
{
   va_list ap;
   if (level < RETRO_LOG_INFO)
      return;
   va_start(ap, fmt);
   vfprintf(stderr, fmt, ap);
   va_end(ap);
}

/* ---------------------------------------------------------------- input */
enum { A_UP, A_DOWN, A_LEFT, A_RIGHT, A_A, A_B, A_OPTION, A_QUIT, A_SCALE, A_MENU, A_SHOT, A_VOLUP, A_VOLDN, A_COUNT };
static const char *action_name[A_COUNT] =
   { "up", "down", "left", "right", "a", "b", "option", "quit", "scale", "menu", "shot", "volup", "voldown" };
#ifdef RACE_STANDALONE
/* pad is the NGP button mask itself */
static const unsigned action_ngp[A_COUNT] = {
   RACE_BTN_UP, RACE_BTN_DOWN, RACE_BTN_LEFT, RACE_BTN_RIGHT,
   RACE_BTN_B, RACE_BTN_A, RACE_BTN_OPTION, 0, 0, 0 };
#define ACTION_PADBIT(a) ((uint16_t)action_ngp[a])
#else
/* NGP buttons A/B are RETRO_DEVICE_ID_JOYPAD_B/A in this core (see its input descriptors) */
static const unsigned action_retro[A_COUNT] = {
   RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
   RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT,
   RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_A,
   RETRO_DEVICE_ID_JOYPAD_START, 0, 0, 0 };
#define ACTION_PADBIT(a) ((uint16_t)(1u << action_retro[a]))
#endif

#define MAX_BIND 8
static int bind[A_COUNT][MAX_BIND];
static int nbind[A_COUNT];
static uint16_t pad;
static Uint8 key_block[SDLK_LAST];          /* keys held when the menu closed: ignored by the game until released */

static void scaler_set(int mode);

static void bind_add(int action, int key)
{
   if (nbind[action] < MAX_BIND)
      bind[action][nbind[action]++] = key;
}

static void bind_defaults(void)
{
   bind_add(A_UP, SDLK_UP);       bind_add(A_DOWN, SDLK_DOWN);
   bind_add(A_LEFT, SDLK_LEFT);   bind_add(A_RIGHT, SDLK_RIGHT);
   bind_add(A_A, SDLK_z);         bind_add(A_A, SDLK_RETURN);   bind_add(A_A, SDLK_LCTRL);
   bind_add(A_B, SDLK_x);         bind_add(A_B, SDLK_BACKSPACE); bind_add(A_B, SDLK_LALT);
   bind_add(A_OPTION, SDLK_SPACE); bind_add(A_OPTION, SDLK_s);
   bind_add(A_QUIT, SDLK_q);
   bind_add(A_MENU, SDLK_ESCAPE); bind_add(A_MENU, SDLK_m);
   bind_add(A_SCALE, SDLK_TAB);
   bind_add(A_SHOT, SDLK_F12);    bind_add(A_SHOT, SDLK_p);
   bind_add(A_VOLUP, SDLK_PLUS);  bind_add(A_VOLUP, SDLK_EQUALS);  bind_add(A_VOLUP, SDLK_KP_PLUS);
   bind_add(A_VOLDN, SDLK_MINUS); bind_add(A_VOLDN, SDLK_KP_MINUS);
}

/* first line for an action in the file replaces that action's defaults */
static void bind_load(const char *path, int quiet)
{
   char line[128], name[32];
   int key, i, seen[A_COUNT];
   FILE *f = fopen(path, "r");
   if (!f) { if (!quiet) fprintf(stderr, "cannot open key file %s\n", path); return; }
   memset(seen, 0, sizeof(seen));
   while (fgets(line, sizeof(line), f))
   {
      if (sscanf(line, "%31s %d", name, &key) != 2)
         continue;
      for (i = 0; i < A_COUNT; i++)
         if (!strcmp(name, action_name[i]))
         {
            if (!seen[i]) { seen[i] = 1; nbind[i] = 0; }
            bind_add(i, key);
         }
   }
   fclose(f);
}

static void input_poll(void)
{
   SDL_Event ev;
   const Uint8 *ks;
   int a, k;

   while (SDL_PollEvent(&ev))
   {
      if (ev.type == SDL_QUIT)
         quit_flag = 1;
      else if (ev.type == SDL_KEYDOWN)
      {
         if (verbose)
            fprintf(stderr, "key down: sym=%d scancode=%d\n",
                  (int)ev.key.keysym.sym, (int)ev.key.keysym.scancode);
         for (k = 0; k < nbind[A_QUIT]; k++)
            if (ev.key.keysym.sym == bind[A_QUIT][k]) quit_flag = 1;
         for (k = 0; k < nbind[A_MENU]; k++)
            if (ev.key.keysym.sym == bind[A_MENU][k]) menu_req = 1;
         for (k = 0; k < nbind[A_SCALE]; k++)
            if (ev.key.keysym.sym == bind[A_SCALE][k])
               scaler_set((scale_mode + 1) % 4);
         for (k = 0; k < nbind[A_SHOT]; k++)
            if (ev.key.keysym.sym == bind[A_SHOT][k]) shot_req = 1;
         for (k = 0; k < nbind[A_VOLUP]; k++)
            if (ev.key.keysym.sym == bind[A_VOLUP][k]) vol_req++;
         for (k = 0; k < nbind[A_VOLDN]; k++)
            if (ev.key.keysym.sym == bind[A_VOLDN][k]) vol_req--;
      }
   }

   ks = SDL_GetKeyState(NULL);
   pad = 0;
   for (a = A_UP; a <= A_OPTION; a++)
      for (k = 0; k < nbind[a]; k++)
      {
         int sym = bind[a][k];
         if (sym < 0 || sym >= SDLK_LAST) continue;
         if (key_block[sym])
         {
            if (!ks[sym]) key_block[sym] = 0;     /* released: the game may see it again */
            continue;
         }
         if (ks[sym])
            pad |= ACTION_PADBIT(a);
      }
}

#ifndef RACE_STANDALONE
static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
   (void)index;
   if (port != 0 || device != RETRO_DEVICE_JOYPAD || id > 15)
      return 0;
   return (pad >> id) & 1;
}
#endif

/* ---------------------------------------------------------------- stats */
static unsigned long long t_video_us, t_wait_us;        /* accumulated per window */
static unsigned long long win_start_us, win_run_us;
static unsigned win_frames;
static char fps_text[24] = "";
static Uint32 white, black;

/* 3x5 digit font, one nibble-triplet per row */
static const unsigned char glyph[11][5] = {
   {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
   {7,4,7,1,7},{7,4,7,5,7},{7,1,1,2,2},{7,5,7,5,7},{7,5,7,1,7},{0,0,0,0,2} };

static void put_px(int x, int y, Uint32 c)
{
   int bpp = screen->format->BytesPerPixel;
   uint8_t *d;
   if (x < 0 || y < 0 || x >= screen->w || y >= screen->h) return;
   d = (uint8_t *)screen->pixels + y * screen->pitch + x * bpp;
   if (bpp == 2) *(uint16_t *)d = (uint16_t)c; else *(uint32_t *)d = c;
}

static void draw_text(int x0, int y0, const char *s)
{
   int cx = x0, gx, gy, sx, sy;
   for (; *s; s++, cx += 12)
   {
      int g = (*s >= '0' && *s <= '9') ? *s - '0' : (*s == '.' ? 10 : -1);
      if (g < 0) continue;
      for (gy = 0; gy < 5; gy++)
         for (gx = 0; gx < 3; gx++)
            if (glyph[g][gy] & (4 >> gx))
               for (sy = 0; sy < 3; sy++)
                  for (sx = 0; sx < 3; sx++)
                     put_px(cx + gx * 3 + sx, y0 + gy * 3 + sy, white);
   }
}

#ifdef __SYMBIAN32__
/* integer only: many S60v3 phones (ARM9) have no FPU and floating point here is a needless risk */
static void stats_window_end(unsigned long long now)
{
   unsigned long long us = now - win_start_us;
   unsigned fps10 = us ? (unsigned)((unsigned long long)win_frames * 10000000ULL / us) : 0;      /* fps x10 */
   unsigned busy10 = win_frames ? (unsigned)((win_run_us - t_wait_us) / 100 / win_frames) : 0;   /* ms x10 */
   snprintf(fps_text, sizeof(fps_text), "%u %u.%u", (fps10 + 5) / 10, busy10 / 10, busy10 % 10);
   win_start_us = now; win_run_us = 0; win_frames = 0;
   t_video_us = t_wait_us = 0;
}
#else
static void stats_window_end(unsigned long long now)
{
   double secs = (now - win_start_us) / 1e6;
   double fps = win_frames / secs;
   double busy_ms = (win_run_us - t_wait_us) / 1000.0 / win_frames;

   snprintf(fps_text, sizeof(fps_text), "%.0f %.1f", fps, busy_ms);
   if (opt_stats)
   {
      double n = win_frames * 1000.0;
      double video = t_video_us / n, wait = t_wait_us / n;
#ifdef RACE_PROFILE
      double gfx = race_prof_gfx_us / n - video, snd = race_prof_snd_us / n;
      double cpu = busy_ms - video - gfx - snd;
      fprintf(stderr, "fps %.1f | ms/frame busy %.2f = cpu+z80 %.2f gfx %.2f snd %.2f blit+flip %.2f"
              " | audio-wait %.2f | max ~%.0f fps\n",
              fps, busy_ms, cpu, gfx, snd, video, wait, 1000.0 / busy_ms);
      race_prof_gfx_us = race_prof_snd_us = 0;
#else
      fprintf(stderr, "fps %.1f | ms/frame busy %.2f (of which blit+flip %.2f) | audio-wait %.2f"
              " | max ~%.0f fps  (build with PROFILE=1 for the cpu/gfx/snd split)\n",
              fps, busy_ms, video, wait, 1000.0 / busy_ms);
#endif
   }
#ifdef __linux__
   if (opt_stats)
   {
      /* CPU time of this process split into user and kernel (page faults, fb push work done in
       * our context, audio ioctls), as % of wall time. Replacement for `time` when the app can't be
       * started from a shell. */
      static double last_u, last_s;
      struct rusage ru;
      if (getrusage(RUSAGE_SELF, &ru) == 0)
      {
         double u = ru.ru_utime.tv_sec + ru.ru_utime.tv_usec / 1e6;
         double k = ru.ru_stime.tv_sec + ru.ru_stime.tv_usec / 1e6;
         fprintf(stderr, "  cpu: user %.0f%% sys %.0f%% of wall\n",
                 (u - last_u) / secs * 100.0, (k - last_s) / secs * 100.0);
         last_u = u; last_s = k;
      }
   }
#endif
   win_start_us = now; win_run_us = 0; win_frames = 0;
   t_video_us = t_wait_us = 0;
}
#endif

/* ---------------------------------------------------------------- video */
#define MAX_DIM 1024                /* largest supported display width/height */
static int xmap[MAX_DIM], ymap[MAX_DIM];
static int dst_w, dst_h, dst_x, dst_y;
/* bilinear tables: output column/row -> two source taps and a 0..32 weight of the second tap */
static short bx0[MAX_DIM], bx1[MAX_DIM], by0[MAX_DIM], by1[MAX_DIM];
static unsigned char bwx[MAX_DIM], bwy[MAX_DIM];
static uint16_t hrow_a[MAX_DIM], hrow_b[MAX_DIM];   /* horizontally filtered source rows */

static void bil_table(short *t0, short *t1, unsigned char *w, int dst, int src)
{
   int i;
   for (i = 0; i < dst; i++)
   {
      long num = (long)(2 * i + 1) * src - dst;           /* source coordinate * 2*dst */
      int a, fr = 0;
      if (num < 0) a = 0;
      else
      {
         a = (int)(num / (2L * dst));
         fr = (int)((num % (2L * dst)) * 32 / (2L * dst));
      }
      if (a >= src - 1) { a = src - 1; fr = 0; }
      t0[i] = (short)a;
      t1[i] = (short)(a + 1 < src ? a + 1 : src - 1);
      w[i]  = (unsigned char)fr;
   }
}

/* RGB565 blend, w = 0..32 weight of b (the usual spread-fields trick; the wrap-around arithmetic is intended) */
static uint32_t blend565(uint32_t a, uint32_t b, uint32_t w)
{
   uint32_t ae = (a | (a << 16)) & 0x07E0F81Fu, be = (b | (b << 16)) & 0x07E0F81Fu;
   uint32_t r = (((be - ae) * w >> 5) + ae) & 0x07E0F81Fu;
   return (r >> 16) | r;
}

static void hrow(const uint16_t *s, uint16_t *out)
{
   int i;
   for (i = 0; i < dst_w; i++)
      out[i] = (uint16_t)(bwx[i] ? blend565(s[bx0[i]], s[bx1[i]], bwx[i]) : s[bx0[i]]);
}
static Uint32 *lut;                 /* RGB565 -> screen pixel format (NULL = screen is RGB565) */

static void lut_build(void);
static void toast_draw(void);       /* race_gui.h: short message over the picture (screenshot saved) */
static uint8_t *back;               /* cached scratch frame (dst_w*dst_h pixels), only for HW surfaces; see scaler_set */
static size_t back_size;
static int use_back;                /* 1 = scale into back then burst-copy; 0 = scale straight into the surface */

/* The video mode is opened ONCE at the display's native size (not every SDL port can open smaller modes,
 * and a portrait phone must not be asked for 320x240). The game picture is centred on it by video_refresh;
 * the border is cleared by clear_screen(). */
static int set_mode(int w, int h)
{
   SDL_Surface *s = NULL;
   fprintf(stderr, "set_mode %dx%d\n", w, h);
   if (!opt_sw)
      s = SDL_SetVideoMode(w, h, 16, SDL_HWSURFACE);
   if (!s)
      s = SDL_SetVideoMode(w, h, 16, SDL_SWSURFACE);
   if (!s)
      return -1;
   screen = s;
   native_w = screen->w;
   native_h = screen->h;
   if (native_w > MAX_DIM || native_h > MAX_DIM)
   {
      fprintf(stderr, "display %dx%d is larger than %d\n", native_w, native_h, MAX_DIM);
      return -1;
   }
   white = SDL_MapRGB(screen->format, 255, 255, 255);
   black = SDL_MapRGB(screen->format, 0, 0, 0);
   lut_build();
   SDL_ShowCursor(0);
   return 0;
}

static void clear_screen(void)
{
   int n = (screen->flags & SDL_HWSURFACE) ? 2 : 1;   /* twice: the surface may be double buffered */
   while (n--)
   {
      SDL_FillRect(screen, NULL, black);
      if (screen->flags & SDL_HWSURFACE) SDL_Flip(screen);
      else SDL_UpdateRect(screen, 0, 0, 0, 0);
   }
}

static void scaler_set(int mode)
{
   int i, sw = screen->w, sh = screen->h;
   scale_mode = mode;
   switch (mode)
   {
      case 0:  dst_w = 160; dst_h = 152; break;
      case 2:  dst_w = sw;  dst_h = sh;  break;          /* full screen, aspect ignored */
      case 3:                                              /* fit: largest picture with the 160:152 aspect */
         if ((long)sw * 152 <= (long)sh * 160) { dst_w = sw; dst_h = sw * 152 / 160; }
         else                                  { dst_h = sh; dst_w = sh * 160 / 152; }
         break;
      default: dst_w = 240; dst_h = 228; break;
   }
   if (dst_w > sw || dst_h > sh)                        /* does not fit (small display): shrink, keep aspect */
   {
      if ((long)sw * 152 <= (long)sh * 160) { dst_w = sw; dst_h = sw * 152 / 160; }
      else                                  { dst_h = sh; dst_w = sh * 160 / 152; }
   }
   dst_x = ((sw - dst_w) / 2) & ~1;                     /* even: 32-bit stores into the surface stay aligned */
   dst_y = (sh - dst_h) / 2;
   /* scratch frame only for a real (uncached) framebuffer, and only picture sized: on a software
    * surface it is pure waste (153 KB on a 240x320 phone whose SDL thread heap is ~390 KB) */
   use_back = 0;
   if (screen->flags & SDL_HWSURFACE)
   {
      size_t need = (size_t)dst_w * dst_h * screen->format->BytesPerPixel;
      if (need > back_size)
      {
         free(back); back = NULL; back_size = 0;
         back = (uint8_t *)malloc(need);
         if (back) back_size = need;
         else fprintf(stderr, "no memory for %lu byte scratch frame, drawing directly\n", (unsigned long)need);
      }
      use_back = back != NULL;
   }
   smooth_on = (dst_w != 160 || dst_h != 152) && dst_w <= MAX_DIM &&
               ((opt_smooth == 2 && mode != 0) || (opt_smooth == 1 && (mode == 2 || mode == 3)));
   bil_table(bx0, bx1, bwx, dst_w, 160);
   bil_table(by0, by1, bwy, dst_h, 152);
   for (i = 0; i < dst_w; i++) xmap[i] = i * 160 / dst_w;
   for (i = 0; i < dst_h; i++) ymap[i] = i * 152 / dst_h;
   clear_screen();
}

static void lut_build(void)
{
   SDL_PixelFormat *f = screen->format;
   int i;
   free(lut);
   lut = NULL;
   if (f->BytesPerPixel == 2 && f->Rmask == 0xF800 && f->Gmask == 0x07E0 && f->Bmask == 0x001F)
      return;                       /* identical format: copy pixels directly */
   lut = (Uint32 *)malloc(65536 * sizeof(Uint32));
   for (i = 0; i < 65536; i++)
   {
      Uint8 r = (Uint8)(((i >> 11) & 31) * 255 / 31);
      Uint8 g = (Uint8)(((i >> 5) & 63) * 255 / 63);
      Uint8 b = (Uint8)((i & 31) * 255 / 31);
      lut[i] = SDL_MapRGB(f, r, g, b);
   }
}


static void video_refresh(const void *data, unsigned w, unsigned h, size_t pitch)
{
   const uint8_t *src = (const uint8_t *)data;
   int x, y, bpp, hw, ub, fast;
   uint8_t *prevline = NULL;
   unsigned long long t0;
   uint16_t *ha = hrow_a, *hb = hrow_b;           /* bilinear: filtered source rows ia / ib */
   int ia = -1, ib = -1;

   if (!data || w != 160 || h != 152)
      return;                       /* skipped frame */
   last_frame = data;
   last_pitch = pitch;
   if (opt_novideo)
      return;
   if (opt_vskip > 1)
   {
      static int vcount;
      if (vcount++ % opt_vskip)
         return;
   }

   t0 = now_us();
   if (SDL_MUSTLOCK(screen) && SDL_LockSurface(screen) < 0)
      return;

   bpp = screen->format->BytesPerPixel;
   hw  = (screen->flags & SDL_HWSURFACE) != 0;
   ub  = use_back;
   /* default 1.5x scale, RGB565 screen: exact integer pattern, see below */
   fast = !lut && bpp == 2 && dst_w == 240 && dst_h == 228 && !(pitch & 3) && !((size_t)data & 3);
   if (fast && !ub)                 /* writing straight into the surface: needs 32-bit aligned rows */
      fast = !(screen->pitch & 3) && !(((size_t)screen->pixels + (size_t)dst_y * screen->pitch + (size_t)dst_x * 2) & 3);

   /* 1. scale into a normal (cached) buffer, 2. burst-copy whole rows to the screen.
    * Writing pixel by pixel straight into the framebuffer is what made SDL's own
    * shadow-surface copy (FB_blit16) cost a quarter of all CPU time. */
   for (y = 0; y < dst_h; y++)
   {
      const uint16_t *s = (const uint16_t *)(src + (size_t)ymap[y] * pitch);
      uint8_t *d = (uint8_t *)screen->pixels + (size_t)(dst_y + y) * screen->pitch
                   + (size_t)dst_x * bpp;
      /* software surface = ordinary cached memory: scale straight into it; only a real
       * framebuffer needs the cached scratch line + burst copy */
      uint8_t *line = ub ? back + (size_t)y * dst_w * bpp : d;
      if (smooth_on)
      {
         int sy0 = by0[y], sy1 = by1[y];
         unsigned wy = bwy[y];
         if (sy0 != ia)
         {
            if (sy0 == ib) { uint16_t *tp = ha; int ti = ia; ha = hb; hb = tp; ia = ib; ib = ti; }
            else { hrow((const uint16_t *)(src + (size_t)sy0 * pitch), ha); ia = sy0; }
         }
         if (wy && sy1 != ib)
         {
            hrow((const uint16_t *)(src + (size_t)sy1 * pitch), hb);
            ib = sy1;
         }
         if (!lut)
         {
            uint16_t *o = (uint16_t *)line;
            if (wy) for (x = 0; x < dst_w; x++) o[x] = (uint16_t)blend565(ha[x], hb[x], wy);
            else    memcpy(o, ha, (size_t)dst_w * 2);
         }
         else if (bpp == 2)
         {
            uint16_t *o = (uint16_t *)line;
            for (x = 0; x < dst_w; x++) o[x] = (uint16_t)lut[wy ? blend565(ha[x], hb[x], wy) : ha[x]];
         }
         else
         {
            uint32_t *o = (uint32_t *)line;
            for (x = 0; x < dst_w; x++) o[x] = (uint32_t)lut[wy ? blend565(ha[x], hb[x], wy) : ha[x]];
         }
         if (ub)
            memcpy(d, line, (size_t)dst_w * bpp);
         continue;
      }
      if (fast)
      {
         /* 1.5x = every 3 output rows come from 2 source rows (rows 0,0,1), and every 3 output
          * pixels from 2 source pixels (0,0,1). Row 3k+1 is a copy of row 3k. 4 source pixels
          * become 6 output pixels = three 32-bit stores. */
         if (y % 3 == 1)
         {
            memcpy(line, prevline, 240 * 2);
         }
         else
         {
            const uint32_t *sp = (const uint32_t *)(src + (size_t)((y / 3) * 2 + (y % 3 ? 1 : 0)) * pitch);
            uint32_t *dp = (uint32_t *)line;
            for (x = 0; x < 40; x++)          /* 160 / 4 */
            {
               uint32_t p01 = sp[0], p23 = sp[1];
               dp[0] = (p01 & 0xFFFF) * 0x10001u;
               dp[1] = (p01 >> 16) | (p23 << 16);
               dp[2] = p23;
               sp += 2;
               dp += 3;
            }
         }
         prevline = line;
         if (ub)
            memcpy(d, line, 240 * 2);
         continue;
      }
      if (!lut)
      {
         if (dst_w == 160)
         {
            memcpy(d, s, 160 * 2);   /* 1x: straight from the core's buffer */
            continue;
         }
         for (x = 0; x < dst_w; x++)
            ((uint16_t *)line)[x] = s[xmap[x]];
      }
      else if (bpp == 2)
         for (x = 0; x < dst_w; x++)
            ((uint16_t *)line)[x] = (uint16_t)lut[s[xmap[x]]];
      else
         for (x = 0; x < dst_w; x++)
            ((uint32_t *)line)[x] = (uint32_t)lut[s[xmap[x]]];
      if (ub)
         memcpy(d, line, (size_t)dst_w * bpp);
   }

   if (opt_fps && fps_text[0])
   {
      int i, j;
      for (j = 0; j < 17; j++)      /* black box behind the text */
         for (i = 0; i < 84; i++)
            put_px(i, j, black);
      draw_text(1, 1, fps_text);
   }

   toast_draw();

   if (SDL_MUSTLOCK(screen))
      SDL_UnlockSurface(screen);

   if (hw)
      SDL_Flip(screen);
   else
   {
      /* shadow surface: only push the part that changed */
      SDL_UpdateRect(screen, dst_x, dst_y, dst_w, dst_h);
      if (opt_fps)
         SDL_UpdateRect(screen, 0, 0, 84, 17);
   }
   t_video_us += now_us() - t0;
}

/* ---------------------------------------------------------------- audio */
static int16_t ring[RING_FRAMES * 2];
static volatile unsigned ring_rd, ring_count;   /* in frames; guarded by SDL_LockAudio */
static int audio_ok;
static int dev_rate;
/* linear resampler, used only if the device refused our rate */
static unsigned rs_step, rs_frac = 65536;
static int16_t rs_prev[2];

#ifdef USE_DIRECTAUDIO
/* Symbian: bypass the SDL audio driver (high latency) and play through CMdaAudioOutputStream: every write is a
 * WriteL() that returns once the device has taken the data. No queue and no audio thread: that blocking write is
 * the frame pacing. */
#include "SysAudioStream.h"
static int use_direct;              /* 1 = SysAudio_* is the output, 0 = SDL audio */
static int direct_blocked;          /* did the last write have to wait? (no = the device is starving) */
#endif

static void audio_cb(void *ud, Uint8 *stream, int len)
{
   int16_t *out = (int16_t *)stream;
   unsigned want = (unsigned)len / 4, n, i;
   (void)ud;

   n = want < ring_count ? want : ring_count;
   for (i = 0; i < n; i++)
   {
      unsigned p = (ring_rd + i) & (RING_FRAMES - 1);
      out[2 * i]     = ring[2 * p];
      out[2 * i + 1] = ring[2 * p + 1];
   }
   ring_rd = (ring_rd + n) & (RING_FRAMES - 1);
   ring_count -= n;
   if (n < want)                    /* underrun: silence */
      memset(out + 2 * n, 0, (want - n) * 4);
}

#ifdef __SYMBIAN32__
extern void EPOC_SetAudioVolume(int);     /* ESDL: 0..256 */
#endif
static void volume_apply(void)
{
   int g = opt_volume * 256 / 10;
#ifdef __SYMBIAN32__
   vol_gain = 256;
#ifdef USE_DIRECTAUDIO
   if (audio_ok && use_direct) SysAudio_SetVolume(opt_volume);    /* 0..10 */
   else
#endif
   if (audio_ok) EPOC_SetAudioVolume(opt_volume);
#else
   vol_gain = g;                    /* SDL 1.2 has no mixer volume: scale the samples */
#endif
}

#ifdef USE_DIRECTAUDIO
static int direct_open(void)
{
   int err = SysAudio_Init(core_rate, 2);
   if (err != 0)
   {
      fprintf(stderr, "direct audio: %d Hz failed (%d)\n", core_rate, err);
      SysAudio_Quit();
      return 0;
   }
   return 1;
}

static void direct_write(const int16_t *data, size_t frames)
{
   unsigned long long t0;
   int ok;
   if (opt_unlimited)                /* benchmark: nothing to wait for */
      return;
   t0 = now_us();
   ok = SysAudio_Write(data, (int)frames * 2);
   t0 = now_us() - t0;
   t_wait_us += t0;
   direct_blocked = t0 > 2000;       /* the device normally holds us back; if not, we are running late */
   if (!ok)                          /* stream died (call, headset...): no sound, timer pacing from now on */
   {
      fprintf(stderr, "direct audio: stream error, sound off\n");
      SysAudio_Quit();
      use_direct = 0;
      audio_ok = 0;
      race_mute = 1;
   }
}
#endif

static void ring_write(const int16_t *data, size_t frames)
{
   size_t left = frames;
   int g = vol_gain;
   while (left > 0 && !quit_flag)
   {
      unsigned room, n, i, wr;
      SDL_LockAudio();
      room = RING_FRAMES - ring_count;
      n = left < room ? (unsigned)left : room;
      wr = (ring_rd + ring_count) & (RING_FRAMES - 1);
      for (i = 0; i < n; i++)
      {
         unsigned p = (wr + i) & (RING_FRAMES - 1);
         ring[2 * p]     = g == 256 ? data[0] : (int16_t)((data[0] * g) >> 8);
         ring[2 * p + 1] = g == 256 ? data[1] : (int16_t)((data[1] * g) >> 8);
         data += 2;
      }
      ring_count += n;
      SDL_UnlockAudio();
      left -= n;
      if (left > 0)
      {
         if (opt_unlimited) break;  /* drop: we are measuring speed, not playing */
         {
            unsigned long long t0 = now_us();
            SDL_Delay(1);           /* ring full: this is our frame pacing */
            t_wait_us += now_us() - t0;
         }
      }
   }
}

static size_t audio_batch(const int16_t *data, size_t frames)
{
   static int16_t tmp[8192 * 2];
   size_t i, n = 0;

   if (!audio_ok)
      return frames;
#ifdef USE_DIRECTAUDIO
   if (use_direct)
   {
      direct_write(data, frames);
      return frames;
   }
#endif
   if (dev_rate == core_rate)
   {
      ring_write(data, frames);
      return frames;
   }
   for (i = 0; i < frames && n < 8190; i++, data += 2)
   {
      while (rs_frac < 65536 && n < 8190)
      {
         tmp[2 * n]     = (int16_t)(rs_prev[0] + (((int)data[0] - rs_prev[0]) * (int)rs_frac >> 16));
         tmp[2 * n + 1] = (int16_t)(rs_prev[1] + (((int)data[1] - rs_prev[1]) * (int)rs_frac >> 16));
         n++;
         rs_frac += rs_step;
      }
      rs_frac -= 65536;
      rs_prev[0] = data[0]; rs_prev[1] = data[1];
   }
   ring_write(tmp, n);
   return frames;
}

/* used by the menu and the main loop, whichever output is active */
static unsigned audio_queued(void)       /* stereo frames waiting to be played */
{
#ifdef USE_DIRECTAUDIO
   if (use_direct)                   /* no queue to look at: "not waiting" means the stream is starving */
      return direct_blocked ? 4096 : 0;
#endif
   return ring_count;
}

static void audio_flush(void)            /* drop what is queued (menu open/close) */
{
#ifdef USE_DIRECTAUDIO
   if (use_direct)
      return;                        /* nothing queued on our side */
#endif
   SDL_LockAudio(); ring_count = 0; ring_rd = 0; SDL_UnlockAudio();
}

static void audio_pause(int on)
{
   if (!audio_ok)
      return;
#ifdef USE_DIRECTAUDIO
   if (use_direct)
      return;                        /* the stream just underflows while nothing is queued, Service() restarts it */
#endif
   SDL_PauseAudio(on);
}

static void audio_close(void)
{
   if (!audio_ok)
      return;
#ifdef USE_DIRECTAUDIO
   if (use_direct)
   {
      SysAudio_Quit();
      return;
   }
#endif
   SDL_CloseAudio();
}

/* selectable output rates (Settings > Audio rate); lower = less to synthesise and to write */
#ifdef __SYMBIAN32__
static const int rate_tab[] = { 11025, 16000, 22050, 32000, 44100 };      /* what CSymbianAudioStream can open */
#else
static const int rate_tab[] = { 11025, 16000, 22050, 32000, 44100, 48000 };
#endif
#define RATE_N ((int)(sizeof(rate_tab) / sizeof(rate_tab[0])))
static int rate_valid(int r)
{
   int i;
   for (i = 0; i < RATE_N; i++)
      if (rate_tab[i] == r)
         return 1;
   return 0;
}

/* opens the output at core_rate: sets audio_ok (and use_direct / dev_rate / resampler) */
static void audio_open(void)
{
   SDL_AudioSpec want, got;

   audio_ok = 0;
   rs_frac = 65536; rs_prev[0] = rs_prev[1] = 0;
#ifdef USE_DIRECTAUDIO
   use_direct = 0;
   if (direct_open())
   {
      use_direct = 1;
      audio_ok = 1;
      dev_rate = core_rate;
      volume_apply();
      fprintf(stderr, "audio: CMdaAudioOutputStream, %d Hz, system queue (WriteL)\n", core_rate);
      return;
   }
   if (!SDL_WasInit(SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) < 0)
   {
      fprintf(stderr, "SDL audio: %s\n", SDL_GetError());
      race_mute = 1;
      return;
   }
#endif
   memset(&want, 0, sizeof(want));
   want.freq     = core_rate;
   want.format   = AUDIO_S16SYS;
   want.channels = 2;
   want.samples  = 1024;
   want.callback = audio_cb;
   if (SDL_OpenAudio(&want, &got) == 0 && got.format == AUDIO_S16SYS && got.channels == 2)
   {
      audio_ok = 1;
      volume_apply();
      dev_rate = got.freq;
      rs_step = (unsigned)(((unsigned long long)core_rate << 16) / (unsigned)got.freq);
      if (verbose || got.freq != core_rate)
         fprintf(stderr, "audio: wanted %d Hz, device gave %d Hz, %d samples/buffer%s\n",
               core_rate, got.freq, got.samples,
               got.freq != core_rate ? " (resampling)" : "");
   }
   else
   {
      fprintf(stderr, "audio disabled: %s\n", SDL_GetError());
      race_mute = 1;
   }
}

/* Settings > Audio rate: core and output device switch together (menu is open, no frame is running) */
static void audio_set_rate(int rate)
{
   int was_ok = audio_ok, was_mute = race_mute;
#ifndef RACE_STANDALONE
   return;                           /* the libretro core takes its rate as a core option at start */
#endif
   if (rate == core_rate || !rate_valid(rate))
      return;
   audio_close();
   audio_ok = 0;
   core_rate = rate;
#ifdef RACE_STANDALONE
   race_set_rate(rate);
#endif
   if (opt_mute)
      return;
   audio_open();
   if (audio_ok)
      race_mute = was_ok ? was_mute : 0;      /* a stream that had died gets another chance here */
}

#ifndef RACE_STANDALONE
static void audio_sample(int16_t l, int16_t r) { int16_t s[2]; s[0] = l; s[1] = r; audio_batch(s, 1); }

/* ---------------------------------------------------------------- env */
static retro_audio_buffer_status_callback_t buf_status_cb;

static bool environment(unsigned cmd, void *data)
{
   switch (cmd)
   {
      case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
         return *(enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_RGB565;
      case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
         ((struct retro_log_callback *)data)->log = log_printf;
         return true;
      case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
      case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
         *(const char **)data = save_dir;
         return true;
      case RETRO_ENVIRONMENT_GET_VARIABLE:
      {
         struct retro_variable *v = (struct retro_variable *)data;
         static char rate[16];
         v->value = NULL;
         if (!strcmp(v->key, "race_audio_samplerate"))
         {
            snprintf(rate, sizeof(rate), "%d", core_rate);
            v->value = rate;
         }
         else if (!strcmp(v->key, "race_frameskip"))
            v->value = opt_frameskip ? "auto" : "disabled";
         return v->value != NULL;   /* other options: core defaults */
      }
      case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
         *(bool *)data = var_update != 0;
         var_update = 0;
         return true;
      case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK:
         buf_status_cb = data ? ((struct retro_audio_buffer_status_callback *)data)->callback : NULL;
         return true;
      case RETRO_ENVIRONMENT_SET_MINIMUM_AUDIO_LATENCY:
      case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
      case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
         return true;
      default:
         return false;              /* VFS, bitmasks, core options, ... unsupported */
   }
}

#endif /* !RACE_STANDALONE */

#include "race_gui.h"

/* ---------------------------------------------------------------- main */
#ifdef __linux__
/* -B: how fast can a program write the frame into /dev/fb0 on this kernel? Prints to stderr, then exits.
 * A: back to back (steady-state store speed, pages stay writable). B: one 146 KB copy every 16 ms like the
 * emulator does, so the kernel's deferred-io write-protect/fault cycle is in the numbers. C: the same pacing
 * into ordinary malloc memory (the baseline). If B is much slower than C the fb mapping itself is the cost. */
static void fb_bench(void)
{
   struct fb_fix_screeninfo fix;
   struct fb_var_screeninfo var;
   int fd = open("/dev/fb0", O_RDWR);
   size_t len, total;
   unsigned char *fb, *src, *dst;
   unsigned long long t0, t, tmin, tmax, tsum;
   int i, n;

   if (fd < 0 || ioctl(fd, FBIOGET_FSCREENINFO, &fix) < 0 || ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0)
   {
      fprintf(stderr, "bench: cannot open /dev/fb0\n");
      return;
   }
   total = (size_t)fix.line_length * var.yres;
   len = (size_t)fix.line_length * 228;            /* what scale 1 touches */
   if (len > total) len = total;
   fb = (unsigned char *)mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
   src = (unsigned char *)malloc(len);
   dst = (unsigned char *)malloc(len);
   if (fb == (unsigned char *)MAP_FAILED || !src || !dst)
   {
      fprintf(stderr, "bench: mmap/malloc failed\n");
      return;
   }
   memset(src, 0x5A, len);
   memset(dst, 0, len);
   fprintf(stderr, "bench: fb %ux%u %ubpp line %u, copying %lu bytes\n", var.xres, var.yres,
           var.bits_per_pixel, fix.line_length, (unsigned long)len);

   n = 200;
   memcpy(fb, src, len);                           /* first touch */
   t0 = now_us();
   for (i = 0; i < n; i++)
      memcpy(fb, src, len);
   t = now_us() - t0;
   fprintf(stderr, "bench A back-to-back to fb : %.1f us/copy  %.1f MB/s\n", (double)t / n, (double)len * n / t);

   t0 = now_us();
   for (i = 0; i < n; i++)
      memcpy(dst, src, len);
   t = now_us() - t0;
   fprintf(stderr, "bench A back-to-back to RAM: %.1f us/copy  %.1f MB/s\n", (double)t / n, (double)len * n / t);

   n = 120;
   tmin = ~0ULL; tmax = tsum = 0;
   for (i = 0; i < n; i++)
   {
      usleep(16000);
      t0 = now_us();
      memcpy(fb, src, len);
      t = now_us() - t0;
      tsum += t; if (t < tmin) tmin = t; if (t > tmax) tmax = t;
   }
   fprintf(stderr, "bench B paced 16ms to fb  : avg %llu us  min %llu  max %llu\n", tsum / n, tmin, tmax);

   tmin = ~0ULL; tmax = tsum = 0;
   for (i = 0; i < n; i++)
   {
      usleep(16000);
      t0 = now_us();
      memcpy(dst, src, len);
      t = now_us() - t0;
      tsum += t; if (t < tmin) tmin = t; if (t > tmax) tmax = t;
   }
   fprintf(stderr, "bench C paced 16ms to RAM : avg %llu us  min %llu  max %llu\n", tsum / n, tmin, tmax);

   /* same as B but only every row's visible part, 2 frames' worth of time between copies */
   tmin = ~0ULL; tmax = tsum = 0;
   for (i = 0; i < n; i++)
   {
      usleep(40000);
      t0 = now_us();
      memcpy(fb, src, len);
      t = now_us() - t0;
      tsum += t; if (t < tmin) tmin = t; if (t > tmax) tmax = t;
   }
   fprintf(stderr, "bench D paced 40ms to fb  : avg %llu us  min %llu  max %llu\n", tsum / n, tmin, tmax);
   munmap(fb, total);
   close(fd);
}
#endif

int main(int argc, char **argv)
{
   int skip_count = 0;
   const char *rom = NULL, *keyfile = NULL;
   int i;

#ifdef __SYMBIAN32__

    const char* logFile = "D:\\race.log";
    freopen(logFile, "w+", stdout);
    freopen(logFile, "w+", stderr);
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
#endif

#ifdef __linux__
   for (i = 1; i < argc; i++)
      if (!strcmp(argv[i], "-B"))
      {
         fb_bench();
         return 0;
      }
#endif
   for (i = 1; i + 1 < argc; i++)            /* -S first: the settings file lives there */
      if (!strcmp(argv[i], "-S")) save_dir = argv[i + 1];
   cfg_load();                              /* command line options below override it */
   for (i = 1; i < argc; i++)
   {
      if (!strcmp(argv[i], "-s") && i + 1 < argc)      scale_mode = atoi(argv[++i]) & 3;
      else if (!strcmp(argv[i], "-N"))                 opt_novideo = 1;
      else if (!strcmp(argv[i], "-V") && i + 1 < argc) { opt_vskip = atoi(argv[++i]); if (opt_vskip < 1) opt_vskip = 1; }
      else if (!strcmp(argv[i], "-S") && i + 1 < argc) save_dir = argv[++i];
      else if (!strcmp(argv[i], "-k") && i + 1 < argc) keyfile = argv[++i];
      else if (!strcmp(argv[i], "-r") && i + 1 < argc) core_rate = atoi(argv[++i]);
      else if (!strcmp(argv[i], "-P") && i + 1 < argc) prof_path = argv[++i];
      else if (!strcmp(argv[i], "-v"))                 verbose = 1;
      else if (!strcmp(argv[i], "-n"))                 opt_mute = 1;
      else if (!strcmp(argv[i], "-u"))                 opt_unlimited = 1;
      else if (!strcmp(argv[i], "-f"))                 opt_fps = 1;
      else if (!strcmp(argv[i], "-p"))                 opt_stats = 1;
      else if (!strcmp(argv[i], "-F"))                 opt_frameskip = 1;
      else if (!strcmp(argv[i], "-b") && i + 1 < argc) opt_smooth = atoi(argv[++i]) % 3;
      else if (!strcmp(argv[i], "-w"))                 opt_sw = 1;
      else if (!strcmp(argv[i], "-i"))                 opt_noidle = 1;
      else if (argv[i][0] == '-')
      {
         fprintf(stderr, "usage: %s [-s 0|1|2] [-S dir] [-k keyfile] [-r rate] [-n] [-u] [-f] [-p] [-F] [-N] [-V n] [-B] [-v] [rom]\n",
                 argv[0]);
         return 1;
      }
      else                                             rom = argv[i];
   }
   if (!rate_valid(core_rate))
#ifdef __SYMBIAN32__
      core_rate = 22050;
#else
      core_rate = 44100;
#endif
   if (rom)
      dir_of(rom, browse_dir, sizeof(browse_dir));
   else if (!strcmp(browse_dir, "."))
      browse_default();             /* Symbian: \\Data\\RACE on E:, F: or C:; elsewhere the current directory */
#ifdef __linux__
   if (!strcmp(browse_dir, "."))
   {
      char cwd[512];
      if (getcwd(cwd, sizeof(cwd))) snprintf(browse_dir, sizeof(browse_dir), "%s", cwd);
   }
#endif

   bind_defaults();
   keys_load();                      /* <save dir>/race_sdl.keys, written by Settings > Keys */
   if (keyfile)
      bind_load(keyfile, 0);

#ifdef USE_DIRECTAUDIO
   if (SDL_Init(SDL_INIT_VIDEO) < 0)      /* SDL audio is only started if the stream can't be opened */
#else
   if (SDL_Init(SDL_INIT_VIDEO | (opt_mute ? 0 : SDL_INIT_AUDIO)) < 0)
#endif
   {
      fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
      return 1;
   }
   {
      /* before the first SetVideoMode this is the display size: the menu uses all of it */
#ifdef __SYMBIAN32__ 
	SDL_Rect** modes = SDL_ListModes(NULL, SDL_FULLSCREEN);
	if (modes == NULL)
	{
	    fprintf(stderr, "No available video modes\n");
	    return 1;
	}
	if (modes != (SDL_Rect **)-1 && modes[0]->w >= 160 && modes[0]->h >= 120)
	{
         native_w = modes[0]->w;
         native_h = modes[0]->h;
	}
#else
      const SDL_VideoInfo *vi = SDL_GetVideoInfo();
      if (vi && vi->current_w >= 160 && vi->current_h >= 120)
      {
         native_w = vi->current_w;
         native_h = vi->current_h;
      }
#endif
   }

   fprintf(stderr, "native screen size %dx%d\n", native_w, native_h);
#if defined(__SYMBIAN32__) && defined(RACE_STANDALONE)
   race_trace_cb = trace_heap;
#endif
   trace_heap("start");
   screen = NULL;
   if (set_mode(native_w, native_h) < 0)       /* the only SetVideoMode call: native size, picture centred in it */
   {
      fprintf(stderr, "SDL_SetVideoMode: %s\n", SDL_GetError());
      return 1;
   }
   scaler_set(scale_mode);                     /* picture size/position + clear the border */
   if (verbose || !(screen->flags & SDL_HWSURFACE))
      fprintf(stderr, "video: %dx%d %dbpp %s surface\n", screen->w, screen->h,
            screen->format->BitsPerPixel,
            (screen->flags & SDL_HWSURFACE) ? "hardware" : "software (shadow copy, slow)");
   trace_heap("video");

   /* open audio first: if the device refuses our rate we resample instead of playing at the wrong speed */
   race_mute = opt_mute || cfg_mute;
   race_idle_skip = !opt_noidle;
   if (!opt_mute)
      audio_open();

#ifdef RACE_STANDALONE
   race_set_callbacks(video_refresh, audio_batch, log_printf);
   race_init(save_dir, core_rate);
#else
   retro_set_environment(environment);
   retro_set_video_refresh(video_refresh);
   retro_set_audio_sample(audio_sample);
   retro_set_audio_sample_batch(audio_batch);
   retro_set_input_poll(input_poll);
   retro_set_input_state(input_state);
   retro_init();
#endif
   trace_heap("before load");
   if (rom && !rom_load(rom))
      return 1;
   if (!rom)
      menu_req = 1;                  /* no game given: start in the menu */

   audio_pause(0);

   next_tick = SDL_GetTicks();
   win_start_us = now_us();
   if (prof_path)
      prof_start();
   while (!quit_flag)
   {
      unsigned long long t0;

      if (menu_req || !rom_loaded)
      {
         gui_main();
         continue;
      }
#ifdef RACE_STANDALONE
      {
         /* auto frameskip: skip rendering while less than ~1.5 frames of audio are queued,
          * but never more than 60 frames in a row (the rule the libretro core applies) */
         int skip = 0;
         if (opt_frameskip && audio_ok && audio_queued() < 1100 && skip_count < 60)
            skip = 1;
         skip_count = skip ? skip_count + 1 : 0;
         input_poll();
         race_set_buttons(pad);
         t0 = now_us();
         race_run_frame(skip);
      }
#else
      if (buf_status_cb)
      {
         unsigned occ = audio_queued() * 100 / RING_FRAMES;
         buf_status_cb(true, occ, audio_queued() < 1100 /* < ~1.5 frames queued */);
      }
      t0 = now_us();
      retro_run();
#endif
      win_run_us += now_us() - t0;
      win_frames++;
      if (shot_req) { shot_req = 0; take_screenshot(); }
      if (vol_req)
      {
         opt_volume += vol_req > 0 ? 1 : -1;
         if (opt_volume < 0) opt_volume = 0;
         if (opt_volume > 10) opt_volume = 10;
         vol_req = 0;
         volume_apply();
         snprintf(toast_text, sizeof(toast_text), "Volume %d/10", opt_volume);
         toast_until = SDL_GetTicks() + 1200;
      }
      if (now_us() - win_start_us >= 1000000ULL)
         stats_window_end(now_us());

      if ((!audio_ok || race_mute) && !opt_unlimited)   /* no audio clock: pace with the timer */
      {
         next_tick += (Uint32)(1000.0 / core_fps);

         if ((int)(next_tick - SDL_GetTicks()) > 0)
            SDL_Delay(next_tick - SDL_GetTicks());
         else
            next_tick = SDL_GetTicks();
      }
   }

   if (prof_path)
      prof_dump(prof_path);
   audio_close();
   cfg_save();
   rom_close();
#ifndef RACE_STANDALONE
   retro_deinit();
#endif
   SDL_Quit();
   return 0;
}

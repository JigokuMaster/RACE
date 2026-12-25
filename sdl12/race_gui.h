/*
 * Menu for race_sdl.c (included from it, not a separate translation unit).
 *
 * Opened with the "menu" key (Esc or m by default). Draws on a 320x240 surface with an embedded 8x12 font,
 * pauses emulation and audio while open, and returns to the game at the normal scale when closed.
 *   Resume / Load ROM (file browser) / Save state / Load state (10 slots) / Reset / Settings / Quit
 * Keys in the menu: up/down move, left/right change a value or slot, A (z, Return) select, B (x, Backspace) back,
 * menu key = back/resume, PgUp/PgDn page.
 */
#ifndef __SYMBIAN32__
#include <dirent.h>
#endif
#include <sys/stat.h>
#include "race_font.h"
#ifdef RACE_STANDALONE
#include "race_zip.h"
#endif
extern char retro_save_directory[2048];   /* core: directory of the .ngf flash saves */

/* layout is computed from the actual surface size (gui_layout): the font is drawn at an integer
 * multiple of 8x12 so the menu fits 320x240 as well as 640x480 or a portrait screen */
static int gfs = 1, gw = 320, gh = 240, grows = 14, glh = 14, gcols = 37, gtb = 20, gfh = 18;
#define GUI_ROWS grows
#define GUI_LH   glh
#define GUI_COLS gcols

static int rom_loaded;
static char cur_rom[1024];
static char browse_dir[512] = ".";
static int state_slot;
static char gui_status[48];
#define STATE_SLOTS 100
static int shot_n;                  /* next screenshot number to try */
static int thumb_slot = -2;         /* slot whose thumbnail is cached (-2 = nothing) */
static char toast_text[48];
static Uint32 toast_until;
static Uint32 c_bg, c_bar, c_sel, c_text, c_dim, c_white, c_title, c_status;

/* ---------------------------------------------------------------- core wrappers */
static void rom_close(void)
{
   if (!rom_loaded)
      return;
#ifdef RACE_STANDALONE
   race_unload();                   /* also flushes the flash save */
#else
   retro_reset();                   /* flashShutdown() for the old game; retro_unload_game does not do it */
   retro_unload_game();
#endif
   rom_loaded = 0;
}

/* ---------------------------------------------------------------- paths
 * POSIX: "/a/b".  Symbian: "E:\\Data\\RACE" (drive letter, either slash accepted); an empty browse_dir means
 * "list the drives".  The Symbian file server is reached through three C++ helpers in SDLAppLauncher.cpp. */
#ifdef __SYMBIAN32__
#define PSEP '\\'
#define IS_SEP(c) ((c) == '/' || (c) == '\\')
extern int race_sym_drives(char *out, int n);                         /* "CEF": letters of usable drives */
extern int race_sym_dir_exists(const char *path);
extern int race_sym_listdir(const char *path, char *out, int outsize); /* "name\n" / "name/\n" lines; -1 on error */
#else
#define PSEP '/'
#define IS_SEP(c) ((c) == '/')
#endif

static char *last_sep(const char *p)
{
   char *r = NULL;
   for (; *p; p++)
      if (IS_SEP(*p)) r = (char *)p;
   return r;
}

static const char *base_name(const char *p)
{
   const char *s = last_sep(p);
   return s ? s + 1 : p;
}

static int gui_dir_exists(const char *path)
{
#ifdef __SYMBIAN32__
   return path[0] && (strlen(path) <= 3 || race_sym_dir_exists(path));   /* "E:\\" is a drive root */
#else
   struct stat st;
   return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static void dir_of(const char *path, char *out, size_t n)
{
   char *p;
   snprintf(out, n, "%s", path);
   p = last_sep(out);
   if (!p) { snprintf(out, n, "."); return; }
#ifdef __SYMBIAN32__
   if (p == out + 2 && out[1] == ':') { out[3] = 0; return; }     /* "E:\\x.ngc" -> "E:\\" */
#endif
   if (p == out) out[1] = 0;
   else *p = 0;
}

static void path_join(char *out, size_t n, const char *dir, const char *name)
{
   size_t l = strlen(dir);
   if (l && IS_SEP(dir[l - 1])) snprintf(out, n, "%s%s", dir, name);
   else                         snprintf(out, n, "%s%c%s", dir, PSEP, name);
}

static int path_is_zip(const char *p)
{
   const char *e = strrchr(base_name(p), '.');
   return e && (e[1] | 32) == 'z' && (e[2] | 32) == 'i' && (e[3] | 32) == 'p' && !e[4];
}

/* Flash (battery) saves live in <rom folder>/sav next to the save states.  A save made by an older version in the
 * -S directory is copied there the first time. */
static void flash_dir_setup(const char *rom)
{
   char dir[600], sav[640], name[200], oldp[1300], newp[1300], *e;
   FILE *f, *g;
   dir_of(rom, dir, sizeof(dir));
   path_join(sav, sizeof(sav), dir, "sav");
   mkdir(sav, 0755);
   snprintf(retro_save_directory, sizeof(retro_save_directory), "%s%c", sav, PSEP);
   snprintf(name, sizeof(name), "%s", base_name(rom));
   e = strrchr(name, '.');
   if (e) *e = 0;
   strcat(name, ".ngf");
   path_join(newp, sizeof(newp), sav, name);
   f = fopen(newp, "rb");
   if (f) { fclose(f); return; }
   path_join(oldp, sizeof(oldp), save_dir, name);
   f = fopen(oldp, "rb");
   if (!f) return;
   g = fopen(newp, "wb");
   if (g)
   {
      char buf[1024];
      size_t n;
      while ((n = fread(buf, 1, sizeof(buf), f)) > 0) fwrite(buf, 1, n, g);
      fclose(g);
   }
   fclose(f);
}

#ifdef RACE_STANDALONE
static int rom_load_zip(const char *path)
{
   unsigned char *data;
   size_t size;
   char ext[8], msg[40], dir[600], base[200], file[220], name[900], *e;
   int ok;
   if (!zip_read_rom(path, &data, &size, ext, sizeof(ext), msg, sizeof(msg)))
   {
      snprintf(gui_status, sizeof(gui_status), "%s", msg);
      fprintf(stderr, "zip %s: %s\n", path, msg);
      return 0;
   }
   dir_of(path, dir, sizeof(dir));
   snprintf(base, sizeof(base), "%s", base_name(path));
   e = strrchr(base, '.');
   if (e) *e = 0;
   snprintf(file, sizeof(file), "%s.%s", base, ext);
   path_join(name, sizeof(name), dir, file);     /* the core derives the .ngf name from this */
   ok = race_load_mem(name, data, (int)size);
   free(data);
   return ok;
}
#endif

static int rom_load(const char *path)
{
   int ok;
   rom_close();
   trace_heap("rom_load");
   flash_dir_setup(path);
#ifdef RACE_STANDALONE
   ok = path_is_zip(path) ? rom_load_zip(path) : race_load(path);
#else
   if (path_is_zip(path))
   {
      snprintf(gui_status, sizeof(gui_status), "zip needs the standalone build");
      return 0;
   }
   {
      struct retro_game_info game;
      struct retro_system_av_info av;
      memset(&game, 0, sizeof(game));
      game.path = path;
      ok = retro_load_game(&game);
      if (ok)
      {
         retro_get_system_av_info(&av);
         if (av.timing.fps > 10.0) core_fps = av.timing.fps;
      }
   }
#endif
   trace_heap("rom_loaded");
   if (!ok)
   {
      fprintf(stderr, "cannot load %s\n", path);
      return 0;
   }
   rom_loaded = 1;
   shot_n = 0;
   thumb_slot = -2;
   snprintf(cur_rom, sizeof(cur_rom), "%s", path);
   dir_of(path, browse_dir, sizeof(browse_dir));
   return 1;
}

static void core_reset(void)
{
#ifdef RACE_STANDALONE
   race_reset();
#else
   retro_reset();
#endif
}

static size_t cs_size(void)
{
#ifdef RACE_STANDALONE
   return race_state_size();
#else
   return retro_serialize_size();
#endif
}
static int cs_store(void *buf, size_t n)
{
#ifdef RACE_STANDALONE
   (void)n; return race_state_store(buf);
#else
   return retro_serialize(buf, n);
#endif
}
static int cs_restore(const void *buf, size_t n)
{
#ifdef RACE_STANDALONE
   (void)n; return race_state_restore(buf);
#else
   return retro_unserialize(buf, n);
#endif
}

/* States live next to the game: <rom dir>/sav/<rom name>.stN, with a thumbnail <...>.stN.bmp beside it
 * (for a state picker later). */
static void state_path(char *out, size_t n, int slot)
{
   char dir[600], sav[640], name[128];
   const char *b = base_name(cur_rom);
   char *e;
   snprintf(name, sizeof(name), "%s", b);
   e = strrchr(name, '.');
   if (e) *e = 0;
   dir_of(cur_rom, dir, sizeof(dir));
   path_join(sav, sizeof(sav), dir, "sav");
   {
      char file[160];
      snprintf(file, sizeof(file), "%s.st%d", name, slot);
      path_join(out, n, sav, file);
   }
}

static void state_mkdir(void)
{
   char dir[600], sav[640];
   dir_of(cur_rom, dir, sizeof(dir));
   path_join(sav, sizeof(sav), dir, "sav");
   mkdir(sav, 0755);                 /* fails harmlessly when it exists */
}

/* 24-bit BMP of the last frame the core drew (RGB565, 160x152) */
static int bmp_write(const char *p)
{
   FILE *f;
   int x, y;
   unsigned char row[160 * 3], hdr[54];
   const unsigned w = 160, h = 152, rowbytes = 160 * 3, size = 54 + 160 * 3 * 152;
   if (!last_frame) return 0;
   f = fopen(p, "wb");
   if (!f) return 0;
   memset(hdr, 0, sizeof(hdr));
   hdr[0] = 'B'; hdr[1] = 'M';
   hdr[2] = size & 255; hdr[3] = (size >> 8) & 255; hdr[4] = (size >> 16) & 255;
   hdr[10] = 54; hdr[14] = 40;
   hdr[18] = w & 255; hdr[22] = h & 255;
   hdr[26] = 1; hdr[28] = 24;
   fwrite(hdr, 1, 54, f);
   for (y = (int)h - 1; y >= 0; y--)             /* bottom-up */
   {
      const uint16_t *s = (const uint16_t *)((const uint8_t *)last_frame + (size_t)y * last_pitch);
      for (x = 0; x < (int)w; x++)
      {
         unsigned c = s[x];
         unsigned r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
         row[x * 3 + 0] = (unsigned char)((b << 3) | (b >> 2));
         row[x * 3 + 1] = (unsigned char)((g << 2) | (g >> 4));
         row[x * 3 + 2] = (unsigned char)((r << 3) | (r >> 2));
      }
      fwrite(row, 1, rowbytes, f);
   }
   fclose(f);
   return 1;
}

static void state_thumb(const char *state_file)
{
   char p[1300];
   snprintf(p, sizeof(p), "%s.bmp", state_file);
   bmp_write(p);
}

/* Screenshot of the game picture (native 160x152, no scaling) to <rom dir>/shots/<rom>_NNN.bmp */
static void take_screenshot(void)
{
   char dir[600], shots[640], name[128], file[200], p[1000];
   char *e;
   FILE *f;
   if (!rom_loaded || !last_frame) return;
   snprintf(name, sizeof(name), "%s", base_name(cur_rom));
   e = strrchr(name, '.');
   if (e) *e = 0;
   dir_of(cur_rom, dir, sizeof(dir));
   path_join(shots, sizeof(shots), dir, "shots");
   mkdir(shots, 0755);               /* fails harmlessly when it exists */
   for (; shot_n < 10000; shot_n++)
   {
      snprintf(file, sizeof(file), "%s_%03d.bmp", name, shot_n);
      path_join(p, sizeof(p), shots, file);
      f = fopen(p, "rb");
      if (!f) break;
      fclose(f);
   }
   if (bmp_write(p))
   {
      shot_n++;
      snprintf(toast_text, sizeof(toast_text), "Saved %s", file);
      fprintf(stderr, "screenshot: %s\n", p);
   }
   else
      snprintf(toast_text, sizeof(toast_text), "Screenshot failed");
   toast_until = SDL_GetTicks() + 2000;
}

static int state_exists(int slot)
{
   char p[1200];
   FILE *f;
   if (!rom_loaded) return 0;
   state_path(p, sizeof(p), slot);
   f = fopen(p, "rb");
   if (f) fclose(f);
   return f != NULL;
}

/* A state file is a 76 byte header followed by the core's state blob:
 *   "RSTA", header version, core type (1 = C Z80, 2 = DrZ80), 2 spare, blob size (u32 LE),
 *   the first 64 bytes of the cartridge (its header: tells the game apart).
 * Checking it costs nothing (76 bytes). Files from older versions have no header and are accepted when they are
 * exactly one blob long (same as before). */
#define SH_SIZE 76
#ifdef DRZ80
#define SH_CORE 2
#else
#define SH_CORE 1
#endif
extern unsigned char mainrom[];           /* core: the cartridge image */

static void sh_make(unsigned char *h, size_t blob)
{
   memset(h, 0, SH_SIZE);
   memcpy(h, "RSTA", 4);
   h[4] = 1; h[5] = SH_CORE;
   h[8] = (unsigned char)blob; h[9] = (unsigned char)(blob >> 8);
   h[10] = (unsigned char)(blob >> 16); h[11] = (unsigned char)(blob >> 24);
   memcpy(h + 12, mainrom, 64);
}

/* 1 ok, -2 another game, -3 another build / format */
static int sh_check(const unsigned char *h, size_t blob)
{
   size_t n = (size_t)h[8] | ((size_t)h[9] << 8) | ((size_t)h[10] << 16) | ((size_t)h[11] << 24);
   if (h[4] != 1 || h[5] != SH_CORE || n != blob)
      return -3;
   if (memcmp(h + 12, mainrom, 64))
      return -2;
   return 1;
}

static int state_save(int slot)
{
   char p[1200];
   unsigned char hd[SH_SIZE];
   size_t sz = cs_size();
   void *buf = malloc(sz);
   FILE *f;
   int ok = 0;
   if (!buf) return 0;
   if (cs_store(buf, sz))
   {
      state_mkdir();
      state_path(p, sizeof(p), slot);
      f = fopen(p, "wb");
      sh_make(hd, sz);
      if (f) { ok = fwrite(hd, 1, SH_SIZE, f) == SH_SIZE && fwrite(buf, 1, sz, f) == sz; fclose(f); }
      if (ok) { state_thumb(p); thumb_slot = -2; }
   }
   free(buf);
   return ok;
}

static int state_load(int slot)      /* 1 ok, 0 failed, -1 no such file, -2 other game, -3 other build */
{
   char p[1200];
   unsigned char hd[SH_SIZE];
   size_t sz = cs_size();
   void *buf = malloc(sz);
   FILE *f;
   long fsz;
   int ok = 0;
   if (!buf) return 0;
   state_path(p, sizeof(p), slot);
   f = fopen(p, "rb");
   if (!f) { free(buf); return -1; }
   fseek(f, 0, SEEK_END);
   fsz = ftell(f);
   fseek(f, 0, SEEK_SET);
   if ((size_t)fsz == sz + SH_SIZE)                       /* with header */
   {
      if (fread(hd, 1, SH_SIZE, f) == SH_SIZE && !memcmp(hd, "RSTA", 4))
      {
         ok = sh_check(hd, sz);
         if (ok == 1)
            ok = (fread(buf, 1, sz, f) == sz && cs_restore(buf, sz)) ? 1 : 0;
      }
   }
   else if ((size_t)fsz == sz)                            /* older file: raw blob */
      ok = (fread(buf, 1, sz, f) == sz && cs_restore(buf, sz)) ? 1 : 0;
   else                                                   /* other size: other core build (e.g. C Z80 vs DrZ80) */
      ok = -3;
   fclose(f);
   free(buf);
   return ok;
}

/* ---------------------------------------------------------------- settings file */
static int cfg_mute;
static void cfg_path(char *out, size_t n) { path_join(out, n, save_dir, "race_sdl.cfg"); }

static void cfg_load(void)
{
   char p[1200], line[600], key[32], val[560];
   int ver = 0;               /* files from before cfgver 2 keep the new defaults for volume and idle skip */
   FILE *f;
   cfg_path(p, sizeof(p));
   f = fopen(p, "r");
   if (!f) return;
   while (fgets(line, sizeof(line), f))
   {
      int v;
      if (sscanf(line, "%31s %559[^\r\n]", key, val) != 2) continue;
      v = atoi(val);
      if (!strcmp(key, "cfgver"))         ver = v;
      else if (!strcmp(key, "scale"))     scale_mode = (v < 0 || v > 3) ? 1 : v;
      else if (!strcmp(key, "mute"))      cfg_mute = v != 0;
      else if (!strcmp(key, "frameskip")) opt_frameskip = v != 0;
      else if (!strcmp(key, "vskip"))     opt_vskip = (v < 1 || v > 4) ? 1 : v;
      else if (!strcmp(key, "idle"))      { if (ver >= 2) opt_noidle = !v; }
      else if (!strcmp(key, "smooth"))    opt_smooth = (v < 0 || v > 2) ? 1 : v;
      else if (!strcmp(key, "fps"))       opt_fps = v != 0;
      else if (!strcmp(key, "volume"))    { if (ver >= 2) opt_volume = (v < 0 || v > 10) ? 4 : v; }
      else if (!strcmp(key, "rate"))      { if (rate_valid(v)) core_rate = v; }
      else if (!strcmp(key, "slot"))      state_slot = (v < 0 || v >= STATE_SLOTS) ? 0 : v;
      else if (!strcmp(key, "dir"))       snprintf(browse_dir, sizeof(browse_dir), "%s", val);
   }
   fclose(f);
}

static void cfg_save(void)
{
   char p[1200];
   FILE *f;
   cfg_path(p, sizeof(p));
   f = fopen(p, "w");
   if (!f) return;
   fprintf(f, "cfgver 2\nrate %d\nsmooth %d\nscale %d\nmute %d\nvolume %d\nframeskip %d\nvskip %d\nidle %d\nfps %d\nslot %d\ndir %s\n",
           core_rate, opt_smooth, scale_mode, audio_ok ? race_mute : cfg_mute, opt_volume, opt_frameskip, opt_vskip,
           race_idle_skip, opt_fps, state_slot, browse_dir);
   fclose(f);
}

/* ---------------------------------------------------------------- drawing */
enum { K_NONE, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_BACK, K_MENU, K_PGUP, K_PGDN };
typedef const char *(*gui_get_fn)(int i, int *dim);

static void gui_colors(void)
{
   SDL_PixelFormat *f = screen->format;
   c_bg     = SDL_MapRGB(f, 14, 20, 40);
   c_bar    = SDL_MapRGB(f, 30, 44, 90);
   c_sel    = SDL_MapRGB(f, 52, 96, 176);
   c_text   = SDL_MapRGB(f, 210, 214, 224);
   c_dim    = SDL_MapRGB(f, 110, 118, 140);
   c_white  = SDL_MapRGB(f, 255, 255, 255);
   c_title  = SDL_MapRGB(f, 255, 214, 96);
   c_status = SDL_MapRGB(f, 140, 230, 140);
}

static void toast_draw(void)
{
   const char *t = toast_text;
   int len, maxc, x0, y0, i, j, r, b;
   if (!t[0]) return;
   if ((int)(toast_until - SDL_GetTicks()) <= 0) { toast_text[0] = 0; return; }
   maxc = (dst_w - 4) / FONT_W;
   if ((int)strlen(t) > maxc) t = strncmp(t, "Saved", 5) ? t : "Screenshot saved";
   len = (int)strlen(t);
   if (len > maxc) len = maxc;
   x0 = dst_x + 2;
   y0 = dst_y + dst_h - FONT_H - 4;
   for (j = 0; j < FONT_H + 2; j++)
      for (i = 0; i < len * FONT_W + 4; i++)
         put_px(x0 + i - 2, y0 + j - 1, black);
   for (; len > 0; t++, x0 += FONT_W, len--)
   {
      int ch = (unsigned char)*t;
      if (ch < 32 || ch > 126) continue;
      for (r = 0; r < FONT_H; r++)
         for (b = 0; b < FONT_W; b++)
            if (font8x12[ch - 32][r] & (0x80u >> b))
               put_px(x0 + b, y0 + r, white);
   }
}

/* Font scale = the largest integer k such that the 8x12 font at k still leaves >= 8 list rows and >= 28 columns:
 * 240x320 -> 1, 320x240 -> 1, 640x360 / 800x352 (E7, N97, E90) -> 2, 640x480 (E6) -> 2, bigger screens -> more. */
static void gui_layout(void)
{
   int k;
   gw = screen->w; gh = screen->h;
   gfs = 1;
   for (k = 1; k <= 8; k++)
   {
      int rows = (gh - (20 + 18 + 8) * k) / (14 * k);
      int cols = (gw - 16 * k) / (FONT_W * k);
      if (rows >= 8 && cols >= 28) gfs = k;
   }
   glh = 14 * gfs;
   gtb = 20 * gfs;
   gfh = 18 * gfs;
   grows = (gh - gtb - gfh - 8 * gfs) / glh;
   if (grows < 4) grows = 4;
   gcols = (gw - 16 * gfs) / (FONT_W * gfs);
   if (gcols < 20) gcols = 20;
}

static void gui_text(int x, int y, const char *s, Uint32 c, int maxc)
{
   for (; *s && maxc > 0; s++, x += FONT_W * gfs, maxc--)
   {
      int ch = (unsigned char)*s, r, b, i, j;
      const unsigned char *g;
      if (ch < 32 || ch > 126) continue;
      g = font8x12[ch - 32];
      for (r = 0; r < FONT_H; r++)
      {
         unsigned v = g[r];
         if (!v) continue;
         for (b = 0; b < FONT_W; b++)
            if (v & (0x80u >> b))
               for (j = 0; j < gfs; j++)
                  for (i = 0; i < gfs; i++)
                     put_px(x + b * gfs + i, y + r * gfs + j, c);
      }
   }
}

static void gui_rect(int x, int y, int w, int h, Uint32 c)
{
   SDL_Rect r;
   r.x = (Sint16)x; r.y = (Sint16)y; r.w = (Uint16)w; r.h = (Uint16)h;
   SDL_FillRect(screen, &r, c);
}

static void gui_present(void)
{
   if (SDL_MUSTLOCK(screen)) SDL_UnlockSurface(screen);
   if (screen->flags & SDL_HWSURFACE) SDL_Flip(screen);
   else SDL_UpdateRect(screen, 0, 0, 0, 0);
}

/* ---- list drawing: long texts scroll (title and the selected row), optional extra area under the list ---- */
typedef void (*gui_extra_fn)(int ytop, int ybottom);
static Uint32 gui_t0;               /* start of the current wait: scrolling restarts at every key */
static int gui_anim;                /* last drawing had a scrolling text: the wait loop redraws periodically */
static struct { const char *title; gui_get_fn get; int n, sel, top; const char *hint; gui_extra_fn extra; int valid; } gl;

static void gui_text_fit(int x, int y, const char *s, Uint32 c, int maxc, int scroll)
{
   int len = (int)strlen(s);
   if (len <= maxc || !scroll)
   {
      gui_text(x, y, s, c, maxc);
      return;
   }
   {
      Uint32 over = (Uint32)(len - maxc), walk = over * 140u, cyc = 900u + walk + 900u;
      Uint32 m = (SDL_GetTicks() - gui_t0) % cyc;
      int off = m < 900u ? 0 : (m < 900u + walk ? (int)((m - 900u) / 140u) : (int)over);
      gui_anim = 1;
      gui_text(x, y, s + off, c, maxc);
   }
}

static void gui_draw_list_x(const char *title, gui_get_fn get, int n, int sel, int top, const char *hint,
                            gui_extra_fn extra)
{
   int i, mx = 8 * gfs, y0 = gtb + 4 * gfs, ty = (glh - FONT_H * gfs) / 2;
   gl.title = title; gl.get = get; gl.n = n; gl.sel = sel; gl.top = top; gl.hint = hint; gl.extra = extra;
   gl.valid = 1;
   gui_anim = 0;
   /* all rectangles first (FillRect on a locked surface is not safe on every driver), then the text */
   gui_rect(0, 0, gw, gh, c_bg);
   gui_rect(0, 0, gw, gtb, c_bar);
   gui_rect(0, gh - gfh, gw, gfh, c_bar);
   if (sel >= top && sel < top + grows && sel < n)
      gui_rect(4 * gfs, y0 + (sel - top) * glh, gw - 8 * gfs, glh, c_sel);
   if (SDL_MUSTLOCK(screen) && SDL_LockSurface(screen) < 0)
      return;
   gui_text_fit(mx, (gtb - FONT_H * gfs) / 2, title, c_title, gcols, 1);
   for (i = 0; i < grows && top + i < n; i++)
   {
      int dim = 0;
      const char *s = get(top + i, &dim);
      gui_text_fit(mx, y0 + i * glh + ty, s, top + i == sel ? c_white : (dim ? c_dim : c_text),
                   gcols - 2, top + i == sel);
   }
   if (top > 0)            gui_text(gw - 10 * gfs, y0 + ty, "^", c_white, 1);
   if (top + grows < n)    gui_text(gw - 10 * gfs, y0 + (grows - 1) * glh + ty, "v", c_white, 1);
   if (extra)
      extra(y0 + (n < grows ? n : grows) * glh + 4 * gfs, gh - gfh - 4 * gfs);
   {
      int fy = gh - gfh + (gfh - FONT_H * gfs) / 2;
      if (gui_status[0]) gui_text(mx, fy, gui_status, c_status, gcols);
      else               gui_text(mx, fy, hint, c_dim, gcols);
   }
   gui_present();
}

static void gui_draw_list(const char *title, gui_get_fn get, int n, int sel, int top, const char *hint)
{
   gui_draw_list_x(title, get, n, sel, top, hint, NULL);
}

static int key_has(int action, int sym)
{
   int k;
   for (k = 0; k < nbind[action]; k++)
      if (bind[action][k] == sym) return 1;
   return 0;
}

static int gui_key(int sym)
{
   if (key_has(A_MENU, sym))   return K_MENU;
   if (key_has(A_UP, sym)    || sym == SDLK_UP)    return K_UP;
   if (key_has(A_DOWN, sym)  || sym == SDLK_DOWN)  return K_DOWN;
   if (key_has(A_LEFT, sym)  || sym == SDLK_LEFT)  return K_LEFT;
   if (key_has(A_RIGHT, sym) || sym == SDLK_RIGHT) return K_RIGHT;
   if (key_has(A_A, sym)     || sym == SDLK_RETURN || sym == SDLK_KP_ENTER) return K_OK;
   if (key_has(A_B, sym)     || sym == SDLK_BACKSPACE) return K_BACK;
   if (sym == SDLK_PAGEUP)   return K_PGUP;
   if (sym == SDLK_PAGEDOWN) return K_PGDN;
   return K_NONE;
}

/* returns a K_ code, or -1 when the window is closed */
static int gui_wait_key(void)
{
   SDL_Event ev;
   Uint32 lastdraw = gui_t0 = SDL_GetTicks();
   for (;;)
   {
      while (SDL_PollEvent(&ev))
      {
         if (ev.type == SDL_QUIT) { quit_flag = 1; return -1; }
         if (ev.type == SDL_KEYDOWN)
         {
            int k = gui_key(ev.key.keysym.sym);
            if (k != K_NONE) return k;
         }
      }
      if (gui_anim && gl.valid && SDL_GetTicks() - lastdraw >= 80)    /* scrolling text */
      {
         lastdraw = SDL_GetTicks();
         gui_draw_list_x(gl.title, gl.get, gl.n, gl.sel, gl.top, gl.hint, gl.extra);
      }
      SDL_Delay(15);
   }
}

static void gui_nav(int k, int *sel, int n)
{
   if (k == K_UP)        *sel = *sel > 0 ? *sel - 1 : n - 1;
   else if (k == K_DOWN) *sel = *sel < n - 1 ? *sel + 1 : 0;
   else if (k == K_PGUP) { *sel -= GUI_ROWS; if (*sel < 0) *sel = 0; }
   else if (k == K_PGDN) { *sel += GUI_ROWS; if (*sel > n - 1) *sel = n - 1; }
}

static void gui_fix_scroll(int sel, int *top, int n)
{
   if (sel < *top) *top = sel;
   if (sel >= *top + GUI_ROWS) *top = sel - GUI_ROWS + 1;
   if (*top > n - GUI_ROWS) *top = n - GUI_ROWS;
   if (*top < 0) *top = 0;
}

/* ---------------------------------------------------------------- ROM browser */
struct fent { char name[100]; int dir; };
#define MAX_FENT 512
static struct fent fl[MAX_FENT];
static int fn;
static int fl_up;                     /* 1 if entry 0 is ".." */

static int lc(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static int ci_cmp(const char *a, const char *b)
{
   while (*a && lc((unsigned char)*a) == lc((unsigned char)*b)) { a++; b++; }
   return lc((unsigned char)*a) - lc((unsigned char)*b);
}

static int fent_cmp(const void *pa, const void *pb)
{
   const struct fent *a = (const struct fent *)pa, *b = (const struct fent *)pb;
   if (a->dir != b->dir) return b->dir - a->dir;      /* directories first */
   return ci_cmp(a->name, b->name);
}

static int is_rom_name(const char *n)
{
   const char *e = strrchr(n, '.');
   if (!e) return 0;
   e++;
   return !ci_cmp(e, "ngp") || !ci_cmp(e, "ngc") || !ci_cmp(e, "ngpc") || !ci_cmp(e, "npc") || !ci_cmp(e, "zip");
}

static void fl_add(const char *name, int dir)
{
   if (fn >= MAX_FENT || strlen(name) >= sizeof(fl[0].name)) return;
   snprintf(fl[fn].name, sizeof(fl[fn].name), "%s", name);
   fl[fn].dir = dir;
   fn++;
}

static void browse_scan(void)
{
   fn = 0;
   fl_up = 0;
#ifdef __SYMBIAN32__
   if (!browse_dir[0])               /* virtual root: the drives */
   {
      char letters[40];
      int i, n = race_sym_drives(letters, sizeof(letters));
      for (i = 0; i < n; i++)
      {
         char d[3];
         d[0] = letters[i]; d[1] = ':'; d[2] = 0;
         fl_add(d, 1);
      }
      if (!fn) snprintf(gui_status, sizeof(gui_status), "no drives found");
      return;
   }
   fl_add("..", 1);
   fl_up = 1;
   {
      static char buf[16384];
      char *p = buf, *nl;
      int r = race_sym_listdir(browse_dir, buf, sizeof(buf) - 1);
      if (r < 0)
      {
         snprintf(gui_status, sizeof(gui_status), "cannot read directory");
         return;
      }
      buf[sizeof(buf) - 1] = 0;
      while (*p && (nl = strchr(p, '\n')) != NULL)
      {
         size_t l;
         *nl = 0;
         l = strlen(p);
         if (l && p[l - 1] == '/') { p[l - 1] = 0; if (p[0] && p[0] != '.') fl_add(p, 1); }
         else if (l && p[0] != '.' && is_rom_name(p)) fl_add(p, 0);
         p = nl + 1;
      }
   }
#else
   {
      DIR *d = opendir(browse_dir);
      struct dirent *de;
      fl_add("..", 1);
      fl_up = 1;
      if (!d)
      {
         snprintf(gui_status, sizeof(gui_status), "cannot read directory");
         return;
      }
      while ((de = readdir(d)) != NULL && fn < MAX_FENT)
      {
         char p[700];
         struct stat st;
         if (de->d_name[0] == '.') continue;
         path_join(p, sizeof(p), browse_dir, de->d_name);
         if (stat(p, &st) != 0) continue;
         if (S_ISDIR(st.st_mode)) fl_add(de->d_name, 1);
         else if (is_rom_name(de->d_name)) fl_add(de->d_name, 0);
      }
      closedir(d);
   }
#endif
   qsort(fl + fl_up, (size_t)(fn - fl_up), sizeof(fl[0]), fent_cmp);
}

/* one level up; `from` receives the name of the directory we left (to re-select it) */
static void browse_up(char *from, size_t n)
{
   size_t l = strlen(browse_dir);
   char *p;
   from[0] = 0;
#ifdef __SYMBIAN32__
   if (!browse_dir[0]) return;
   while (l > 3 && IS_SEP(browse_dir[l - 1])) browse_dir[--l] = 0;     /* "E:\\a\\" -> "E:\\a" */
   if (l <= 3)                                                         /* "E:\\" or "E:" -> drive list */
   {
      snprintf(from, n, "%c:", browse_dir[0]);
      browse_dir[0] = 0;
      return;
   }
   p = last_sep(browse_dir);
   if (!p) { browse_dir[0] = 0; return; }
   snprintf(from, n, "%s", p + 1);
   if (p == browse_dir + 2) browse_dir[3] = 0;                         /* back to "E:\\" */
   else *p = 0;
#else
   if (!strcmp(browse_dir, "/")) return;
   if (!strcmp(browse_dir, "."))
   {
      snprintf(browse_dir, sizeof(browse_dir), "..");
      return;
   }
   if (l >= 2 && !strcmp(browse_dir + l - 2, ".."))
   {
      if (l + 4 < sizeof(browse_dir)) strcat(browse_dir, "/..");
      return;
   }
   p = last_sep(browse_dir);
   if (!p)
   {
      snprintf(from, n, "%s", browse_dir);
      snprintf(browse_dir, sizeof(browse_dir), ".");
      return;
   }
   snprintf(from, n, "%s", p + 1);
   if (p == browse_dir) p[1] = 0;
   else *p = 0;
#endif
}

static void browse_enter(const char *name)
{
   char p[700];
#ifdef __SYMBIAN32__
   if (!browse_dir[0])               /* from the drive list: "E:" -> "E:\\" */
   {
      snprintf(browse_dir, sizeof(browse_dir), "%s\\", name);
      return;
   }
#endif
   path_join(p, sizeof(p), browse_dir, name);
   snprintf(browse_dir, sizeof(browse_dir), "%s", p);
}

static const char *bw_get(int i, int *dim)
{
   static char b[120];
   (void)dim;
   if (fl[i].dir) snprintf(b, sizeof(b), "[%s]", fl[i].name);
   else           snprintf(b, sizeof(b), "%s", fl[i].name);
   return b;
}

/* start folder: \Data\RACE on E:, F: or C: (Symbian), else wherever we were */
static void browse_default(void)
{
#ifdef __SYMBIAN32__
   static const char *c[3] = { "E:\\Data\\RACE", "F:\\Data\\RACE", "C:\\Data\\RACE" };
   int i;
   for (i = 0; i < 3; i++)
      if (race_sym_dir_exists(c[i])) { snprintf(browse_dir, sizeof(browse_dir), "%s", c[i]); return; }
   browse_dir[0] = 0;                /* none found: show the drives */
#else
   if (!gui_dir_exists(browse_dir))
      snprintf(browse_dir, sizeof(browse_dir), ".");
#endif
}

/* returns 1 if a game was loaded */
static int gui_browser(void)
{
   int sel = 0, top = 0, k, loaded = 0;
   char title[600], from[100];
   gui_status[0] = 0;
   if (browse_dir[0] && !gui_dir_exists(browse_dir)) browse_default();
   browse_scan();
   for (;;)
   {
      int len;
      const char *shown = browse_dir[0] ? browse_dir : "Drives";
      gui_fix_scroll(sel, &top, fn);
      len = (int)strlen(shown);
      snprintf(title, sizeof(title), "%s", shown);
      (void)len;
      gui_draw_list(title, bw_get, fn, sel, top,
                    gcols < 34 ? "A:open B:back </>:dir" : "A:open  B:back  Left:up dir  Right:enter");
      k = gui_wait_key();
      if (k < 0) break;
      gui_status[0] = 0;
      gui_nav(k, &sel, fn ? fn : 1);
      if (k == K_RIGHT)                 /* Right enters a folder (like Return); on a ROM it does nothing */
      {
         if (fn && (fl[sel].dir || (fl_up && sel == 0))) k = K_OK;
         else continue;
      }
      if (k == K_BACK || k == K_MENU) break;
      if (!fn && k != K_LEFT) continue;
      if (k == K_LEFT || (k == K_OK && fl_up && sel == 0))
      {
         browse_up(from, sizeof(from));
         browse_scan();
         sel = 0;
         for (k = fl_up; k < fn; k++) if (!strcmp(fl[k].name, from)) sel = k;
      }
      else if (k == K_OK)
      {
         if (fl[sel].dir)
         {
            browse_enter(fl[sel].name);
            browse_scan();
            sel = 0; top = 0;
         }
         else
         {
            char p[700];
            path_join(p, sizeof(p), browse_dir, fl[sel].name);
            snprintf(gui_status, sizeof(gui_status), "loading...");
            gui_draw_list(title, bw_get, fn, sel, top, "");
            gui_status[0] = 0;
            if (rom_load(p)) { loaded = 1; break; }
            if (!gui_status[0] || !strcmp(gui_status, "loading..."))
               snprintf(gui_status, sizeof(gui_status), "cannot load that file");
         }
      }
   }
   return loaded;
}

/* ---------------------------------------------------------------- key mapping */
/* Stored as lines "action sdlkeycode" in <save dir>/race_sdl.keys (same format as the -k file).
 * Pressing a key assigns it as the only key of that action and takes it away from the other actions.
 * Navigation here always works with the arrow keys, Return and Backspace as well, so a bad mapping cannot lock you out. */
#define KEY_ITEMS 13
static const int key_order[KEY_ITEMS] = { A_UP, A_DOWN, A_LEFT, A_RIGHT, A_A, A_B, A_OPTION, A_MENU, A_QUIT, A_SCALE, A_SHOT, A_VOLUP, A_VOLDN };
static const char *const key_label[KEY_ITEMS] =
   { "Up", "Down", "Left", "Right", "Button A", "Button B", "Option", "Menu", "Quit", "Screen size", "Screenshot", "Volume up", "Volume down" };
enum { KS_RESET = KEY_ITEMS, KS_BACK, KS_COUNT };

static void keys_file(char *out, size_t n) { path_join(out, n, save_dir, "race_sdl.keys"); }

static void keys_load(void)
{
   char p[1200];
   keys_file(p, sizeof(p));
   bind_load(p, 1);
}

static void keys_save(void)
{
   char p[1200];
   FILE *f;
   int a, k;
   keys_file(p, sizeof(p));
   f = fopen(p, "w");
   if (!f) { snprintf(gui_status, sizeof(gui_status), "cannot write key file"); return; }
   for (a = 0; a < A_COUNT; a++)
      for (k = 0; k < nbind[a]; k++)
         fprintf(f, "%s %d\n", action_name[a], bind[a][k]);
   fclose(f);
}

static const char *key_name(int sym)
{
   static char b[40];
   const char *n = SDL_GetKeyName((SDLKey)sym);
   if (!n || !n[0] || !strcmp(n, "unknown key")) snprintf(b, sizeof(b), "#%d", sym);
   else snprintf(b, sizeof(b), "%s", n);
   return b;
}

static const char *ks_get(int i, int *dim)
{
   static char b[80];
   *dim = 0;
   if (i < KEY_ITEMS)
   {
      int a = key_order[i];
      if (nbind[a] == 0) snprintf(b, sizeof(b), "%-12s(none)", key_label[i]);
      else if (nbind[a] == 1) snprintf(b, sizeof(b), "%-12s%s", key_label[i], key_name(bind[a][0]));
      else
      {
         char first[40];
         snprintf(first, sizeof(first), "%s", key_name(bind[a][0]));
         snprintf(b, sizeof(b), "%-12s%s +%d", key_label[i], first, nbind[a] - 1);
      }
      return b;
   }
   return i == KS_RESET ? "Reset to defaults" : "Back";
}

static const char *kp_line[3];
static const char *kp_get(int i, int *dim) { *dim = 0; return kp_line[i]; }

/* waits up to 8 s for a key. returns the SDL key code, -1 on timeout, -2 if the window was closed */
static int gui_capture_key(const char *label)
{
   char l2[48], l3[48];
   SDL_Event ev;
   Uint32 t0, last = 0xFFFFFFFFu;
   snprintf(l2, sizeof(l2), "for  %s", label);
   kp_line[0] = "Press the new key";
   kp_line[1] = l2;
   kp_line[2] = l3;
   SDL_EnableKeyRepeat(0, 0);                      /* a held Select key must not be captured by its own repeat */
   SDL_Delay(150);
   while (SDL_PollEvent(&ev)) { }
   t0 = SDL_GetTicks();
   for (;;)
   {
      Uint32 left = SDL_GetTicks() - t0;
      if (left >= 8000) { SDL_EnableKeyRepeat(300, 70); return -1; }
      if (left / 1000 != last)
      {
         last = left / 1000;
         snprintf(l3, sizeof(l3), "(cancels in %d s)", 8 - (int)last);
         gui_draw_list("Key mapping", kp_get, 3, -1, 0, "");
      }
      while (SDL_PollEvent(&ev))
      {
         if (ev.type == SDL_QUIT) { quit_flag = 1; return -2; }
         if (ev.type == SDL_KEYDOWN)
         {
            SDL_EnableKeyRepeat(300, 70);
            return (int)ev.key.keysym.sym;
         }
      }
      SDL_Delay(20);
   }
}

static void key_assign(int action, int sym)
{
   int a, k, j;
   for (a = 0; a < A_COUNT; a++)
   {
      if (a == action) continue;
      for (k = 0; k < nbind[a]; k++)
         if (bind[a][k] == sym)
         {
            if (a == A_MENU && nbind[a] == 1)       /* never leave the menu unreachable */
            {
               snprintf(gui_status, sizeof(gui_status), "that is the only Menu key");
               return;
            }
         }
   }
   for (a = 0; a < A_COUNT; a++)
   {
      if (a == action) continue;
      for (k = 0, j = 0; k < nbind[a]; k++)
         if (bind[a][k] != sym) bind[a][j++] = bind[a][k];
      nbind[a] = j;
   }
   bind[action][0] = sym;
   nbind[action] = 1;
   keys_save();
}

static void gui_keys(void)
{
   int sel = 0, top = 0, k;
   gui_status[0] = 0;
   for (;;)
   {
      gui_fix_scroll(sel, &top, KS_COUNT);
      gui_draw_list("Key mapping", ks_get, KS_COUNT, sel, top, "A:change  B:back");
      k = gui_wait_key();
      if (k < 0 || k == K_BACK || k == K_MENU) break;
      gui_status[0] = 0;
      gui_nav(k, &sel, KS_COUNT);
      if (k != K_OK) continue;
      if (sel == KS_BACK) break;
      if (sel == KS_RESET)
      {
         char p[1200];
         memset(nbind, 0, sizeof(nbind));
         bind_defaults();
         keys_file(p, sizeof(p));
         remove(p);
         snprintf(gui_status, sizeof(gui_status), "defaults restored");
      }
      else
      {
         int sym = gui_capture_key(key_label[sel]);
         if (sym == -2) break;
         if (sym >= 0) key_assign(key_order[sel], sym);
      }
   }
}

/* ---------------------------------------------------------------- settings */
enum { ST_SCALE, ST_SMOOTH, ST_SOUND, ST_VOLUME, ST_RATE, ST_FSKIP, ST_VSKIP, ST_IDLE, ST_FPS, ST_KEYS, ST_BACK, ST_COUNT };

static const char *onoff(int v) { return v ? "On" : "Off"; }

/* "Label      < value >" with the value column pulled in on narrow screens (240 px = 28 columns) */
static void st_line(char *b, size_t n, const char *label, const char *val)
{
   int lw = 18, vl = (int)strlen(val);
   if (lw + vl + 4 > gcols) lw = gcols - vl - 4;
   if (lw < (int)strlen(label) + 1) lw = (int)strlen(label) + 1;
   snprintf(b, n, "%-*s< %s >", lw, label, val);
}

static const char *st_get(int i, int *dim)
{
   static char b[64], v[24];
   const int narrow = gcols < 38;
   static const char *scl[4] = { "1x (160x152)", "1.5x (240x228)", "Full screen", "Fit (aspect)" };
   static const char *scs[4] = { "1x", "1.5x", "Full", "Fit" };
   *dim = 0;
   switch (i)
   {
      case ST_SCALE: st_line(b, sizeof(b), "Screen size", (narrow ? scs : scl)[scale_mode]); break;
      case ST_SMOOTH: st_line(b, sizeof(b), "Smoothing", opt_smooth == 0 ? "Off" : opt_smooth == 1 ? (narrow ? "Big" : "Full/Fit") : "All"); break;
      case ST_SOUND:
         if (!audio_ok) { *dim = 1; snprintf(b, sizeof(b), narrow ? "Sound  (no audio)" : "Sound             (no audio device)"); }
         else st_line(b, sizeof(b), "Sound", onoff(!race_mute));
         break;
      case ST_VOLUME: snprintf(v, sizeof(v), "%d", opt_volume); st_line(b, sizeof(b), "Volume", v); break;
      case ST_RATE:
#ifdef RACE_STANDALONE
         snprintf(v, sizeof(v), "%d Hz", core_rate); st_line(b, sizeof(b), "Audio rate", v);
#else
         snprintf(v, sizeof(v), "%d Hz", core_rate); st_line(b, sizeof(b), "Audio rate", v); *dim = 1;
#endif
         break;
      case ST_FSKIP: st_line(b, sizeof(b), "Auto frameskip", onoff(opt_frameskip)); break;
      case ST_VSKIP: if (opt_vskip == 1) snprintf(v, sizeof(v), "All"); else snprintf(v, sizeof(v), "1 of %d", opt_vskip); st_line(b, sizeof(b), "Draw frames", v); break;
      case ST_IDLE:  st_line(b, sizeof(b), "Idle-loop skip", onoff(race_idle_skip)); break;
      case ST_FPS:   st_line(b, sizeof(b), "FPS counter", onoff(opt_fps)); break;
      case ST_KEYS:  snprintf(b, sizeof(b), "Key mapping..."); break;
      default:       snprintf(b, sizeof(b), "Back"); break;
   }
   return b;
}

static void st_change(int i, int dir)
{
   switch (i)
   {
      case ST_SCALE: scale_mode = (scale_mode + dir + 4) % 4; break;
      case ST_SMOOTH: opt_smooth = (opt_smooth + dir + 3) % 3; break;
      case ST_SOUND: if (audio_ok) race_mute = !race_mute; break;
      case ST_VOLUME:
         opt_volume += dir;
         if (opt_volume < 0) opt_volume = 0;
         if (opt_volume > 10) opt_volume = 10;
         volume_apply();
         break;
      case ST_RATE:
      {
         int k, cur = 0;
         for (k = 0; k < RATE_N; k++)
            if (rate_tab[k] == core_rate) cur = k;
         audio_set_rate(rate_tab[(cur + dir + RATE_N) % RATE_N]);
         break;
      }
      case ST_FSKIP: opt_frameskip = !opt_frameskip; var_update = 1; break;
      case ST_VSKIP: opt_vskip = ((opt_vskip - 1 + dir + 4) % 4) + 1; break;
      case ST_IDLE:  race_idle_skip = !race_idle_skip; break;
      case ST_FPS:   opt_fps = !opt_fps; break;
      default: break;
   }
}

static void gui_settings(void)
{
   int sel = 0, top = 0, k;
   gui_status[0] = 0;
   for (;;)
   {
      gui_fix_scroll(sel, &top, ST_COUNT);
      gui_draw_list("Settings", st_get, ST_COUNT, sel, top, "Left/Right:change  B:back");
      k = gui_wait_key();
      if (k < 0 || k == K_BACK || k == K_MENU) break;
      gui_nav(k, &sel, ST_COUNT);
      if (k == K_LEFT)  st_change(sel, -1);
      if (k == K_RIGHT) st_change(sel, +1);
      if (k == K_OK)
      {
         if (sel == ST_BACK) break;
         if (sel == ST_KEYS) { gui_keys(); continue; }
         st_change(sel, +1);
      }
   }
   cfg_save();
}

/* ---------------------------------------------------------------- main menu */
enum { MM_RESUME, MM_LOAD_ROM, MM_SAVE, MM_LOAD, MM_RESET, MM_SETTINGS, MM_QUIT, MM_COUNT };

static const char *mm_get(int i, int *dim)
{
   static char b[64];
   *dim = (!rom_loaded && (i == MM_RESUME || i == MM_SAVE || i == MM_LOAD || i == MM_RESET));
   switch (i)
   {
      case MM_RESUME:   return "Resume game";
      case MM_LOAD_ROM: return "Load ROM...";
      case MM_SAVE:
      case MM_LOAD:
         snprintf(b, sizeof(b), gcols < 34 ? "%s state < %d > %s" : "%s state   < slot %d >  %s", i == MM_SAVE ? "Save" : "Load", state_slot,
                  rom_loaded ? (state_exists(state_slot) ? "(used)" : "(empty)") : "");
         return b;
      case MM_RESET:    return "Reset game";
      case MM_SETTINGS: return "Settings...";
      default:          return "Quit";
   }
}

/* thumbnail of the selected slot under the list (nearest-neighbour scaled to the free area) */
static uint16_t thumb[160 * 152];
static int thumb_ok;

static void thumb_load(int slot)
{
   char p[1300];
   FILE *f;
   unsigned char hdr[54], row[160 * 3];
   int x, y;
   thumb_slot = slot;
   thumb_ok = 0;
   state_path(p, 1200, slot);
   strcat(p, ".bmp");
   f = fopen(p, "rb");
   if (!f) return;
   if (fread(hdr, 1, 54, f) == 54 && hdr[0] == 'B' && hdr[1] == 'M' && hdr[28] == 24 &&
       (hdr[18] | (hdr[19] << 8)) == 160 && (hdr[22] | (hdr[23] << 8)) == 152 && hdr[10] == 54)
   {
      for (y = 151; y >= 0; y--)
      {
         if (fread(row, 1, sizeof(row), f) != sizeof(row)) break;
         for (x = 0; x < 160; x++)
            thumb[y * 160 + x] = (uint16_t)(((row[x * 3 + 2] >> 3) << 11) | ((row[x * 3 + 1] >> 2) << 5) | (row[x * 3] >> 3));
      }
      thumb_ok = y < 0;
   }
   fclose(f);
}

static void mm_extra(int yt, int yb)
{
   int aw = gw - 8 * gfs, ah = yb - yt, dw, dh, x0, y0, x, y;
   if (!rom_loaded || ah < 48) return;
   if (thumb_slot != state_slot) thumb_load(state_slot);
   dh = ah - 2;
   if (dh > 152) dh = 152;
   dw = dh * 160 / 152;
   if (dw > aw - 2) { dw = aw - 2; dh = dw * 152 / 160; }
   x0 = (gw - dw) / 2;
   y0 = yt + (ah - dh) / 2;
   for (x = -1; x <= dw; x++) { put_px(x0 + x, y0 - 1, c_dim); put_px(x0 + x, y0 + dh, c_dim); }
   for (y = 0; y < dh; y++)    { put_px(x0 - 1, y0 + y, c_dim); put_px(x0 + dw, y0 + y, c_dim); }
   if (thumb_ok)
   {
      for (y = 0; y < dh; y++)
      {
         const uint16_t *sr = thumb + (y * 152 / dh) * 160;
         for (x = 0; x < dw; x++)
         {
            Uint32 c = sr[x * 160 / dw];
            put_px(x0 + x, y0 + y, lut ? lut[c] : c);
         }
      }
   }
   else
   {
      const char *t = state_exists(state_slot) ? "no preview" : "empty slot";
      int tl = (int)strlen(t) * FONT_W * gfs;
      gui_text(x0 + (dw - tl) / 2, y0 + (dh - FONT_H * gfs) / 2, t, c_dim, 12);
   }
}

static void gui_main(void)
{
   int sel, top = 0, k, done = 0;
   char title[200];

   menu_req = 0;
   audio_pause(1);
   audio_flush();
   SDL_EnableKeyRepeat(300, 70);
   gui_colors();                    /* the menu uses the same native-size surface as the game */
   gui_layout();
   sel = rom_loaded ? MM_RESUME : MM_LOAD_ROM;
   gui_status[0] = 0;

   while (!done && !quit_flag)
   {
      if (rom_loaded) snprintf(title, sizeof(title), "RACE - %s", base_name(cur_rom));
      else            snprintf(title, sizeof(title), "RACE - Neo Geo Pocket");
      gui_fix_scroll(sel, &top, MM_COUNT);
      gui_draw_list_x(title, mm_get, MM_COUNT, sel, top,
                      gcols < 34 ? "A:ok B:back L/R:slot" : "A:select  B:resume  Left/Right:slot", mm_extra);
      k = gui_wait_key();
      if (k < 0) break;
      gui_status[0] = 0;
      if ((sel == MM_SAVE || sel == MM_LOAD) && (k == K_PGUP || k == K_PGDN))
      {
         state_slot = (state_slot + (k == K_PGUP ? STATE_SLOTS - 10 : 10)) % STATE_SLOTS;   /* +-10 */
         k = K_NONE;
      }
      gui_nav(k, &sel, MM_COUNT);
      if ((sel == MM_SAVE || sel == MM_LOAD) && (k == K_LEFT || k == K_RIGHT))
         state_slot = (state_slot + (k == K_LEFT ? STATE_SLOTS - 1 : 1)) % STATE_SLOTS;
      if (k == K_BACK || k == K_MENU)
      {
         if (rom_loaded) done = 1;
      }
      else if (k == K_OK)
      {
         switch (sel)
         {
            case MM_RESUME:
               if (rom_loaded) done = 1; else snprintf(gui_status, sizeof(gui_status), "no game loaded");
               break;
            case MM_LOAD_ROM:
               if (gui_browser()) done = 1;
               break;
            case MM_SAVE:
               if (!rom_loaded) { snprintf(gui_status, sizeof(gui_status), "no game loaded"); break; }
               if (state_save(state_slot)) snprintf(gui_status, sizeof(gui_status), "saved to slot %d", state_slot);
               else snprintf(gui_status, sizeof(gui_status), "save failed");
               break;
            case MM_LOAD:
            {
               int r;
               if (!rom_loaded) { snprintf(gui_status, sizeof(gui_status), "no game loaded"); break; }
               r = state_load(state_slot);
               if (r > 0) done = 1;
               else snprintf(gui_status, sizeof(gui_status),
                         r == -1 ? "slot %d is empty" : r == -2 ? "slot %d: other game" :
                         r == -3 ? "slot %d: other build" : "slot %d: load failed", state_slot);
               break;
            }
            case MM_RESET:
               if (!rom_loaded) { snprintf(gui_status, sizeof(gui_status), "no game loaded"); break; }
               core_reset();
               done = 1;
               break;
            case MM_SETTINGS:
               gui_settings();
               gui_status[0] = 0;
               break;
            default:
               quit_flag = 1;
               break;
         }
      }
   }

   SDL_EnableKeyRepeat(0, 0);
   cfg_save();
   {
      /* the key that selected "Resume"/"Load state"/... is still held: keep it away from the game until released */
      int i;
      const Uint8 *ks;
      SDL_PumpEvents();
      ks = SDL_GetKeyState(NULL);
      for (i = 0; i < SDLK_LAST; i++)
         key_block[i] = ks[i] ? 1 : 0;
      pad = 0;
   }
   if (!quit_flag)
      scaler_set(scale_mode);       /* recompute the picture rectangle and clear the menu away */
   audio_flush();
   audio_pause(0);
   next_tick = SDL_GetTicks();
   win_start_us = now_us(); win_run_us = 0; win_frames = 0;
   t_video_us = t_wait_us = 0;
}

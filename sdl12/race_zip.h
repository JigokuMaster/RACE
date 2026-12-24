/*
 * Minimal ZIP reader for race_sdl.c (included from race_gui.h): no zlib needed.
 * Finds the first ROM entry (.ngp .ngc .ngpc .npc) in a .zip and returns it in memory.
 * Supports "stored" and "deflate" entries, 32-bit zips (no zip64), no encryption, ROMs up to 8 MB.
 * The inflate decoder follows the canonical-Huffman method of zlib's contrib/puff.c (Mark Adler, zlib licence),
 * rewritten here; CRCs are not checked.
 */
#ifndef RACE_ZIP_H
#define RACE_ZIP_H

typedef struct
{
   const unsigned char *in; size_t inlen, inpos;
   unsigned long bitbuf; int bitcnt;
   unsigned char *out; size_t outlen, outpos;
} zs_t;

typedef struct { short count[16]; short symbol[288]; } zh_t;

static int zs_bits(zs_t *s, int need)
{
   unsigned long val = s->bitbuf;
   while (s->bitcnt < need)
   {
      if (s->inpos >= s->inlen) return -1;
      val |= (unsigned long)s->in[s->inpos++] << s->bitcnt;
      s->bitcnt += 8;
   }
   s->bitbuf = val >> need;
   s->bitcnt -= need;
   return (int)(val & ((1UL << need) - 1));
}

static int zs_decode(zs_t *s, const zh_t *h)
{
   int len, code = 0, first = 0, count, index = 0, b;
   for (len = 1; len <= 15; len++)
   {
      b = zs_bits(s, 1);
      if (b < 0) return -1;
      code |= b;
      count = h->count[len];
      if (code - count < first)
         return h->symbol[index + (code - first)];
      index += count;
      first += count;
      first <<= 1;
      code <<= 1;
   }
   return -2;
}

/* returns 0 complete code, >0 incomplete, <0 over-subscribed */
static int zs_construct(zh_t *h, const short *length, int n)
{
   int symbol, len, left;
   short offs[16];
   for (len = 0; len <= 15; len++) h->count[len] = 0;
   for (symbol = 0; symbol < n; symbol++) h->count[length[symbol]]++;
   if (h->count[0] == n) return 0;
   left = 1;
   for (len = 1; len <= 15; len++)
   {
      left <<= 1;
      left -= h->count[len];
      if (left < 0) return left;
   }
   offs[1] = 0;
   for (len = 1; len < 15; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
   for (symbol = 0; symbol < n; symbol++)
      if (length[symbol] != 0) h->symbol[offs[length[symbol]]++] = (short)symbol;
   return left;
}

static const short zs_lens[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const short zs_lext[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const short zs_dists[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,
                                    4097,6145,8193,12289,16385,24577 };
static const short zs_dext[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

static int zs_codes(zs_t *s, const zh_t *lc, const zh_t *dc)
{
   int symbol, len, e;
   unsigned dist;
   do
   {
      symbol = zs_decode(s, lc);
      if (symbol < 0) return symbol;
      if (symbol < 256)
      {
         if (s->outpos >= s->outlen) return 1;
         s->out[s->outpos++] = (unsigned char)symbol;
      }
      else if (symbol > 256)
      {
         symbol -= 257;
         if (symbol >= 29) return -10;
         e = zs_bits(s, zs_lext[symbol]);
         if (e < 0) return -1;
         len = zs_lens[symbol] + e;
         symbol = zs_decode(s, dc);
         if (symbol < 0) return symbol;
         if (symbol >= 30) return -10;
         e = zs_bits(s, zs_dext[symbol]);
         if (e < 0) return -1;
         dist = (unsigned)(zs_dists[symbol] + e);
         if (dist > s->outpos) return -11;
         if (s->outpos + (size_t)len > s->outlen) return 1;
         while (len--)
         {
            s->out[s->outpos] = s->out[s->outpos - dist];
            s->outpos++;
         }
      }
   } while (symbol != 256);
   return 0;
}

static int zs_stored(zs_t *s)
{
   unsigned len, nlen;
   s->bitbuf = 0;
   s->bitcnt = 0;
   if (s->inpos + 4 > s->inlen) return -1;
   len  = s->in[s->inpos] | (s->in[s->inpos + 1] << 8);
   nlen = s->in[s->inpos + 2] | (s->in[s->inpos + 3] << 8);
   s->inpos += 4;
   if (len != (~nlen & 0xFFFFu)) return -2;
   if (s->inpos + len > s->inlen) return -1;
   if (s->outpos + len > s->outlen) return 1;
   memcpy(s->out + s->outpos, s->in + s->inpos, len);
   s->inpos += len;
   s->outpos += len;
   return 0;
}

static int zs_fixed(zs_t *s)
{
   static int built;
   static zh_t lc, dc;
   if (!built)
   {
      short l[288];
      int i;
      for (i = 0; i < 144; i++) l[i] = 8;
      for (; i < 256; i++) l[i] = 9;
      for (; i < 280; i++) l[i] = 7;
      for (; i < 288; i++) l[i] = 8;
      zs_construct(&lc, l, 288);
      for (i = 0; i < 30; i++) l[i] = 5;
      zs_construct(&dc, l, 30);
      built = 1;
   }
   return zs_codes(s, &lc, &dc);
}

static int zs_dynamic(zs_t *s)
{
   static const short order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
   short lengths[320];
   zh_t lc, dc;
   int nlen, ndist, ncode, index, err, symbol, len, v;
   nlen = zs_bits(s, 5); ndist = zs_bits(s, 5); ncode = zs_bits(s, 4);
   if (nlen < 0 || ndist < 0 || ncode < 0) return -1;
   nlen += 257; ndist += 1; ncode += 4;
   if (nlen > 286 || ndist > 30) return -3;
   for (index = 0; index < 19; index++) lengths[index] = 0;
   for (index = 0; index < ncode; index++)
   {
      v = zs_bits(s, 3);
      if (v < 0) return -1;
      lengths[order[index]] = (short)v;
   }
   if (zs_construct(&lc, lengths, 19) != 0) return -4;
   index = 0;
   while (index < nlen + ndist)
   {
      symbol = zs_decode(s, &lc);
      if (symbol < 0) return symbol;
      if (symbol < 16)
         lengths[index++] = (short)symbol;
      else
      {
         len = 0;
         if (symbol == 16)
         {
            if (index == 0) return -5;
            len = lengths[index - 1];
            v = zs_bits(s, 2); if (v < 0) return -1;
            symbol = 3 + v;
         }
         else if (symbol == 17) { v = zs_bits(s, 3); if (v < 0) return -1; symbol = 3 + v; }
         else                   { v = zs_bits(s, 7); if (v < 0) return -1; symbol = 11 + v; }
         if (index + symbol > nlen + ndist) return -6;
         while (symbol--) lengths[index++] = (short)len;
      }
   }
   if (lengths[256] == 0) return -9;
   err = zs_construct(&lc, lengths, nlen);
   if (err < 0 || (err > 0 && nlen - lc.count[0] != 1)) return -7;
   err = zs_construct(&dc, lengths + nlen, ndist);
   if (err < 0 || (err > 0 && ndist - dc.count[0] != 1)) return -8;
   return zs_codes(s, &lc, &dc);
}

/* raw deflate stream -> out; returns bytes written or -1 */
static long zs_inflate(const unsigned char *in, size_t inlen, unsigned char *out, size_t outlen)
{
   zs_t s;
   int last, type, err;
   memset(&s, 0, sizeof(s));
   s.in = in; s.inlen = inlen; s.out = out; s.outlen = outlen;
   do
   {
      last = zs_bits(&s, 1);
      type = zs_bits(&s, 2);
      if (last < 0 || type < 0) return -1;
      if (type == 0)      err = zs_stored(&s);
      else if (type == 1) err = zs_fixed(&s);
      else if (type == 2) err = zs_dynamic(&s);
      else                err = -1;
      if (err) return -1;
   } while (!last);
   return (long)s.outpos;
}

/* ---- zip container ---- */
static unsigned zip_u16(const unsigned char *p) { return p[0] | (p[1] << 8); }
static unsigned long zip_u32(const unsigned char *p)
{
   return (unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static int zip_is_rom_ext(const char *name, size_t n)
{
   size_t i = n, l, k;
   char x[5];
   while (i > 0 && name[i - 1] != '.' && name[i - 1] != '/' && name[i - 1] != '\\') i--;
   if (i == 0 || name[i - 1] != '.') return 0;
   l = n - i;
   if (l == 0 || l > 4) return 0;
   for (k = 0; k < l; k++)
      x[k] = (char)((name[i + k] >= 'A' && name[i + k] <= 'Z') ? name[i + k] + 32 : name[i + k]);
   x[l] = 0;
   return !strcmp(x, "ngp") || !strcmp(x, "ngc") || !strcmp(x, "ngpc") || !strcmp(x, "npc");
}

/* On success: *data = malloc'd ROM, *size, ext = its extension without the dot ("ngc").  Returns 1 ok, 0 failed;
 * msg gets a short reason on failure. */
static int zip_read_rom(const char *path, unsigned char **data, size_t *size, char *ext, size_t extn,
                        char *msg, size_t msgn)
{
   FILE *f = fopen(path, "rb");
   unsigned char *tail = NULL, *cd = NULL, *comp = NULL, *out = NULL, lh[30];
   long flen, tlen, i, eocd = -1, pos;
   unsigned long cdsize, cdoff, nent, e;
   int ok = 0;
   *data = NULL; *size = 0;
   if (!f) { snprintf(msg, msgn, "cannot open zip"); return 0; }
   fseek(f, 0, SEEK_END);
   flen = ftell(f);
   tlen = flen < 65557L ? flen : 65557L;
   tail = (unsigned char *)malloc((size_t)tlen);
   if (!tail || fseek(f, flen - tlen, SEEK_SET) || fread(tail, 1, (size_t)tlen, f) != (size_t)tlen)
   { snprintf(msg, msgn, "zip read error"); goto done; }
   for (i = tlen - 22; i >= 0; i--)
      if (tail[i] == 0x50 && tail[i + 1] == 0x4b && tail[i + 2] == 5 && tail[i + 3] == 6) { eocd = i; break; }
   if (eocd < 0) { snprintf(msg, msgn, "not a zip file"); goto done; }
   nent   = zip_u16(tail + eocd + 10);
   cdsize = zip_u32(tail + eocd + 12);
   cdoff  = zip_u32(tail + eocd + 16);
   if (cdsize == 0xFFFFFFFFul || cdoff == 0xFFFFFFFFul || cdsize > 4u * 1024 * 1024)
   { snprintf(msg, msgn, "zip64 not supported"); goto done; }
   cd = (unsigned char *)malloc(cdsize ? cdsize : 1);
   if (!cd || fseek(f, (long)cdoff, SEEK_SET) || fread(cd, 1, cdsize, f) != cdsize)
   { snprintf(msg, msgn, "zip directory error"); goto done; }
   pos = 0;
   for (e = 0; e < nent; e++)
   {
      unsigned method, nl, xl, cl;
      unsigned long csize, usize, lho;
      if (pos + 46 > (long)cdsize || zip_u32(cd + pos) != 0x02014b50ul) break;
      method = zip_u16(cd + pos + 10);
      csize  = zip_u32(cd + pos + 20);
      usize  = zip_u32(cd + pos + 24);
      nl     = zip_u16(cd + pos + 28);
      xl     = zip_u16(cd + pos + 30);
      cl     = zip_u16(cd + pos + 32);
      lho    = zip_u32(cd + pos + 42);
      if (pos + 46 + (long)nl > (long)cdsize) break;
      if (zip_is_rom_ext((const char *)cd + pos + 46, nl) && !(zip_u16(cd + pos + 8) & 1))
      {
         const char *nm = (const char *)cd + pos + 46;
         size_t k;
         if ((method != 0 && method != 8) || usize == 0 || usize > 8ul * 1024 * 1024 || csize > 8ul * 1024 * 1024)
         { snprintf(msg, msgn, "unsupported zip entry"); goto done; }
         if (fseek(f, (long)lho, SEEK_SET) || fread(lh, 1, 30, f) != 30 || zip_u32(lh) != 0x04034b50ul ||
             fseek(f, (long)(lho + 30 + zip_u16(lh + 26) + zip_u16(lh + 28)), SEEK_SET))
         { snprintf(msg, msgn, "zip entry error"); goto done; }
         comp = (unsigned char *)malloc(csize ? csize : 1);
         out  = (unsigned char *)malloc(usize);
         if (!comp || !out || fread(comp, 1, csize, f) != csize)
         { snprintf(msg, msgn, "zip: out of memory"); goto done; }
         if (method == 0)
         {
            if (csize != usize) { snprintf(msg, msgn, "zip entry error"); goto done; }
            memcpy(out, comp, usize);
         }
         else if (zs_inflate(comp, csize, out, usize) != (long)usize)
         { snprintf(msg, msgn, "zip: bad compressed data"); goto done; }
         for (k = 0; nm[nl - 1 - k] != '.'; k++) { }      /* is_rom_ext guarantees a dot and 1..4 chars */
         if (k > extn - 1) k = extn - 1;
         memcpy(ext, nm + nl - k, k);
         ext[k] = 0;
         *data = out; *size = usize; out = NULL;
         ok = 1;
         goto done;
      }
      pos += 46 + nl + xl + cl;
   }
   snprintf(msg, msgn, "no ROM in zip");
done:
   fclose(f);
   free(tail); free(cd); free(comp); free(out);
   return ok;
}
#endif

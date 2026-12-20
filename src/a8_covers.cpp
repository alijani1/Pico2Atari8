/* a8_covers.cpp - the game list's covers (a8_covers.h; Duo XL, 2026-12-19).
 *
 * No malloc anywhere here (the heap is HDMI's): the work is done in the
 * Atari screen buffer (a8_platform.c, 90 KB, idle until a game starts):
 *   Settings > Process covers (the game list made again after) - all of it
 *   but the card's ROM paths and the cover set -
 *     [4608, 25600)    a PNG's two rows and palette, or TJpgDec's pool
 *     [0, 4096)        the games found (the card's sector buffer, idle)
 *     [29184, 33792)   the cover set (kept for the list; a8_input.h)
 *     [33792, 92160)   a PNG's inflate window, its input and band sums, the
 *                      68x90 picture (RGB888) and the two small ones; or a
 *                      JPEG's sums (uint16) and the small ones
 *   while the list is up: the cache [8192, 24988) - the scan's zip
 *   directory's place (a8_menu.cpp XL_CD_AT), idle after the scan.
 * SD.open's own small allocations are the SD library's, as for every file the
 * list reads. */
#include "a8_covers.h"
#ifdef A8_COVERS
#include <Arduino.h>
#include <SD.h>
#include <SdFat.h>
#include <TFT_eSPI.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "a8_display.h"
#include "a8_input.h"
#include "pico_audio.h"
#include "pico_romfs.h"
#include "xl_board.h"
extern "C" {
#include "tjpgd/tjpgd.h"
#include "uzlib/uzlib.h"
}
extern "C" uint8_t *a8_screen_scratch(size_t *size);    /* a8_platform.c */

#define CV_LOG(...) do { Serial.printf(__VA_ARGS__); xl_dbg(__VA_ARGS__); } while (0)

static const char *const DIR_OUT = "/.a8covers";        /* (the converted ones, for all consoles) */
static const int NAME_MAX_CH = 39;               /* (a8_menu.cpp Game.name: 40 bytes) */

/* ── the screen buffer's parts ──────────────────────────────────────────── */
static const size_t WORK_A = 4608, WORK_A_END = 25600;   /* (0-4.5 KB: the card's ROM paths, kept - pico_romfs.cpp) */
static const size_t SET_AT = A8_SCRATCH_COVERS;
static const size_t WORK_B = 33792, WORK_B_END = 92160;
static const size_t CACHE_AT = 8192;
static_assert(SET_AT + 4608 <= WORK_B, "the cover set must stay below the work area");

static const int SET_MAX = 440;
struct CoverSet {
    uint32_t n;
    uint32_t hash[SET_MAX], size[SET_MAX];
    uint8_t  used[SET_MAX];                    /* (prepare: its picture seen; 2: unreadable) */
    uint8_t  bad[SET_MAX];                     /* (its picture couldn't be read: no cover, not tried again) */
    int16_t  slot_id[3][10];                   /* (the list's cache, below: which cover in each slot) */
    uint16_t slot_age[3][10], age_now;
};
static_assert(sizeof(CoverSet) <= 4608, "the cover set's space");
static uint8_t *buf_at(size_t at) { size_t cap; return a8_screen_scratch(&cap) + at; }
static CoverSet *set(void) { return (CoverSet *)buf_at(SET_AT); }
static bool set_ok = false;                    /* (prepare ran: the set is filled) */

/* The .c8 file: "A8CV", 1, 0, 0, 0, then the three pictures (RGB332); its
 * head alone ("A8CV", 0...): its picture couldn't be read - so it's not
 * tried (and "Preparing covers" not shown) at every start. */
static const int PIX[3] = { 68 * 90, 27 * 30, 23 * 28 };
static const long OFS[3] = { 8, 8 + 68 * 90, 8 + 68 * 90 + 27 * 30 };
static const int TW = 68, TH = 90;              /* the big one, made from the image */

/* (a game's or a cover's key: its console folder's name, then its file name
 * without the extension, the first 39 characters - as a game's name is
 * shown; case ignored) */
static uint32_t key_hash(const char *top, const char *file) {
    const char *dot = strrchr(file, '.');
    int n = dot && dot != file ? (int)(dot - file) : (int)strlen(file);
    if (n > NAME_MAX_CH) n = NAME_MAX_CH;
    uint32_t h = 2166136261u;
    for (const char *c = top; *c; c++) { h ^= (uint8_t)tolower((unsigned char)*c); h *= 16777619u; }
    h ^= '/'; h *= 16777619u;
    for (int i = 0; i < n; i++) { h ^= (uint8_t)tolower((unsigned char)file[i]); h *= 16777619u; }
    return h;
}
static void out_path(char *p, size_t cap, uint32_t h, uint32_t sz) {
    snprintf(p, cap, "%s/%08lx-%08lx.c8", DIR_OUT, (unsigned long)h, (unsigned long)sz);
}
static int set_find(uint32_t h, uint32_t sz) {
    CoverSet *s = set();
    for (uint32_t i = 0; i < s->n; i++) if (s->hash[i] == h && (sz == 0xFFFFFFFFu || s->size[i] == sz)) return (int)i;
    return -1;
}
static int set_add(uint32_t h, uint32_t sz, bool bad = false) {
    CoverSet *s = set();
    if (s->n >= (uint32_t)SET_MAX) return -1;
    s->hash[s->n] = h; s->size[s->n] = sz; s->used[s->n] = 0; s->bad[s->n] = bad;
    return (int)s->n++;
}

/* ── scaling: the image's source pixels summed into the 68x90 picture ─────
 * Cropped to its shape (centred), each source pixel adds to the targets
 * its span covers - [x*T/C, ceil((x+1)*T/C)) - so a smaller image fills it
 * too; a target's count is its column's times its row's. */
struct Crop { int x0, y0, w, h; };
static Crop crop;
/* (a target column's / row's count of source pixels: at the work area's end,
 * not static RAM - the XL's heap has ~2 KB left) */
#define coln (buf_at(WORK_B_END - 256))
#define rown (buf_at(WORK_B_END - 256 + TW))
static void crop_for(int W, int H) {
    if ((long)W * TH > (long)H * TW) { crop.h = H; crop.w = (int)((long)H * TW / TH); crop.y0 = 0; crop.x0 = (W - crop.w) / 2; }
    else { crop.w = W; crop.h = (int)((long)W * TH / TW); crop.x0 = 0; crop.y0 = (H - crop.h) / 2; }
    if (crop.w < 1) crop.w = 1;
    if (crop.h < 1) crop.h = 1;
}
static inline void span(int s, int c, int t, int *a, int *b) {
    const long p = (long)s * t;
    *a = (int)(p / c);
    *b = (int)((p + t + c - 1) / c);
    if (*b > t) *b = t;
}
static void counts(void) {
    memset(coln, 0, TW);
    memset(rown, 0, TH);
    int a, b;
    for (int x = 0; x < crop.w; x++) { span(x, crop.w, TW, &a, &b); for (int t = a; t < b; t++) if (coln[t] < 255) coln[t]++; }
    for (int y = 0; y < crop.h; y++) { span(y, crop.h, TH, &a, &b); for (int t = a; t < b; t++) if (rown[t] < 255) rown[t]++; }
}

/* ── the end: the small two, dithered, written ──────────────────────────── */
/* RGB888 src (sw x sh) to dst (dw x dh), cropped to dst's shape, averaged */
static void shrink(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh) {
    int cw = sw, ch = sh, cx = 0, cy = 0;
    if ((long)sw * dh > (long)sh * dw) { cw = (int)((long)sh * dw / dh); cx = (sw - cw) / 2; }
    else { ch = (int)((long)sw * dh / dw); cy = (sh - ch) / 2; }
    for (int ty = 0; ty < dh; ty++) {
        const int y0 = cy + ty * ch / dh, y1 = cy + ((ty + 1) * ch + dh - 1) / dh;
        for (int tx = 0; tx < dw; tx++) {
            const int x0 = cx + tx * cw / dw, x1 = cx + ((tx + 1) * cw + dw - 1) / dw;
            uint32_t s[3] = { 0, 0, 0 }, n = 0;
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    const uint8_t *p = src + (y * sw + x) * 3;
                    s[0] += p[0]; s[1] += p[1]; s[2] += p[2]; n++;
                }
            uint8_t *d = dst + (ty * dw + tx) * 3;
            for (int c = 0; c < 3; c++) d[c] = (uint8_t)(n ? s[c] / n : 0);
        }
    }
}
static inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static inline void add_err(uint8_t *p, int er, int eg, int eb, int k) {
    p[0] = (uint8_t)clamp8(p[0] + er * k / 16);
    p[1] = (uint8_t)clamp8(p[1] + eg * k / 16);
    p[2] = (uint8_t)clamp8(p[2] + eb * k / 16);
}
/* RGB888 to RGB332 in place (byte i written after pixel i is read: it
 * lies in a pixel done), Floyd-Steinberg - the levels the canvas's palette
 * shows (a8_display.cpp hdmi_pal_332) */
static void dither(uint8_t *rgb, int w, int h) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int i = y * w + x;
            uint8_t *p = rgb + i * 3;
            const int r = p[0], g = p[1], b = p[2];
            const int r3 = (r * 7 + 127) / 255, g3 = (g * 7 + 127) / 255, b2 = (b * 3 + 127) / 255;
            const int er = r - r3 * 255 / 7, eg = g - g3 * 255 / 7, eb = b - b2 * 255 / 3;
            if (x + 1 < w) add_err(p + 3, er, eg, eb, 7);
            if (y + 1 < h) {
                if (x > 0) add_err(p + (w - 1) * 3, er, eg, eb, 3);
                add_err(p + w * 3, er, eg, eb, 5);
                if (x + 1 < w) add_err(p + (w + 1) * 3, er, eg, eb, 1);
            }
            rgb[i] = (uint8_t)((r3 << 5) | (g3 << 2) | b2);
        }
}
/* big: the 68x90 picture (RGB888); small: room for the two small ones */
static const uint8_t *last_big = nullptr;     /* (the last one made: Process covers shows it) */
static bool finish(uint8_t *big, uint8_t *small, const char *out) {
    last_big = big;
    uint8_t *row = small, *sm = small + PIX[1] * 3;
    shrink(big, TW, TH, row, 27, 30);
    shrink(big, TW, TH, sm, 23, 28);
    pico_audio_menu_poll();
    dither(big, TW, TH);
    dither(row, 27, 30);
    dither(sm, 23, 28);
    pico_audio_menu_poll();
    if (SD.exists(out)) SD.remove(out);
    File f = SD.open(out, FILE_WRITE);
    if (!f) return false;
    static const uint8_t head[8] = { 'A', '8', 'C', 'V', 1, 0, 0, 0 };
    bool ok = f.write(head, 8) == 8 && f.write(big, PIX[0]) == (size_t)PIX[0] &&
              f.write(row, PIX[1]) == (size_t)PIX[1] && f.write(sm, PIX[2]) == (size_t)PIX[2];
    f.close();
    if (!ok) SD.remove(out);
    return ok;
}

/* ── JPEG (TJpgDec) ─────────────────────────────────────────────────────── */
static uint16_t *jsum;                          /* 68x90x3 sums */
static size_t jpg_in(JDEC *jd, uint8_t *buf, size_t n) {
    FsFile *f = (FsFile *)jd->device;
    pico_audio_menu_poll();
    if (buf) return f->read(buf, n);
    return f->seekSet(f->curPosition() + n) ? n : 0;
}
static int jpg_out(JDEC *jd, void *bitmap, JRECT *r) {
    (void)jd;
    const uint8_t *p = (const uint8_t *)bitmap;
    const int w = r->right - r->left + 1;
    for (int y = r->top; y <= r->bottom; y++, p += w * 3) {
        const int sy = y - crop.y0;
        if (sy < 0 || sy >= crop.h) continue;
        int ya, yb;
        span(sy, crop.h, TH, &ya, &yb);
        for (int i = 0; i < w; i++) {
            const int sx = r->left + i - crop.x0;
            if (sx < 0 || sx >= crop.w) continue;
            int xa, xb;
            span(sx, crop.w, TW, &xa, &xb);
            const uint8_t *q = p + i * 3;
            for (int ty = ya; ty < yb; ty++)
                for (int tx = xa; tx < xb; tx++) {
                    uint16_t *s = jsum + (ty * TW + tx) * 3;
                    s[0] += q[0]; s[1] += q[1]; s[2] += q[2];
                }
        }
    }
    return 1;
}
static bool convert_jpg(FsFile &f, const char *out) {
    JDEC &jd = *(JDEC *)buf_at(WORK_A);         /* (its state, then its pool) */
    const size_t at = (sizeof(JDEC) + 7) & ~(size_t)7;
    uint8_t *pool = buf_at(WORK_A + at);
    JRESULT rc = jd_prepare(&jd, jpg_in, pool, WORK_A_END - WORK_A - at, &f);
    if (rc != JDR_OK) {
        CV_LOG("[covers]   not a JPEG this can read (%s)\r\n", rc == JDR_FMT3 ? "progressive" : "format");
        return false;
    }
    int s = 0;                                  /* (TJpgDec's own 1/2..1/8: the image at least twice the picture) */
    while (s < 3 && (jd.width >> (s + 1)) >= 2 * TW && (jd.height >> (s + 1)) >= 2 * TH) s++;
    const int W = jd.width >> s, H = jd.height >> s;
    crop_for(W, H);
    if (crop.w > TW * 15 || crop.h > TH * 15) { CV_LOG("[covers]   too big (%ux%u)\r\n", jd.width, jd.height); return false; }
    counts();
    jsum = (uint16_t *)buf_at(WORK_B);
    memset(jsum, 0, TW * TH * 3 * 2);
    rc = jd_decomp(&jd, jpg_out, (uint8_t)s);
    if (rc != JDR_OK) { CV_LOG("[covers]   JPEG error %d\r\n", (int)rc); return false; }
    uint8_t *big = (uint8_t *)jsum;             /* (sums to RGB888 in place: byte j from bytes 2j, 2j+1) */
    for (int ty = 0; ty < TH; ty++)
        for (int tx = 0; tx < TW; tx++) {
            const int i = ty * TW + tx, n = coln[tx] * rown[ty];
            for (int c = 0; c < 3; c++) big[i * 3 + c] = (uint8_t)(n ? jsum[i * 3 + c] / n : 0);
        }
    CV_LOG("[covers]   JPEG %ux%u (1/%d)\r\n", jd.width, jd.height, 1 << s);
    return finish(big, buf_at(WORK_B + TW * TH * 3 * 2), out);
}

/* ── PNG (uzlib) ────────────────────────────────────────────────────────── */
static const size_t PNG_DICT = 32768, PNG_IN = 1024;
static struct {
    FsFile *f;
    uint32_t left;                              /* (the IDAT chunk's bytes not read yet) */
    uint8_t *in;
    bool end;
} png;
static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static int png_byte(TINF_DATA *d) {
    while (png.left == 0) {                     /* (the next IDAT chunk: past this one's CRC) */
        uint8_t h[12];
        if (png.end || png.f->read(h, 12) != 12 || memcmp(h + 8, "IDAT", 4)) { png.end = true; return -1; }
        png.left = be32(h + 4);
    }
    pico_audio_menu_poll();
    const size_t n = png.left < PNG_IN ? png.left : PNG_IN;
    if (png.f->read(png.in, n) != n) { png.end = true; return -1; }
    png.left -= (uint32_t)n;
    d->source = png.in + 1;
    d->source_limit = png.in + n;
    return png.in[0];
}
static inline int paeth(int a, int b, int c) {
    const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}
static bool convert_png(FsFile &f, const char *out) {
    uint8_t h[33];
    if (f.read(h, 33) != 33 || memcmp(h, "\x89PNG\r\n\x1a\n", 8) || memcmp(h + 12, "IHDR", 4)) {
        CV_LOG("[covers]   not a PNG\r\n");
        return false;
    }
    const uint32_t W = be32(h + 16), H = be32(h + 20);
    const int depth = h[24], ctype = h[25], interlace = h[28];
    const int chans = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    if (!chans || interlace || W == 0 || H == 0 || W > 20000 || H > 20000) {
        CV_LOG("[covers]   PNG not read here (%s)\r\n", interlace ? "interlaced" : "its kind");
        return false;
    }
    const size_t rowbytes = ((size_t)W * chans * depth + 7) / 8;
    const int bpp = (chans * depth + 7) / 8;
    /* (the inflater's state too: ~1.3 KB, core 0's stack is 4 KB) */
    const size_t at = (sizeof(TINF_DATA) + 7) & ~(size_t)7;
    TINF_DATA &d = *(TINF_DATA *)buf_at(WORK_A);
    uint8_t *pal = buf_at(WORK_A + at);         /* 768 */
    uint8_t *ra = buf_at(WORK_A + at + 768), *rb = ra + 1 + rowbytes;
    uint8_t *xspan = rb + 1 + rowbytes;         /* (each column's targets, worked out once: 2 bytes a column) */
    if (WORK_A + at + 768 + 2 * (1 + rowbytes) + 2 * (size_t)W > WORK_A_END) { CV_LOG("[covers]   PNG too wide (%lu)\r\n", (unsigned long)W); return false; }
    crop_for((int)W, (int)H);
    if (crop.w < TW / 2 || crop.h < TH / 2) { CV_LOG("[covers]   PNG too small\r\n"); return false; }
    counts();
    for (int sx = 0; sx < crop.w; sx++) {
        int a, b2;
        span(sx, crop.w, TW, &a, &b2);
        xspan[sx * 2] = (uint8_t)a;
        xspan[sx * 2 + 1] = (uint8_t)b2;
    }
    uint8_t *dict = buf_at(WORK_B), *big = dict + PNG_DICT;
    png.in = big + TW * TH * 3;
    uint32_t *band = (uint32_t *)(png.in + PNG_IN);   /* 4 rows of 68 x 3 */
    static_assert(WORK_B + PNG_DICT + TW * TH * 3 + PNG_IN + 4 * TW * 3 * 4 <= WORK_B_END - 256, "a PNG's work area");
    memset(band, 0, 4 * TW * 3 * 4);
    memset(pal, 0, 768);
    /* chunks up to the first IDAT */
    for (;;) {
        uint8_t c[8];
        if (f.read(c, 8) != 8) return false;
        const uint32_t len = be32(c);
        if (!memcmp(c + 4, "IDAT", 4)) { png.left = len; break; }
        if (!memcmp(c + 4, "PLTE", 4) && len <= 768) { if (f.read(pal, len) != (int)len) return false; f.seekSet(f.curPosition() + 4); }
        else if (!f.seekSet(f.curPosition() + len + 4)) return false;
    }
    png.f = &f;
    png.end = false;
    memset(&d, 0, sizeof d);
    d.source = d.source_limit = nullptr;
    d.source_read_cb = png_byte;
    uzlib_uncompress_init(&d, dict, PNG_DICT);
    uzlib_get_byte(&d);                         /* (the zlib header's 2 bytes) */
    uzlib_get_byte(&d);
    memset(rb, 0, 1 + rowbytes);                /* (the row before the first: zeros) */
    int flushed = 0;                            /* (rows of the picture done) */
    const int mask = (1 << (depth < 8 ? depth : 8)) - 1;
    auto flush_to = [&](int upto) {
        for (; flushed < upto && flushed < TH; flushed++) {
            uint32_t *bs = band + (flushed & 3) * TW * 3;
            for (int tx = 0; tx < TW; tx++) {
                const uint32_t n = (uint32_t)coln[tx] * rown[flushed];
                for (int c = 0; c < 3; c++) big[(flushed * TW + tx) * 3 + c] = (uint8_t)(n ? bs[tx * 3 + c] / n : 0);
            }
            memset(bs, 0, TW * 3 * 4);
        }
    };
    for (uint32_t y = 0; y < H; y++) {
        size_t got = 0;
        while (got < 1 + rowbytes) {
            d.dest = d.dest_start = ra + got;
            d.dest_limit = ra + 1 + rowbytes;
            const int rc = uzlib_uncompress(&d);
            got = (size_t)(d.dest - ra);
            if (rc != TINF_OK && got < 1 + rowbytes) { CV_LOG("[covers]   PNG data ends at row %lu\r\n", (unsigned long)y); return false; }
        }
        uint8_t *line = ra + 1;
        const uint8_t *prior = rb + 1;
        switch (ra[0]) {                        /* (the row's filter undone) */
        case 0: break;
        case 1: for (size_t i = bpp; i < rowbytes; i++) line[i] += line[i - bpp]; break;
        case 2: for (size_t i = 0; i < rowbytes; i++) line[i] += prior[i]; break;
        case 3: for (size_t i = 0; i < rowbytes; i++) line[i] += (uint8_t)(((i >= (size_t)bpp ? line[i - bpp] : 0) + prior[i]) >> 1); break;
        case 4: for (size_t i = 0; i < rowbytes; i++)
                    line[i] += (uint8_t)paeth(i >= (size_t)bpp ? line[i - bpp] : 0, prior[i], i >= (size_t)bpp ? prior[i - bpp] : 0);
                break;
        default: CV_LOG("[covers]   PNG filter %d\r\n", ra[0]); return false;
        }
        const int sy = (int)y - crop.y0;
        if (sy >= 0 && sy < crop.h) {
            int ya, yb;
            span(sy, crop.h, TH, &ya, &yb);
            flush_to(ya);
            for (int sx = 0; sx < crop.w; sx++) {
                const uint32_t x = (uint32_t)(sx + crop.x0);
                int px[4];
                for (int k = 0; k < chans; k++) {          /* (each sample as 0..255) */
                    if (depth == 16) px[k] = line[(x * chans + k) * 2];
                    else if (depth == 8) px[k] = line[x * chans + k];
                    else {
                        const uint32_t bit = (x * chans + k) * depth;
                        const int v = (line[bit >> 3] >> (8 - depth - (bit & 7))) & mask;
                        px[k] = ctype == 3 ? v : v * 255 / mask;
                    }
                }
                int r, g, b, a = 255;
                switch (ctype) {
                case 0: r = g = b = px[0]; break;
                case 2: r = px[0]; g = px[1]; b = px[2]; break;
                case 3: r = pal[px[0] * 3]; g = pal[px[0] * 3 + 1]; b = pal[px[0] * 3 + 2]; break;
                case 4: r = g = b = px[0]; a = px[1]; break;
                default: r = px[0]; g = px[1]; b = px[2]; a = px[3]; break;
                }
                if (a != 255) { r = r * a / 255; g = g * a / 255; b = b * a / 255; }   /* (on black) */
                const int xa = xspan[sx * 2], xb = xspan[sx * 2 + 1];
                for (int ty = ya; ty < yb; ty++) {
                    uint32_t *bs = band + (ty & 3) * TW * 3;
                    for (int tx = xa; tx < xb; tx++) { bs[tx * 3] += r; bs[tx * 3 + 1] += g; bs[tx * 3 + 2] += b; }
                }
            }
        }
        uint8_t *t = ra; ra = rb; rb = t;       /* (this row is the next one's prior) */
        if ((y & 15) == 0) pico_audio_menu_poll();
    }
    flush_to(TH);
    CV_LOG("[covers]   PNG %lux%lu\r\n", (unsigned long)W, (unsigned long)H);
    return finish(big, dict, out);              /* (the window's done with: the small ones there) */
}

/* ── start-up ───────────────────────────────────────────────────────────── */
static bool parse_out(const char *nm, uint32_t *h, uint32_t *sz) {
    if (strlen(nm) != 20 || strcasecmp(nm + 17, ".c8") || nm[8] != '-') return false;
    char a[9], b[9];
    memcpy(a, nm, 8); a[8] = 0;
    memcpy(b, nm + 9, 8); b[8] = 0;
    char *e1, *e2;
    *h = (uint32_t)strtoul(a, &e1, 16);
    *sz = (uint32_t)strtoul(b, &e2, 16);
    return !*e1 && !*e2;
}

/* The console folders with covers ("2600": /2600/images/covers), and for
 * each game file in such a folder (or a folder of it) its cover found in
 * the covers folder's listing, read once, by its name's short form (canon_hash)
 * - until 2026-12-19 each game's names looked up one by one: a lookup reads
 * the whole listing (~0.4 s with thousands of pictures), 90 s for 60 games;
 * only the matched pictures are opened - only when Settings > Process
 * covers asks (a8_covers_process): at start-up only our own /.a8covers is
 * listed (a8_covers_load). Folders read with SdFat's
 * FsFile::openNext, entry by entry into our buffer: File's openNextFile
 * opens each entry again by its path (a scan of the folder from its start,
 * each time - the start-up froze with many files) and allocates.
 * In the screen buffer: the games found in its first 4 KB, the folders and
 * the walk's names at the work area's end. */
static const int DIRS_MAX = 8, TOP_MAX = 32;
#define dirs ((char (*)[TOP_MAX])buf_at(WORK_B_END - 256 - DIRS_MAX * TOP_MAX))
/* (the walk's names and paths, a depth each - not on core 0's 4 KB stack) */
static const int DEPTHS = 4, NM_MAX = 128, SUB_MAX = 160;
static const size_t WALK_AT = WORK_B_END - 256 - DIRS_MAX * TOP_MAX - DEPTHS * (NM_MAX + SUB_MAX);
static_assert(WORK_B + 32768 + 68 * 90 * 3 + 1024 + 4 * 68 * 3 * 4 <= WALK_AT, "the folders' and the walk's place");
static char *walk_nm(int depth) { return (char *)buf_at(WALK_AT + depth * NM_MAX); }
static char *walk_sub(int depth) { return (char *)buf_at(WALK_AT + DEPTHS * NM_MAX + depth * SUB_MAX); }
static int ndirs = 0;

/* each entry of folder `dir`: fn(name, is a folder, size) - false stops;
 * depth: the walk's (its name's buffer) */
template <typename F> static void each_entry(const char *dir, int depth, F fn) {
    FsFile d;
    if (!d.open(dir, O_RDONLY)) return;
    if (!d.isDir()) { d.close(); return; }
    FsFile e;
    char *nm = walk_nm(depth);
    while (e.openNext(&d, O_RDONLY)) {
        nm[0] = 0;
        e.getName(nm, NM_MAX);
        const bool is_dir = e.isDir();
        const uint32_t sz = (uint32_t)e.fileSize();
        e.close();
        if (nm[0] == '.') continue;
        if (!fn(nm, is_dir, sz)) break;
    }
    d.close();
}

static void set_drop(uint32_t i) {             /* (its .c8 deleted too) */
    CoverSet *s = set();
    char out[48];
    out_path(out, sizeof out, s->hash[i], s->size[i]);
    SD.remove(out);
    s->n--;
    s->hash[i] = s->hash[s->n]; s->size[i] = s->size[s->n]; s->used[i] = s->used[s->n]; s->bad[i] = s->bad[s->n];
}

void a8_covers_load(void) {
    CoverSet *s = set();
    s->n = 0;
    set_ok = true;
    if (!romfs_on_card()) return;
    const uint32_t t0 = millis();
    each_entry(DIR_OUT, 0, [&](const char *nm, bool is_dir, uint32_t size) {
        uint32_t h, sz;
        if (!is_dir && parse_out(nm, &h, &sz)) set_add(h, sz, size < (uint32_t)(OFS[2] + PIX[2]));   /* (its head alone: unreadable) */
        return true;
    });
    for (uint32_t i = 0; i < s->n; i++) s->used[i] = 0;
    CV_LOG("[covers] %lu known (%lu ms)\r\n", (unsigned long)s->n, (unsigned long)(millis() - t0));
}


/* A name's short form: lower case, letters and digits only, the tags in
 * brackets left out - "Adventure (USA)" and "adventure" are one (2026-12-19:
 * the covers carry no region tag; 4 of 60 matched by the whole name). */
static uint32_t canon_hash(const char *top, const char *s, int n) {
    uint32_t h = 2166136261u;
    for (const char *c = top; *c; c++) { h ^= (uint8_t)tolower((unsigned char)*c); h *= 16777619u; }
    h ^= '/'; h *= 16777619u;
    int depth = 0;
    for (int i = 0; i < n && s[i]; i++) {
        const char c = s[i];
        if (c == '(' || c == '[') { depth++; continue; }
        if (c == ')' || c == ']') { if (depth) depth--; continue; }
        if (depth || !isalnum((unsigned char)c)) continue;
        h ^= (uint8_t)tolower((unsigned char)c); h *= 16777619u;
    }
    return h;
}
/* a file name's base: without its extension, and ".cover" ("X.cover.png") */
static int base_len(const char *nm) {
    const char *dot = strrchr(nm, '.');
    int n = dot && dot != nm ? (int)(dot - nm) : (int)strlen(nm);
    if (n > 6 && !strncasecmp(nm + n - 6, ".cover", 6)) n -= 6;
    return n;
}

/* The games found (Process covers): their key (as the list's), their name's
 * short form, the cover picked (its place in the covers folder's listing,
 * 0xFFFF none; rank 2: the whole name, 1: the short form, | KEEP: made
 * before from that same file - not opened again) */
static const uint8_t KEEP = 0x80;
struct CvGame { uint32_t key, canon; uint16_t pos; uint8_t rank, folder; };
/* (in the card's sector buffer, 0-4 KB - idle while the menus are up; not
 * the menus' own buffers: the progress polls the pads, a BT pad's report map
 * goes there) */
static const size_t GAMES_AT = 0;
static const size_t GAMES_MAX = 4096 / sizeof(CvGame);
static_assert(GAMES_AT + 4096 <= WORK_A, "the games' table");
#define cvg ((CvGame *)buf_at(GAMES_AT))
static size_t ngames = 0;

void a8_covers_process(bool (*progress)(int done, int total, const char *name, const uint8_t *pic),
                       int count, const char *(*path_of)(int i)) {
    a8_covers_load();
    if (!romfs_on_card()) return;
    CoverSet *s = set();
    ndirs = 0;
    ngames = 0;
    const uint32_t t0 = millis();
    char path[160], out[48];
    /* The games: the list's own (2026-12-19: each console folder walked
     * before - an arcade folder with covers had its arcade zips counted as
     * games, and their covers made), read now - the list is in the screen
     * buffer, which the making overwrites. Their console folders: the
     * paths' first, each looked at once for images/covers. */
    /* (the folders looked at, with covers or not: in the walk's buffers of
     * depths 1-3, unused now - not core 0's 4 KB stack) */
    static const int SEEN_MAX = 12;
    static_assert(SEEN_MAX * (TOP_MAX + 1) <= (DEPTHS - 1) * SUB_MAX, "the folders looked at");
    char (*seen)[TOP_MAX] = (char (*)[TOP_MAX])walk_sub(1);
    int8_t *seen_dir = (int8_t *)(walk_sub(1) + SEEN_MAX * TOP_MAX);
    int nseen = 0;
    for (int i = 0; i < count && ngames < GAMES_MAX; i++) {
        const char *gp = path_of(i);
        const char *p = gp[0] == '/' ? gp + 1 : gp, *sl = strchr(p, '/');
        if (!sl || sl - p >= TOP_MAX) continue;  /* (a game in the root: no console folder) */
        char top[TOP_MAX];
        snprintf(top, sizeof top, "%.*s", (int)(sl - p), p);
        int k = 0;
        while (k < nseen && strcasecmp(seen[k], top)) k++;
        if (k == nseen) {
            if (nseen == SEEN_MAX) continue;
            snprintf(seen[nseen], TOP_MAX, "%s", top);
            snprintf(path, sizeof path, "/%s/images/covers", top);
            seen_dir[nseen] = -1;
            const bool has = ndirs < DIRS_MAX && SD.exists(path);
            if (has) { snprintf(dirs[ndirs], TOP_MAX, "%s", top); seen_dir[nseen] = (int8_t)ndirs++; }
            CV_LOG("[covers] /%s: %s\r\n", top, has ? "has images/covers" : "no images/covers folder");
            nseen++;
        }
        const int folder = seen_dir[k];
        if (folder < 0) continue;
        const char *nm = strrchr(gp, '/') + 1, *dot = strrchr(nm, '.');
        const uint32_t key = key_hash(dirs[folder], nm);
        bool dup = false;
        for (size_t j = 0; j < ngames && !dup; j++) dup = cvg[j].key == key;   /* (two files of a game: .a26 and .zip) */
        if (dup) continue;
        cvg[ngames++] = { key, canon_hash(dirs[folder], nm, dot && dot != nm ? (int)(dot - nm) : (int)strlen(nm)),
                          0xFFFF, 0, (uint8_t)folder };
    }
    if (!ndirs) { CV_LOG("[covers] no console folder of the list's games has images/covers\r\n"); return; }
    if (!SD.exists(DIR_OUT)) SD.mkdir(DIR_OUT);
    progress(0, 0, "", nullptr);
    const uint32_t t_games = millis();
    /* the covers folders' listings read once each (as a lookup by name
     * would read them, for one name): each picture against the games */
    int pictures = 0;
    for (int k = 0; k < ndirs; k++) {
        snprintf(path, sizeof path, "/%s/images/covers", dirs[k]);
        uint16_t pos = 0;
        each_entry(path, 0, [&](const char *nm, bool is_dir, uint32_t size) {
            const uint16_t here = pos++;
            const char *dot = strrchr(nm, '.');
            if (is_dir || !dot || (strcasecmp(dot, ".png") && strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg"))) return true;
            pictures++;
            const int n = base_len(nm);
            const uint32_t c = canon_hash(dirs[k], nm, n);
            char whole[64];
            snprintf(whole, sizeof whole, "%.*s.x", n, nm);
            const uint32_t w = key_hash(dirs[k], whole);
            for (size_t i = 0; i < ngames; i++) {
                CvGame &g = cvg[i];
                if (g.folder != k || g.canon != c) continue;
                const uint8_t rank = g.key == w ? 2 : 1;
                if (rank > (g.rank & 3))         /* (its size known here: made before from it - kept, no second look) */
                    { g.rank = rank | (set_find(g.key, size) >= 0 ? KEEP : 0); g.pos = here; }
            }
            if ((here & 63) == 0) pico_audio_menu_poll();
            return here != 0xFFFE;
        });
        int g = 0, m = 0;
        for (size_t i = 0; i < ngames; i++) if (cvg[i].folder == k) { g++; m += cvg[i].pos != 0xFFFF; }
        CV_LOG("[covers] %s: %u entries, %d games, %d matched\r\n", path, (unsigned)pos, g, m);
    }
    const uint32_t t_list = millis();
    int matched = 0, todo = 0, kept = 0;
    uint16_t last[DIRS_MAX];                     /* (each folder's last picture to make: its listing read no further) */
    for (int k = 0; k < ndirs; k++) last[k] = 0;
    bool any[DIRS_MAX] = {};
    for (size_t i = 0; i < ngames; i++) {
        CvGame &g = cvg[i];
        if (g.pos == 0xFFFF) continue;
        matched++;
        if (g.rank & KEEP) {                     /* (the same file: as it was made) */
            kept++;
            continue;
        }
        todo++;
        any[g.folder] = true;
        if (g.pos > last[g.folder]) last[g.folder] = g.pos;
    }
    for (size_t i = 0; i < ngames; i++)          /* (the kept ones: still used) */
        if (cvg[i].pos != 0xFFFF && (cvg[i].rank & KEEP))
            for (uint32_t j = 0; j < s->n; j++) if (s->hash[j] == cvg[i].key) s->used[j] = 1;   /* (an unreadable one too: not tried again) */
    /* the new or changed ones converted - from the listing again, only as
     * far as the last of them: each opened as it comes (no lookup by its
     * name); none: not read again (2026-12-19: 21 s for nothing to make) */
    int done = 0, made = 0, failed = 0;
    bool stopped = false;
    for (int k = 0; k < ndirs && !stopped; k++) {
        if (!any[k]) continue;
        snprintf(path, sizeof path, "/%s/images/covers", dirs[k]);
        FsFile d;
        if (!d.open(path, O_RDONLY)) continue;
        FsFile e;
        char *nm = walk_nm(0);
        for (uint16_t pos = 0; !stopped && pos <= last[k] && e.openNext(&d, O_RDONLY); pos++) {
            int gi = -1;
            for (size_t i = 0; i < ngames; i++)
                if (cvg[i].folder == k && cvg[i].pos == pos && !(cvg[i].rank & KEEP)) { gi = (int)i; break; }
            if (gi < 0) { e.close(); continue; }
            e.getName(nm, NM_MAX);
            const uint32_t key = cvg[gi].key, sz = (uint32_t)e.fileSize();
            {
                stopped = !progress(done, todo, nm, nullptr);
                if (stopped) { e.close(); break; }
                for (uint32_t i = 0; i < s->n; ) if (s->hash[i] == key) set_drop(i); else i++;   /* (another one before) */
                out_path(out, sizeof out, key, sz);
                const uint32_t t1 = millis();
                const char *dot = strrchr(nm, '.');
                const bool ok = !strcasecmp(dot, ".png") ? convert_png(e, out) : convert_jpg(e, out);
                if (!ok) {                       /* (its head alone: not read again until it changes) */
                    static const uint8_t head[8] = { 'A', '8', 'C', 'V', 0, 0, 0, 0 };
                    if (SD.exists(out)) SD.remove(out);
                    File m = SD.open(out, FILE_WRITE);
                    if (m) { m.write(head, 8); m.close(); }
                }
                const int i = set_add(key, sz, !ok);
                if (i >= 0) s->used[i] = 1;
                CV_LOG("[covers] %s: %s (%lu ms)\r\n", nm, ok ? "made" : "FAILED - not read again until it changes",
                       (unsigned long)(millis() - t1));
                if (ok) made++; else failed++;
                stopped = !progress(done + 1, todo, nm, ok ? last_big : nullptr);
            }
            done++;
            e.close();
        }
        d.close();
    }
    int gone = 0;
    if (!stopped)                                /* (stopped: the rest kept as they were) */
        for (uint32_t i = 0; i < s->n; ) if (s->used[i]) i++; else { set_drop(i); gone++; }   /* (no cover, or no game, now) */
    for (uint32_t i = 0; i < s->n; i++) s->used[i] = 0;
    CV_LOG("[covers] %d folders, %u games, %d pictures: %d matched - %d made, %d as before, %d unreadable, %d removed%s "
           "(%lu ms: games %lu, listing %lu, making %lu)\r\n",
           ndirs, (unsigned)ngames, pictures, matched, made, kept, failed, gone, stopped ? "; stopped" : "",
           (unsigned long)(millis() - t0), (unsigned long)(t_games - t0), (unsigned long)(t_list - t_games),
           (unsigned long)(millis() - t_list));
}

int a8_cover_find(const char *path, const char *name) {
    if (!set_ok) return -1;
    char top[TOP_MAX];                          /* (the game's console folder: its path's first) */
    const char *p = path[0] == '/' ? path + 1 : path, *sl = strchr(p, '/');
    if (!sl || (size_t)(sl - p) >= sizeof top) return -1;
    memcpy(top, p, sl - p);
    top[sl - p] = 0;
    (void)name;                                 /* (its file name instead, as Process covers keyed it: "Ms. Pac-Man (USA)"
                                                 * as a name lost all after "Ms" - its dot as an extension's) */
    const char *file = strrchr(path, '/') + 1;
    const uint32_t h = key_hash(top, file);
    CoverSet *s = set();
    for (uint32_t i = 0; i < s->n; i++)       /* (Pitfall.png when Pitfall.jpg couldn't be read) */
        if (s->hash[i] == h && !s->bad[i] && s->used[i] != 2) return (int)i;
    return -1;
}

/* ── the list's cache: 10 row pictures, 4 small, 1 big ─────────────────── */
static const int SLOTS[3] = { 1, 10, 4 };
static const size_t SLOT_AT[3] = { CACHE_AT + 10 * 27 * 30 + 4 * 23 * 28, CACHE_AT, CACHE_AT + 10 * 27 * 30 };
static_assert(CACHE_AT + 10 * 27 * 30 + 4 * 23 * 28 + 68 * 90 <= 25600, "the covers' cache");
#define slot_id  (set()->slot_id)
#define slot_age (set()->slot_age)
void a8_covers_forget(void) { memset(slot_id, 0xFF, sizeof slot_id); memset(slot_age, 0, sizeof slot_age); set()->age_now = 0; }

static void blit(const uint8_t *pix, int w, int h, int x, int y) {
    TFT_eSprite &spr = static_cast<TFT_eSprite &>(a8_tft());
    uint8_t *fb = (uint8_t *)spr.getPointer();
    const int fw = spr.width(), fh = spr.height();
    if (!fb) return;
    for (int r = 0; r < h; r++) {
        const int yy = y + r;
        if (yy < 0 || yy >= fh || x < 0 || x + w > fw) continue;
        memcpy(fb + yy * fw + x, pix + r * w, w);
    }
}

bool a8_covers_folder(const char *top) {
    if (!romfs_on_card()) return false;
    char p[64];
    snprintf(p, sizeof p, "/%s/images/covers", top);
    return SD.exists(p);
}

int a8_covers_unreadable(void) {
    if (!set_ok) return 0;
    int n = 0;
    for (uint32_t i = 0; i < set()->n; i++) n += set()->bad[i];
    return n;
}

void a8_cover_show(const uint8_t *pic, int x, int y, int scale) {
    TFT_eSprite &spr = static_cast<TFT_eSprite &>(a8_tft());
    uint8_t *fb = (uint8_t *)spr.getPointer();
    const int fw = spr.width(), fh = spr.height();
    if (!fb || !pic || scale < 1) return;
    for (int r = 0; r < TH * scale; r++) {
        const int yy = y + r;
        if (yy < 0 || yy >= fh) continue;
        const uint8_t *src = pic + (r / scale) * TW;
        for (int c = 0; c < TW * scale; c++) {
            const int xx = x + c;
            if (xx >= 0 && xx < fw) fb[yy * fw + xx] = src[c / scale];
        }
    }
}

bool a8_cover_draw(int id, int size, int x, int y, bool load) {
    if (id < 0 || id >= (int)set()->n || size < 0 || size > 2) return false;
    const int n = SLOTS[size];
    int k = -1, old = 0;
    for (int i = 0; i < n; i++) {
        if (slot_id[size][i] == id) { k = i; break; }
        if (slot_age[size][i] < slot_age[size][old]) old = i;
    }
    uint8_t *base = buf_at(SLOT_AT[size]);
    if (k < 0) {
        if (!load) return false;
        k = old;
        char out[48];
        out_path(out, sizeof out, set()->hash[id], set()->size[id]);
        File f = SD.open(out, FILE_READ);
        bool ok = f && f.seek((uint32_t)OFS[size]);
        uint8_t *p = base + (size_t)k * PIX[size];
        for (int at = 0; ok && at < PIX[size]; at += 1024) {   /* (the music fed between pieces) */
            const int m = PIX[size] - at < 1024 ? PIX[size] - at : 1024;
            ok = f.read(p + at, m) == (size_t)m;
            pico_audio_menu_poll();
        }
        if (f) f.close();
        if (!ok) { set()->used[id] = 2; slot_id[size][k] = -1; return false; }
        slot_id[size][k] = (int16_t)id;
    }
    slot_age[size][k] = ++set()->age_now;
    if (set()->age_now == 0xFFFF) { memset(slot_age, 0, sizeof slot_age); set()->age_now = 0; }   /* (rare: all equal then) */
    blit(base + (size_t)k * PIX[size], A8_COVER_W[size], A8_COVER_H[size], x, y);
    return true;
}
#endif

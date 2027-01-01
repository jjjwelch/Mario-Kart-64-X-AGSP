/* gfx_arm.c -- the console's rendering, from the game's display lists to a picture for the graphics chip.
 *
 * What the N64's two graphics processors do with a display list is worked out here once per picture and handed over as plain triangles (gpu_arm.h):
 *
 *   vertices     are transformed (and lit) when the list loads them, and written once for all the triangles of a material that share them. The chip clips to
 *                the screen and divides by w; only triangles that reach behind the camera are cut here
 *   colours      the N64's colour combiner is a sum of products of the vertex colour, two constant colours and the texel. For a material it is worked
 *                out what it gives for a white and for a black texel as a function of the vertex colour (comb_of): the chip only goes from the one
 *                to the other by the texel, which is exact
 *   textures     are sent as the N64 has them, 16 bits a texel, not blown up to 32
 *   the order    opaque triangles that the depth buffer settles can go in any order (by material, near ones first), the sky behind everything can go
 *                after them, where nothing else is; the rest keeps its order */
#include <arm_neon.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <GLES2/gl2.h>
#include <ultra64.h>
#include "arm.h"
#include "gpu_arm.h"
#include "tex_hd.h"
#include "mk_host.h"

extern uintptr_t gSegmentTable[16];     /* src/main.c */
extern s32 gIsMirrorMode;
extern s32 gGamestate;

/* what the list calls it -> where it is: an address below 0x10000000 is a segment's (src/racing/memory.c) */
static inline uint32_t seg(uint32_t a) { return a >= 0x10000000u ? a : (uint32_t)gSegmentTable[a >> 24] + (a & 0xFFFFFFu); }
#define THERE(a) ((a) >= 0x10000000u)   /* (no such segment: nothing) */

#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define SCREEN_W320 320.0f
#define SCREEN_H240 240.0f

static GpuFrame *sF;                    /* the picture being described */
static uint32_t sPic;                   /* its number */
static int sW, sH;                      /* the screen */
static int sScreenWide;
static float sScale, sLeft;             /* the 4:3 picture on it: N64 x at x * sScale + sLeft */
unsigned gGfxMade, gGfxDropped, gGfxTris, gGfxCut, gGfxBehind, gGfxAway, gGfxOff;

/* ================================================================================================ textures */
#define TEX_MAX 1024
#define TEX_HASH 2048
typedef struct Tex {
    uint32_t addr, end, tlut;           /* the texels it was made from, and the palette */
    uint32_t stride;                    /* bytes from one row to the next */
    uint16_t w, h;
    uint16_t mw, mh;                    /* of that the texels there are: the rest is never seen */
    uint32_t size;                      /* a finer picture's bytes */
    uint8_t lead;                       /* (tex_crc) */
    uint8_t fmt, siz, swapped, opaque, fine;            /* fine: the chip has a finer picture of it, and only of the texels there are */
    uint8_t stale, repeat;              /* the game wrote something there; it repeats */
    uint32_t sum, palSum, checked;      /* what the texels and the palette added up to; the picture that was last looked at */
    int32_t gpu;                        /* its number for the graphics chip */
    uint32_t used;                      /* the last picture that drew with it */
    float iu, iv;                       /* a texel -> 0..1 */
} Tex;
static Tex sTex[TEX_MAX];
static int sTexN;
static uint16_t sTexAt[TEX_HASH];       /* its place + 1; rebuilt when textures go */
static uint32_t sLow = 0xFFFFFFFFu, sHigh;      /* the memory they lie in */

/* the chip's numbers: one that is let go of comes back when the pictures that may name it are done */
static int32_t sFree[GPU_MAX_TEX];
static int sFreeN, sNext = GPU_TEX_LIVE + 1;
static struct { int32_t tex; uint32_t pic; } sGone[GPU_MAX_TEX];
static uint32_t sGoneAt, sGoneN;
#define KEEP 4

static GpuUpload *sUpLast;

static void upload(int32_t tex, int w, int h, uint32_t format, uint32_t type, void *data)
{
    static GpuUpload *q;                /* (textures can be let go of between two pictures) */
    static uint32_t qn, qm;
    uint32_t i;

    if (tex != 0)
    {
        if (qn == qm)
        {
            GpuUpload *n = realloc(q, (qm ? qm * 2 : 256) * sizeof(*n));

            sUpLast = NULL;
            if (n == NULL) { free(data); return; }
            q = n;
            qm = qm ? qm * 2 : 256;
        }
        q[qn].tex = tex; q[qn].w = (uint16_t)w; q[qn].h = (uint16_t)h; q[qn].format = format; q[qn].type = type; q[qn].data = data; q[qn].levels = q[qn].keep = 0;
        sUpLast = &q[qn++];
        return;
    }
    /* tex 0: the picture is done, all of them go with it */
    if (sF->upMax < qn)
    {
        GpuUpload *n = realloc(sF->up, qm * sizeof(*n));

        if (n == NULL) return;
        sF->up = n;
        sF->upMax = qm;
    }
    for (i = 0; i < qn; i++) sF->up[i] = q[i];
    sF->nup = qn;
    qn = 0;
}

static void tex_let_go(int32_t t)
{
    uint32_t at = (sGoneAt + sGoneN) % GPU_MAX_TEX;

    if (t == 0 || sGoneN == GPU_MAX_TEX) return;
    sGone[at].tex = t;
    sGone[at].pic = sPic;
    sGoneN++;
}

static void tex_gone(void)
{
    while (sGoneN > 0 && sPic - sGone[sGoneAt].pic >= KEEP)
    {
        upload(sGone[sGoneAt].tex, 0, 0, 0, 0, NULL);
        sFree[sFreeN++] = sGone[sGoneAt].tex;
        sGoneAt = (sGoneAt + 1) % GPU_MAX_TEX;
        sGoneN--;
    }
}

static int32_t tex_number(void) { return sFreeN > 0 ? sFree[--sFreeN] : sNext < GPU_MAX_TEX ? sNext++ : 0; }

static uint32_t tex_hash(const Tex *t)
{
    uint32_t h = (t->addr >> 3) * 2654435761u;

    h = (h ^ (t->tlut >> 1)) * 16777619u;
    h = (h ^ ((uint32_t)t->w << 16 | t->h)) * 16777619u;
    h = (h ^ ((uint32_t)t->fmt << 8 | (uint32_t)t->siz << 4 | t->swapped | (uint32_t)t->repeat << 1) ^ t->stride << 12) * 16777619u;
    return (h ^ h >> 15) & (TEX_HASH - 1);
}

static void tex_rehash(void)
{
    int i;

    memset(sTexAt, 0, sizeof(sTexAt));
    for (i = 0; i < sTexN; i++)
    {
        uint32_t h = tex_hash(&sTex[i]);

        while (sTexAt[h]) h = (h + 1) & (TEX_HASH - 1);
        sTexAt[h] = (uint16_t)(i + 1);
    }
}

static void gfx_live_end(void);
static uint32_t sTexGen;                /* counts the times textures went: what is bound is looked up again */

/* the game wrote there: the textures made from it are looked at again before they are used */
void gfx_wrote(const void *addr, u32 size)
{
    const uint32_t lo = seg((uint32_t)addr), hi = lo + size;
    int i;

    if (hi <= sLow || lo >= sHigh) return;
    for (i = 0; i < sTexN; i++) if (sTex[i].addr < hi && sTex[i].end > lo) sTex[i].stale = 1;
}
void gfx_texture_cache_invalidate(void *addr) { gfx_wrote(addr, 1); }
void gfx_pvr_request_cache_flush(void) { gfx_wrote((void *)0x10000000, 0xEFFFFFFF); }       /* (the menus begin their pictures' memory anew) */

/* a course is loaded over the last one: all of them are out of date */
void nuke_everything(void)
{
    int i;

    for (i = 0; i < sTexN; i++) tex_let_go(sTex[i].gpu);
    sTexN = 0;
    sLow = 0xFFFFFFFFu;
    sHigh = 0;
    tex_rehash();
    sTexGen++;
    gfx_live_end();
}

static int row_bytes(int siz, int w) { return siz == G_IM_SIZ_4b ? (w + 1) / 2 : w << (siz - 1); }

/* The rows of a texture loaded without the swap of its odd rows (dxt 0) are stored swapped: the two halves of each 8 bytes exchanged (of each 16 for
 * 32-bit texels, which lie in two banks). */
static uint8_t sPlain[256 * 256 * 4];
static const uint8_t *unswap(const uint8_t *src, int siz, int rb, int h)
{
    const int unit = siz == G_IM_SIZ_32b ? 8 : 4, total = rb * h;
    int x, y;

    if (total > (int)sizeof(sPlain)) return src;
    if ((rb & (2 * unit - 1)) == 0)
        for (y = 0; y < h; y++)
        {
            const uint32_t *s = (const uint32_t *)(src + y * rb);
            uint32_t *d = (uint32_t *)(sPlain + y * rb);

            if (!(y & 1)) memcpy(d, s, rb);
            else if (unit == 4) for (x = 0; x < rb / 4; x += 2) { d[x] = s[x + 1]; d[x + 1] = s[x]; }
            else for (x = 0; x < rb / 4; x += 4) { d[x] = s[x + 2]; d[x + 1] = s[x + 3]; d[x + 2] = s[x]; d[x + 3] = s[x + 1]; }
        }
    else
        for (y = 0; y < h; y++)
            for (x = 0; x < rb; x++)
            {
                const int at = y * rb + x, from = y & 1 ? at ^ unit : at;

                sPlain[at] = src[from < total ? from : at];
            }
    return sPlain;
}

/* the N64's texels as the graphics chip takes them; whether alpha is 1 everywhere */
static void *convert(const uint8_t *s, int fmt, int siz, int w, int h, int stride, const uint8_t *tlut, uint32_t *format, uint32_t *type, uint8_t *opaque)
{
    const int n = w * h;
    int i, y, x;
    unsigned all = 1;

    if (fmt == G_IM_FMT_RGBA && siz == G_IM_SIZ_32b)
    {
        uint32_t *d = malloc(n * 4), a = 0xFFFFFFFFu;

        if (d == NULL) return NULL;
        for (y = 0; y < h; y++) memcpy(d + y * w, s + y * stride, w * 4);
        for (i = 0; i < n; i++) a &= d[i];
        *opaque = a >> 24 == 255;
        *format = GL_RGBA;
        *type = GL_UNSIGNED_BYTE;
        return d;
    }
    {
        uint16_t *d = malloc(n * 2 + 32);

        if (d == NULL) return NULL;
        if (fmt == G_IM_FMT_RGBA)
        {
            for (y = 0; y < h; y++)
            {
                uint16x8_t each = vdupq_n_u16(0xFFFF);
                const uint8_t *p = s + y * stride;
                uint16_t *o = d + y * w;

                for (x = 0; x + 8 <= w; x += 8)
                {
                    const uint16x8_t v = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(p + x * 2)));

                    vst1q_u16(o + x, v);
                    each = vandq_u16(each, v);
                }
                for (i = 0; i < 8; i++) all &= ((const uint16_t *)&each)[i];
                for (; x < w; x++) { o[x] = (uint16_t)(p[x * 2] << 8 | p[x * 2 + 1]); all &= o[x]; }
            }
            *opaque = all & 1;
            *format = GL_RGBA;
            *type = GL_UNSIGNED_SHORT_5_5_5_1;
            return d;
        }
        if (fmt == G_IM_FMT_CI)
        {
            uint16_t pal[256];
            const int four = siz == G_IM_SIZ_4b, np = four ? 16 : 256;

            for (i = 0; i < np; i += 8) vst1q_u16(pal + i, vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(tlut + i * 2))));
            for (y = 0; y < h; y++)
            {
                const uint8_t *p = s + y * stride;
                uint16_t *o = d + y * w;

                if (four) for (x = 0; x < w; x++) { o[x] = pal[x & 1 ? p[x >> 1] & 15 : p[x >> 1] >> 4]; all &= o[x]; }
                else for (x = 0; x < w; x++) { o[x] = pal[p[x]]; all &= o[x]; }
            }
            *opaque = all & 1;
            *format = GL_RGBA;
            *type = GL_UNSIGNED_SHORT_5_5_5_1;
            return d;
        }
        /* intensity and alpha, a byte each */
        {
            uint8_t *o = (uint8_t *)d;
            unsigned a = 255;

            for (y = 0; y < h; y++)
            {
                const uint8_t *p = s + y * stride;

                for (x = 0; x < w; x++, o += 2)
                {
                    unsigned v, l, al;

                    if (siz == G_IM_SIZ_16b) { l = p[x * 2]; al = p[x * 2 + 1]; }
                    else if (siz == G_IM_SIZ_8b)
                    {
                        v = p[x];
                        if (fmt == G_IM_FMT_IA) { l = (v >> 4) * 17; al = (v & 15) * 17; }
                        else l = al = v;
                    }
                    else
                    {
                        v = x & 1 ? p[x >> 1] & 15 : p[x >> 1] >> 4;
                        if (fmt == G_IM_FMT_IA) { l = v >> 1; l = l << 5 | l << 2 | l >> 1; al = v & 1 ? 255 : 0; }
                        else l = al = v * 17;
                    }
                    o[0] = (uint8_t)l;
                    o[1] = (uint8_t)al;
                    a &= al;
                }
            }
            *opaque = a == 255;
            *format = GL_LUMINANCE_ALPHA;
            *type = GL_UNSIGNED_BYTE;
        }
        return d;
    }
}

static int is_pot(int v) { return (v & (v - 1)) == 0; }

/* a texture that repeats and isn't a power of two wide or high: the chip can't repeat it so, it is drawn out to one */
static void *to_pot(void *data, int *w, int *h, int bytes)
{
    int pw = 1, ph = 1, x, y;
    uint8_t *d, *s = data;

    while (pw < *w) pw <<= 1;
    while (ph < *h) ph <<= 1;
    d = malloc(pw * ph * bytes);
    if (d == NULL) return data;
    for (y = 0; y < ph; y++)
        for (x = 0; x < pw; x++) memcpy(d + (y * pw + x) * bytes, s + ((y * *h / ph) * *w + x * *w / pw) * bytes, bytes);
    free(data);
    *w = pw;
    *h = ph;
    return d;
}

/* ---- what the list says about textures: the tiles, what was loaded where in texture memory, and the palettes */
typedef struct Tile { uint8_t fmt, siz, pal, cs, ct, ms, mt, ss, st; uint16_t line, tmem, uls, ult, lrs, lrt; } Tile;
static Tile sTile[8];
static uint32_t sTimg, sTimgSiz, sTimgW, sTlut[16];
static struct { uint32_t addr, stride, bytes; uint16_t tmem; uint8_t swapped, lead; } sLoad[8];
static unsigned sLoadAt;

/* what a tile is drawn as */
typedef struct Look { const Tex *t; float u0, v0; uint8_t wu, wv; float shiftS, shiftT; } Look;

/* the big screen beside the course shows the picture itself: the last one, drawn again small (gpu_draw_arm.c). The game fills six textures of 64x32 from the
 * N64's frame buffer; the lists draw those, two across and three down. */
static struct { uint32_t addr[6]; int x, y; uint32_t pic; int asked; } sBig;
static void gfx_live_end(void) { memset(&sBig, 0, sizeof(sBig)); }
void gfx_live_block(void *target, int x, int y, int x0, int y0)
{
    const int i = ((x - x0) / 64 & 1) + (y - y0) / 32 * 2;

    if (i < 0 || i > 5) return;
    sBig.addr[i] = seg((uint32_t)target);
    sBig.x = x0;
    sBig.y = y0;
}

static uint32_t added_up(const uint8_t *p, uint32_t n)
{
    uint32x4_t a = vdupq_n_u32(0x811C9DC5u);
    const uint32x4_t m = vdupq_n_u32(16777619u);
    uint32x2_t b;
    uint32_t i;

    for (i = 0; i + 16 <= n; i += 16) a = vmulq_u32(veorq_u32(a, vreinterpretq_u32_u8(vld1q_u8(p + i))), m);
    a = veorq_u32(a, vextq_u32(a, a, 1));
    b = veor_u32(vget_low_u32(a), vshr_n_u32(vget_high_u32(a), 7));
    return vget_lane_u32(b, 0) * 31u + vget_lane_u32(b, 1);
}

/* a palette's sum, worked out once a picture: the game turns the karts' wheels by writing to their palettes */
static uint32_t palette_sum(uint32_t tlut, int four)
{
    static struct { uint32_t tlut, pic, sum; } was[64];
    const unsigned at = (tlut >> 5 ^ tlut >> 11) & 63;

    if (was[at].tlut != tlut + (uint32_t)four || was[at].pic != sPic)
    {
        was[at].tlut = tlut + (uint32_t)four;
        was[at].pic = sPic;
        was[at].sum = added_up((const uint8_t *)tlut, four ? 32 : 512);
    }
    return was[at].sum;
}

static int sHd, sTexLog;                /* how many finer pictures there are (tex_hd.h); mk64.ini texlog */

/* A finer picture for it, if there is one; then that goes to the chip. What the N64 can't load at once (2 KB of colour numbers, 4 KB of others) was loaded in
 * pieces, one below the other, and the pictures are of those; the racers' lower half starts with the upper's last row. */
static int piece(const Tex *x, const uint8_t *t, int cols, int rows, HdPic *p)
{
    const uint32_t crc = tex_crc(t, (int)(x->lead + (uint32_t)t - x->addr) & 3, x->siz, cols, rows, (int)x->stride, 0);
    const uint32_t pal = x->fmt == G_IM_FMT_CI ? tex_crc_palette(t, x->siz, cols, rows, (int)x->stride, (const uint8_t *)x->tlut) : 0;
    const int there = hd_find(crc, pal, x->fmt, x->siz, p);

    if (sTexLog) arm_log("tex: %08X %d %d %dx%d %08X stride %d%s%s\n", crc, x->fmt, x->siz, cols, rows, pal, (int)x->stride, x->swapped ? " swapped" : "", there ? " there" : "");
    if (sTexLog == 2 && !there) { int i; char b[80]; for (i = 0; i < (int)x->stride * rows && i < 4096; i++) { sprintf(b + i % 32 * 2, "%02x", t[i]); if (i % 32 == 31) arm_log("raw %s\n", b); } }
    return there;
}

/* The finer pictures are many times as large: once they come to a lot, those that nothing has used for a while go. (Between two pictures.) */
#define FINE_MOST (40u << 20)
static uint32_t sFineMost;              /* (for the log) */

static void tex_trim(void)
{
    uint32_t all = 0, age;
    int i;

    for (i = 0; i < sTexN; i++) all += sTex[i].size;
    if (all > sFineMost + (4u << 20)) arm_log("hd: %u MB of finer pictures at once\n", (sFineMost = all) >> 20);
    for (age = 900; all > FINE_MOST && age >= 30; age /= 3)
        for (i = sTexN - 1; i >= 0; i--)
            if (sTex[i].size && sPic - sTex[i].used > age)
            {
                all -= sTex[i].size;
                tex_let_go(sTex[i].gpu);
                sTex[i] = sTex[--sTexN];
                sTexGen++;
            }
    tex_rehash();
}

static int finer(Tex *x)
{
    const uint8_t *s = (const uint8_t *)x->addr;
    const int most = x->fmt == G_IM_FMT_CI ? 2048 : 4096, bytes = (int)x->stride * x->mh, n = bytes > most ? (bytes + most - 1) / most : 1, rows = x->mh / n;
    const int racer = x->fmt == G_IM_FMT_CI && x->siz == G_IM_SIZ_8b && x->mw == 64 && x->mh == 64 && x->stride == 64;
    HdPic p[4], q;
    int i, k, all = 1;

    if (n > 4 || rows * n != x->mh) return 0;
    x->iu = 1.0f / (float)x->mw;
    x->iv = 1.0f / (float)x->mh;
    if (n == 1)
    {
        /* (many a menu picture's tile is one texel wider or higher than what is drawn of it, and the emulators add up the latter) */
        for (k = all = 0; k < 4 && !all; k++)
        {
            const int cols = x->mw - (k & 1), lines = x->mh - (k == 1 || k == 2);

            if ((cols != x->mw && !(x->mw & 1)) || (lines != x->mh && !(x->mh & 1)) || cols < 2 || lines < 2) continue;
            if ((all = piece(x, s, cols, lines, &p[0])) != 0 && x->siz != G_IM_SIZ_4b) { x->iu = 1.0f / (float)cols; x->iv = 1.0f / (float)lines; }       /* (the titles' letters have it all) */
        }
    }
    else for (i = 0; i < n && (all || sTexLog); i++) all &= piece(x, s + (racer ? i * 31 : i * rows) * (int)x->stride, x->mw, rows, &p[i]);
    if (!all) return 0;
    if (n > 1 || p[0].kind > HD_ROW8)
    {
        if (!hd_join(p, n, racer ? p[0].h / 32 : 0, &q)) return 0;
        upload(x->gpu, q.w, q.h, q.format, q.type, (void *)q.data);
        if (sUpLast) sUpLast->levels = q.levels;
        x->size = q.bytes;
    }
    else
    {
        q = p[0];
        upload(x->gpu, q.w, q.h, q.format, q.type, (void *)q.data);
        if (sUpLast) { sUpLast->levels = q.levels; sUpLast->keep = 1; }
        x->size = q.bytes;
    }
    return x->fine = 1;
}

static int tex_make(Tex *x)
{
    uint32_t format, type;
    const uint8_t *s = (const uint8_t *)x->addr;
    int w = x->w, h = x->h;
    void *d;

    if (x->swapped) s = unswap(s, x->siz, (int)x->stride, h);
    d = convert(s, x->fmt, x->siz, w, h, (int)x->stride, (const uint8_t *)x->tlut, &format, &type, &x->opaque);
    x->gpu = d ? tex_number() : 0;
    if (x->gpu == 0) { free(d); return 0; }
    x->fine = 0;
    x->size = 0;
    if ((sHd || sTexLog) && finer(x)) { free(d); gGfxMade++; return 1; }
    x->iu = 1.0f / (float)x->w;
    x->iv = 1.0f / (float)x->h;
    if (x->repeat && (!is_pot(w) || !is_pot(h))) d = to_pot(d, &w, &h, type == GL_UNSIGNED_BYTE && format == GL_RGBA ? 4 : 2);
    upload(x->gpu, w, h, format, type, d);
    gGfxMade++;
    return 1;
}

static int wrap_of(int c, int *n, int mask, int size)
{
    /* no mask: it can't repeat. With one it repeats every 1 << mask texels, and where it is also clamped, up to the tile's end */
    if (mask == 0 || ((c & 2) && size <= 1 << mask)) { *n = size; return 2; }
    *n = 1 << mask;
    return c & 1;
}

static int tile_look(int number, Look *l)
{
    const Tile *t = &sTile[number & 7];
    const int tw = ((t->lrs - t->uls) >> 2) + 1, th = ((t->lrt - t->ult) >> 2) + 1;
    Tex k, *x;
    uint32_t h;
    int i, w, hh, big = -1;

    memset(l, 0, sizeof(*l));
    memset(&k, 0, sizeof(k));
    for (i = 0; i < 8; i++)             /* the latest first */
    {
        const unsigned n = (sLoadAt - 1 - i) & 7;
        const uint32_t in = (uint32_t)(t->tmem - sLoad[n].tmem) * 8;

        if (sLoad[n].addr && t->tmem >= sLoad[n].tmem && (in == 0 || (in < sLoad[n].bytes && sLoad[n].stride == 0)))
        {
            k.addr = sLoad[n].addr + in;
            k.stride = sLoad[n].stride ? sLoad[n].stride : t->line * (t->siz == G_IM_SIZ_32b ? 16u : 8u);
            k.swapped = sLoad[n].swapped;
            k.lead = sLoad[n].lead;
            break;
        }
    }
    if (!THERE(k.addr) || k.stride == 0 || tw <= 0 || th <= 0) return 0;
    l->wu = (uint8_t)wrap_of(t->cs, &w, t->ms, tw);
    l->wv = (uint8_t)wrap_of(t->ct, &hh, t->mt, th);
    if (w > 1024 || hh > 1024) return 0;
    l->shiftS = t->ss == 0 ? 1.0f : t->ss <= 10 ? 1.0f / (float)(1 << t->ss) : (float)(1 << (16 - t->ss));
    l->shiftT = t->st == 0 ? 1.0f : t->st <= 10 ? 1.0f / (float)(1 << t->st) : (float)(1 << (16 - t->st));
    for (i = 0; i < 6; i++) if (sBig.addr[i] && sBig.addr[i] == k.addr) big = i;
    if (big >= 0)
    {
        static Tex live;

        live.gpu = GPU_TEX_LIVE;
        live.opaque = 1;
        live.iu = 1.0f / 128.0f;
        live.iv = -1.0f / 96.0f;        /* (it is drawn the right way up: its first row is the lowest) */
        l->t = &live;
        l->u0 = (float)(big & 1) * 0.5f - t->uls * 0.25f * live.iu;
        l->v0 = 1.0f - (float)(big >> 1) / 3.0f - t->ult * 0.25f * live.iv;
        l->wu = l->wv = 2;
        sBig.asked = 1;
        return 1;
    }
    k.w = (uint16_t)w; k.h = (uint16_t)hh; k.mw = (uint16_t)(tw < w ? tw : w); if ((uint32_t)k.mw << t->siz > k.stride * 2) k.mw = (uint16_t)(k.stride * 2 >> t->siz); k.mh = (uint16_t)(th < hh ? th : hh); k.fmt = t->fmt; k.siz = t->siz;
    k.repeat = l->wu != 2 || l->wv != 2;
    if (t->fmt == G_IM_FMT_CI)
    {
        k.tlut = sTlut[t->siz == G_IM_SIZ_4b ? t->pal : 0];
        if (!THERE(k.tlut)) return 0;
        k.palSum = palette_sum(k.tlut, t->siz == G_IM_SIZ_4b);
    }
    h = tex_hash(&k);
    for (; sTexAt[h]; h = (h + 1) & (TEX_HASH - 1))
    {
        x = &sTex[sTexAt[h] - 1];
        if (x->addr == k.addr && x->tlut == k.tlut && x->stride == k.stride && x->w == k.w && x->h == k.h && x->mw == k.mw && x->mh == k.mh && x->fmt == k.fmt && x->siz == k.siz &&
            x->swapped == k.swapped && x->repeat == k.repeat)
        {
            if (x->stale || x->palSum != k.palSum)
            {
                const uint32_t sum = x->stale ? added_up((const uint8_t *)x->addr, x->end - x->addr) : x->sum;

                x->stale = 0;
                if (sum != x->sum || x->palSum != k.palSum)
                {
                    x->sum = sum;
                    x->palSum = k.palSum;
                    tex_let_go(x->gpu);
                    if (!tex_make(x)) return 0;
                }
            }
            goto have;
        }
    }
    if (sTexN == TEX_MAX)               /* the one that has gone unused the longest */
    {
        int old = 0;

        for (i = 1; i < sTexN; i++) if (sPic - sTex[i].used > sPic - sTex[old].used) old = i;
        tex_let_go(sTex[old].gpu);
        sTex[old] = sTex[--sTexN];
        tex_rehash();
        sTexGen++;
        for (h = tex_hash(&k); sTexAt[h]; h = (h + 1) & (TEX_HASH - 1)) {}
    }
    x = &sTex[sTexN];
    *x = k;
    x->end = k.addr + k.stride * k.h;
    x->sum = added_up((const uint8_t *)x->addr, x->end - x->addr);
    if (!tex_make(x)) return 0;
    if (x->addr < sLow) sLow = x->addr;
    if (x->end > sHigh) sHigh = x->end;
    sTexN++;
    sTexAt[h] = (uint16_t)sTexN;
have:
    x->used = sPic;
    l->t = x;
    l->u0 = -t->uls * 0.25f * x->iu;
    l->v0 = -t->ult * 0.25f * x->iv;
    return 1;
}

/* ================================================================================================ the colour combiner */
/* What it gives, for a white texel ([0]) and a black one ([1]), as a function of the vertex colour S and its alpha A: c0 + c1 S + c2 A + c3 S A in r, g and
 * b; alpha is the fourth, a function of A alone (its S is A). */
typedef struct Comb {
    float32x4_t c0[2], c1[2], c2[2], c3[2];
    uint32_t key[5];
    uint32_t used;
    uint8_t pass, black, nota, two, constant, same;  /* same: a black texel gives the same colour as a white one; pass: the vertex colour as it is; black: nothing comes of a black texel; constant: S isn't used */
    int16_t alpha;                                      /* what alpha always is with a white texel, or -1 */
    uint32_t k, col;
} Comb;
static uint32_t sCc0, sCc1, sModeH, sModeL, sPrim, sEnv, sFogCol, sBlendCol, sFillCol;     /* (colours: bytes r g b a) */

#define CH(c, i) (((c) >> (8 * (i)) & 255) * (1.0f / 255.0f))
static float cc_in(unsigned m, int ch, float s, float a, float t, const float *comb)
{
    switch (m)
    {
        case G_CCMUX_COMBINED: return comb[ch];
        case G_CCMUX_TEXEL0: case G_CCMUX_TEXEL1: return t;
        case G_CCMUX_PRIMITIVE: return CH(sPrim, ch);
        case G_CCMUX_SHADE: return s;
        case G_CCMUX_ENVIRONMENT: return CH(sEnv, ch);
        case G_CCMUX_1: return 1.0f;
        default: return 0.0f;
    }
}
static float cc_mul(unsigned m, int ch, float s, float a, float t, const float *comb)
{
    switch (m)
    {
        case G_CCMUX_COMBINED_ALPHA: return comb[3];
        case G_CCMUX_TEXEL0_ALPHA: case G_CCMUX_TEXEL1_ALPHA: return t;
        case G_CCMUX_PRIMITIVE_ALPHA: return CH(sPrim, 3);
        case G_CCMUX_SHADE_ALPHA: return a;
        case G_CCMUX_ENV_ALPHA: return CH(sEnv, 3);
        case G_CCMUX_1: return 0.0f;                    /* (6 is the key's scale here) */
        default: return cc_in(m, ch, s, a, t, comb);
    }
}
static float cc_alpha(unsigned m, float a, float t, const float *comb)
{
    switch (m)
    {
        case G_ACMUX_COMBINED: return comb[3];
        case G_ACMUX_TEXEL0: case G_ACMUX_TEXEL1: return t;
        case G_ACMUX_PRIMITIVE: return CH(sPrim, 3);
        case G_ACMUX_SHADE: return a;
        case G_ACMUX_ENVIRONMENT: return CH(sEnv, 3);
        case G_ACMUX_1: return 1.0f;
        default: return 0.0f;
    }
}

static void cc_run(float s, float a, float t, float *out)
{
    const uint32_t x = sCc0, y = sCc1;
    float one[4], comb[4] = { s, s, s, a };
    int i;

    for (i = 0; i < 3; i++)
        one[i] = (cc_in(x >> 20 & 15, i, s, a, t, comb) - cc_in(y >> 28 & 15, i, s, a, t, comb)) * cc_mul(x >> 15 & 31, i, s, a, t, comb) + cc_in(y >> 15 & 7, i, s, a, t, comb);
    one[3] = (cc_alpha(x >> 12 & 7, a, t, comb) - cc_alpha(y >> 12 & 7, a, t, comb)) * cc_alpha(x >> 9 & 7, a, t, comb) + cc_alpha(y >> 9 & 7, a, t, comb);
    if ((sModeH & (3 << G_MDSFT_CYCLETYPE)) != G_CYC_2CYCLE) { memcpy(out, one, sizeof(one)); return; }
    for (i = 0; i < 3; i++)
        out[i] = (cc_in(x >> 5 & 15, i, s, a, t, one) - cc_in(y >> 24 & 15, i, s, a, t, one)) * cc_mul(x & 31, i, s, a, t, one) + cc_in(y >> 6 & 7, i, s, a, t, one);
    out[3] = (cc_alpha(y >> 21 & 7, a, t, one) - cc_alpha(y >> 3 & 7, a, t, one)) * cc_alpha(y >> 18 & 7, a, t, one) + cc_alpha(y & 7, a, t, one);
}

static inline uint32_t to_bytes(float32x4_t v)
{
    const uint16x4_t n = vqmovn_u32(vcvtq_u32_f32(vaddq_f32(vmulq_n_f32(v, 255.0f), vdupq_n_f32(0.5f))));   /* (negative: 0) */

    return vget_lane_u32(vreinterpret_u32_u8(vqmovn_u16(vcombine_u16(n, n))), 0);
}

#define COMBS 64
static Comb sCombs[COMBS];

static const Comb *comb_of(void)
{
    const uint32_t key[5] = { sCc0, sCc1, sModeH & 3 << G_MDSFT_CYCLETYPE, sPrim, sEnv };
    uint32_t h = 0;
    Comb *c;
    int i, t;

    for (i = 0; i < 5; i++) h = (h ^ key[i]) * 16777619u;
    c = &sCombs[(h ^ h >> 13 ^ h >> 21) & (COMBS - 1)];
    if (c->used && memcmp(c->key, key, sizeof(key)) == 0) return c;
    memset(c, 0, sizeof(*c));
    memcpy(c->key, key, sizeof(key));
    c->used = 1;
    for (t = 0; t < 2; t++)
    {
        float p[4][4], c0[4], c1[4], c2[4], c3[4];

        cc_run(0, 0, 1.0f - t, p[0]);
        cc_run(1, 0, 1.0f - t, p[1]);
        cc_run(0, 1, 1.0f - t, p[2]);
        cc_run(1, 1, 1.0f - t, p[3]);
        for (i = 0; i < 3; i++) { c0[i] = p[0][i]; c1[i] = p[1][i] - p[0][i]; c2[i] = p[2][i] - p[0][i]; c3[i] = p[3][i] - p[2][i] - p[1][i] + p[0][i]; }
        c0[3] = p[0][3]; c1[3] = p[2][3] - p[0][3]; c2[3] = c3[3] = 0.0f;
        c->c0[t] = vld1q_f32(c0); c->c1[t] = vld1q_f32(c1); c->c2[t] = vld1q_f32(c2); c->c3[t] = vld1q_f32(c3);
        if (t == 0)
        {
            c->pass = c->constant = 1;
            for (i = 0; i < 4; i++)
            {
                if (fabsf(c0[i]) > 1e-4f || fabsf(c1[i] - 1.0f) > 1e-4f || fabsf(c2[i]) > 1e-4f || fabsf(c3[i]) > 1e-4f) c->pass = 0;
                if (fabsf(c1[i]) > 1e-4f || fabsf(c2[i]) > 1e-4f || fabsf(c3[i]) > 1e-4f) c->constant = 0;
            }
            c->col = to_bytes(c->c0[0]);
            c->alpha = fabsf(c1[3]) < 1e-4f ? (int16_t)(c->col >> 24) : -1;
        }
        else
        {
            float a0[4], a1[4];

            c->black = c->same = 1;
            for (i = 0; i < 3; i++) if (fabsf(c0[i]) > 1e-4f || fabsf(c1[i]) > 1e-4f || fabsf(c2[i]) > 1e-4f || fabsf(c3[i]) > 1e-4f) { c->black = 0; c->constant = 0; }
            {
                const float32x4_t d = vmaxq_f32(vmaxq_f32(vabdq_f32(c->c0[0], c->c0[1]), vabdq_f32(c->c1[0], c->c1[1])),
                                                vmaxq_f32(vabdq_f32(c->c2[0], c->c2[1]), vabdq_f32(c->c3[0], c->c3[1])));

                for (i = 0; i < 3; i++) if (((const float *)&d)[i] > 1e-4f) c->same = 0;
            }
            vst1q_f32(a0, c->c0[0]);
            vst1q_f32(a1, c->c1[0]);
            c->nota = fabsf(a0[3] - c0[3]) < 1e-4f && fabsf(a1[3] - c1[3]) < 1e-4f;
        }
    }
    /* two textures: from one to the other by the primitive colour */
    if ((sCc0 >> 20 & 15) == G_CCMUX_TEXEL1 && (sCc1 >> 28 & 15) == G_CCMUX_TEXEL0 && (sCc1 >> 15 & 7) == G_CCMUX_TEXEL0 && (sCc0 >> 15 & 31) == G_CCMUX_PRIMITIVE)
    {
        c->two = 1;
        c->k = sPrim;
    }
    return c;
}

/* ================================================================================================ the state, and what it makes of triangles */
static uint32_t sGeo;
static int16_t sFogMul, sFogOfs;
static float sVpSx, sVpSy, sVpTx, sVpTy;                /* the viewport */
static float sScis[4], sVpClip[4];                      /* the scissor, and the viewport's own edges: nothing is drawn outside both */
static int sWideOn, sWorld, sBackdrop;                 /* widescreen in mk64.ini; a race is on; nothing of its world was drawn yet */
static uint32_t sMade = 1;                              /* counts the materials: what was written for one is not another's */
static int sDirty;                                      /* anything a material is made of has changed */
static int sTexOn;

/* where things go on a wide screen: the world across all of it, what lies flat on it (the lap, the map, the menus) in the 4:3 picture in the middle, the sky
 * and whatever goes from one side to the other drawn out to the edges */
enum { BOX, WIDE };
static int sWide;                       /* the screen is wide, and used so */
static int sPane;                       /* what is drawn now belongs to a player on the left (-1), on the right (1): "PAN" 2, 3, 4 */

typedef struct Place { float ax, bx, ay, by; } Place;   /* clip space of the game's viewport to the screen's: x * ax + w * bx */

/* What a wide screen shows more than the N64's, both sides together, as an angle of 65536 to the circle (and a little over, for things have a width): the game
 * leaves out what is outside its own picture. One above the other the players' parts are twice as wide. */
unsigned gfx_more_view(void)
{
    extern s32 gActiveScreenMode;

    return !sWide ? 0 : gActiveScreenMode == 1 /* (one above the other) */ ? 0x2200 : 0xB00;
}

static void screen_map(int mode, float *xs, float *xo, float *ys)
{
    *ys = (float)sH / SCREEN_H240;
    if (mode == WIDE) { *xs = (float)sW / SCREEN_W320; *xo = 0.0f; }
    else { *xs = sScale; *xo = sLeft + (float)sPane * sLeft * 0.5f; }       /* (to the middle of the player's own wide part) */
}

/* N64 pixels to the screen's clip space: x * ax + bx, y * ay + by */
static void pixel_place(Place *p, int mode)
{
    float xs, xo, ys;

    screen_map(mode, &xs, &xo, &ys);
    p->ax = xs * 2.0f / sW;
    p->bx = xo * 2.0f / sW - 1.0f;
    p->ay = -ys * 2.0f / sH;
    p->by = 1.0f;
}

static void view_place(Place *p, int mode, int persp)
{
    Place q;

    pixel_place(&q, mode);
    p->ax = sVpSx * q.ax;
    if (persp && mode == WIDE) p->ax *= sScale * SCREEN_W320 / sW;          /* (no wider than they are: more of the world to the left and the right) */
    p->bx = sVpTx * q.ax + q.bx;
    p->ay = -sVpSy * q.ay;
    if (!persp && sBackdrop) { p->ax *= 1.03f; p->ay *= 1.03f; }            /* (the sky ends where the N64's picture did, a little inside) */
    p->by = sVpTy * q.ay + q.by;
}

static float fmax2(float a, float b) { return a > b ? a : b; }
static float fmin2(float a, float b) { return a < b ? a : b; }

/* the part of the screen that is drawn to; 0 when there is none. (Rectangles don't know of the viewport.) */
static int scissor(int mode, int flat, int16_t *out)
{
    float xs, xo, ys;
    float x0 = flat ? sScis[0] : fmax2(sScis[0], sVpClip[0]), y0 = flat ? sScis[1] : fmax2(sScis[1], sVpClip[1]);
    float x1 = flat ? sScis[2] : fmin2(sScis[2], sVpClip[2]), y1 = flat ? sScis[3] : fmin2(sScis[3], sVpClip[3]);
    int l, t, r, b;

    screen_map(mode, &xs, &xo, &ys);
    /* (the N64 leaves out a pixel or two at the edges, which televisions hid) */
    if (x0 <= 3.0f) x0 = 0.0f;
    if (y0 <= 2.0f) y0 = 0.0f;
    if (x1 >= SCREEN_W320 - 3.0f) x1 = SCREEN_W320;
    if (y1 >= SCREEN_H240 - 2.0f) y1 = SCREEN_H240;
    l = (int)floorf(x0 * xs + xo + 0.5f); r = (int)floorf(x1 * xs + xo + 0.5f);
    t = (int)floorf(y0 * ys + 0.5f); b = (int)floorf(y1 * ys + 0.5f);
    if (mode == BOX && sWide && sWorld)         /* what comes in from the sides does so from the screen's */
    {
        if (x0 <= 0.0f) l = 0;
        if (x1 >= SCREEN_W320) r = sW;
    }
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > sW) r = sW;
    if (b > sH) b = sH;
    if (r <= l || b <= t) return 0;
    out[0] = (int16_t)l; out[1] = (int16_t)t; out[2] = (int16_t)(r - l); out[3] = (int16_t)(b - t);
    return 1;
}

/* ---- materials: each once a picture */
#define MAT_HASH 1024
static uint16_t sMatOf[MAT_HASH];
static uint32_t sMatPic[MAT_HASH];

static struct {
    const Comb *comb;
    const Tex *tex;                     /* TEXEL0, or none */
    int mode;                           /* where on the screen (BOX, WIDE) */
    int persp;
    int fog;                            /* 0 none, 1 by depth, 2 the vertices' alpha */
    int bake;                           /* the fog's colour is mixed into the vertices', not into every pixel */
    uint32_t fogCol;
    unsigned needs;                     /* the GPU_FOGGED... that make a difference to how it is drawn */
    int far, flat, decal;               /* the backdrop's depth; no depth; a little nearer */
    uint32_t ofs;
    int ofsUsed;
    uint16_t mi;                        /* its number in the picture */
    GpuMat *m;                          /* none: nothing is drawn (the scissor is empty) */
    float iu, iv, u0, v0;               /* what a vertex's texture coordinate (1/32 texel) becomes: s * iu + u0 */
    uint32_t gen;
} sM;

static GpuMat *mat_use(const GpuMat *want, uint16_t *mi)
{
    uint32_t h = (uint32_t)want->tex * 2654435761u, k;
    const uint32_t *p = (const uint32_t *)want;
    GpuMat *m;

    for (k = 0; k < sizeof(*want) / 4; k++) h = (h ^ p[k]) * 16777619u;
    for (h = (h ^ h >> 15) & (MAT_HASH - 1); sMatPic[h] == sPic; h = (h + 1) & (MAT_HASH - 1))
        if (memcmp(&sF->mat[sMatOf[h]], want, sizeof(*want)) == 0) { *mi = sMatOf[h]; return &sF->mat[*mi]; }
    if (sF->nmat >= MAT_HASH * 3 / 4) { gGfxDropped++; return NULL; }
    sMatPic[h] = sPic;
    sMatOf[h] = *mi = (uint16_t)sF->nmat++;
    m = &sF->mat[*mi];
    *m = *want;
    return m;
}

/* ---- the order things are drawn in (gpu_arm.h GPU_LOOSE...). A phase ends where something opaque comes that may not go before what was drawn without a
 * look at the depth. */
static struct { int n, loose, order, blocked; } sPh;
#define AREAS 16
static int16_t sArea[AREAS][4];         /* the parts of the screen something has been drawn to with a depth */
static int sAreas;

static int overlaps(const int16_t *a)
{
    int i;

    for (i = 0; i < sAreas; i++)
        if (a[0] < sArea[i][0] + sArea[i][2] && sArea[i][0] < a[0] + a[2] && a[1] < sArea[i][1] + sArea[i][3] && sArea[i][1] < a[1] + a[3]) return 1;
    return 0;
}

static void phase_next(void) { if (sPh.n < 255) sPh.n++; sPh.loose = sPh.order = sPh.blocked = 0; }

static void placed(GpuMat *w)
{
    if (w->test && w->write && w->list != GPU_BLENDED && !w->decal)
    {
        if (sPh.blocked) phase_next();
        w->place = GPU_LOOSE;
        sPh.loose = 1;
        if (sAreas == 0 || memcmp(sArea[sAreas - 1], w->sc, 8) != 0) { if (sAreas < AREAS) memcpy(sArea[sAreas++], w->sc, 8); }
        return;
    }
    if (!w->test && !w->write)
    {
        /* before anything with a depth: the backdrop */
        if (!overlaps(w->sc) && sAreas < AREAS)
        {
            if (sPh.loose || sPh.order) phase_next();
            w->place = GPU_BACK;
            w->test = 1;
            return;
        }
        sPh.blocked = 1;
    }
    w->place = GPU_ORDER;
    sPh.order = 1;
}

static float sSpan[4];                  /* a rectangle's texture coordinates, in texels: s from, to, t from, to */

/* the material for the state as it is, and the rest of sM. `flat`: a rectangle (no depth, no fog) */
static void material(int mode, int persp, int flat, int tile)
{
    GpuMat w;
    const int zb = !flat && (sGeo & G_ZBUFFER) != 0;
    const uint32_t ml = sModeL, cycle = sModeH & (3 << G_MDSFT_CYCLETYPE);
    const int bs = cycle == G_CYC_2CYCLE ? 16 : 18;     /* the last cycle's blender inputs: p at bs + 12, a at + 8, m at + 4, b at + 0 */
    const Comb *c = comb_of();
    Look l0, l1;
    const Tex *t0 = NULL, *t1 = NULL;
    int blend, ref = 0;

    memset(&w, 0, sizeof(w));
    sM.comb = c;
    sM.mode = mode;
    sM.persp = persp;
    sM.tex = NULL;
    sM.gen = sTexGen;
    sM.m = NULL;
    sMade++;
    sDirty = 0;
    if (!scissor(mode, flat, w.sc)) return;
    if (!(c->nota && c->same) && tile_look(tile, &l0))
    {
        t0 = l0.t;
        if (c->two && tile_look(tile + 1, &l1))
        {
            t1 = l1.t;
            if (sM.gen != sTexGen && tile_look(tile, &l0)) t0 = l0.t;
        }
        sM.gen = sTexGen;
    }
    sM.tex = t0;
    w.test = zb && (ml & Z_CMP);
    w.write = zb && (ml & Z_UPD);
    w.decal = w.test && (ml & ZMODE_DEC) == ZMODE_DEC;
    blend = (ml & FORCE_BL) && (ml >> (bs + 4) & 3) == G_BL_CLR_MEM && (ml >> bs & 3) == G_BL_1MA;
    if (flat && cycle == G_CYC_COPY)            /* a copy: as it is, or without its clear texels */
    {
        blend = 0;
        if ((ml & 3 << G_MDSFT_ALPHACOMPARE) == G_AC_THRESHOLD) ref = 128;
    }
    else if (ml & CVG_X_ALPHA && !blend) ref = 128;
    else if ((ml & 3 << G_MDSFT_ALPHACOMPARE) == G_AC_THRESHOLD && !ref) ref = sBlendCol >> 24;
    w.fog = !flat && (ml >> 30) == G_BL_CLR_FOG;
    sM.fog = !w.fog ? 0 : (ml >> 26 & 3) == G_BL_A_FOG ? 3 : sGeo & G_FOG ? 1 : 2;
    if (w.fog) w.fogCol = sFogCol & 0xFFFFFFu;
    if (t0)
    {
        w.textured = 1;
        w.tex = t0->gpu;
        w.nota = c->nota || t0->opaque;
        w.env = t1 ? GPU_ENV_TWO : c->black ? GPU_ENV_MUL : GPU_ENV_LERP;
        w.filter = (sModeH & (3 << G_MDSFT_TEXTFILT)) != G_TF_POINT && cycle != G_CYC_COPY;
        w.wu = l0.wu;
        w.wv = l0.wv;
        if (flat)                       /* a rectangle that stays inside its texture: nothing of the other side shows at its edges */
        {
            const float a = sSpan[0] * t0->iu + l0.u0, b = sSpan[1] * t0->iu + l0.u0, c0 = sSpan[2] * t0->iv + l0.v0, d = sSpan[3] * t0->iv + l0.v0;

            if (fmin2(a, b) > -0.01f && fmax2(a, b) < 1.01f) w.wu = 2;
            if (fmin2(c0, d) > -0.01f && fmax2(c0, d) < 1.01f) w.wv = 2;
        }
        if (t1)
        {
            w.tex2 = t1->gpu;
            w.wu2 = l1.wu;
            w.wv2 = l1.wv;
            w.su2 = t1->iu / t0->iu;
            w.sv2 = t1->iv / t0->iv;
            w.k = c->k;
            w.nota = c->nota || (t0->opaque && t1->opaque);
        }
        sM.iu = t0->iu * l0.shiftS * (1.0f / 32.0f);
        sM.iv = t0->iv * l0.shiftT * (1.0f / 32.0f);
        sM.u0 = l0.u0;
        sM.v0 = l0.v0;
        if (w.env == GPU_ENV_LERP && c->same)
        {
            /* the smoke, the glows: the texture is a shape only */
            w.env = GPU_ENV_MUL;
            if (w.nota) { w.textured = w.nota = w.filter = w.wu = w.wv = 0; w.tex = 0; }
            else w.texa = 1;
        }
    }
    sM.fogCol = w.fogCol;
    sM.bake = w.fog && (w.texa || !w.textured);
    if (sM.bake) { w.fog = 0; w.fogCol = 0; }
    if (w.nota || !w.textured) { if (ref && c->alpha >= ref) ref = 0; }
    w.ref = (uint8_t)(ref > 255 ? 255 : ref);
    w.list = blend ? GPU_BLENDED : ref ? GPU_CUTOUT : GPU_OPAQUE;
    placed(&w);
    sM.far = w.place == GPU_BACK;
    sM.flat = !w.test && !w.write;
    sM.decal = w.decal;
    sM.needs = (w.fog ? GPU_FOGGED : 0) | (w.textured && w.env == GPU_ENV_MUL && !w.texa ? GPU_TINTED : 0) | (w.list != GPU_OPAQUE ? GPU_FAINT : 0);
    sM.m = mat_use(&w, &sM.mi);
}

/* what a vertex needs of the shader (GPU_FOGGED...) */
static inline unsigned needs_of(uint32_t col, uint32_t ofs)
{
    return ((ofs >> 24 ? GPU_FOGGED : 0) | ((col & 0xFFFFFF) != 0xFFFFFF ? GPU_TINTED : 0) | (col >> 24 != 255 ? GPU_FAINT : 0) | (ofs & 0xFFFFFF ? GPU_OFFSET : 0)) & sM.needs;
}

/* the run of triangles that more can be added to. Where the order is free, triangles that need less are kept from those that need more. */
static GpuRun *run_get(unsigned needs)
{
    GpuRun *r = sF->nrun ? &sF->run[sF->nrun - 1] : NULL;

    if (r && r->mat == sM.mi && r->phase == sPh.n && r->place == sM.m->place)
    {
        if (r->place != GPU_LOOSE) r->needs |= needs;
        if (r->needs == needs || r->place != GPU_LOOSE) return r;
    }
    if (sF->nrun >= GPU_MAX_RUNS) { gGfxDropped++; return NULL; }
    r = &sF->run[sF->nrun++];
    r->first = sF->ni;
    r->count = 0;
    r->mat = sM.mi;
    r->place = sM.m->place;
    r->phase = (uint8_t)sPh.n;
    r->needs = (uint8_t)needs;
    r->z = 2.0f;
    return r;
}

/* ================================================================================================ matrices, lights, vertices */
#define VERTS 64
#define STACK 32
static float32x4_t sModel[STACK][4], sProj[4], sBoth[4], sClip[VERTS];
static int sDepth, sSkipped, sBothDirty, sPerspNow;     /* sSkipped: pushes past the stack's end, for their pops */
static uint32_t sCol[VERTS], sUv[VERTS];
static uint8_t sOut[VERTS];     /* outside the view's planes: 1 right, 2 top, 4 far, 16 left, 32 bottom, 64 behind the near one */
#define BEHIND 64
static uint32_t sTexScale;      /* G_TEXTURE's, s << 16 | t */
static int sTexTile;
static Light_t sLight[3];
static int sLights;             /* the ambient one is in it */

/* a: applied first */
static void mtx_mul(float32x4_t *out, const float32x4_t *a, const float32x4_t *b)
{
    float32x4_t r[4];
    int i;

    for (i = 0; i < 4; i++)
    {
        const float32x2_t l = vget_low_f32(a[i]), h = vget_high_f32(a[i]);

        r[i] = vmlaq_lane_f32(vmlaq_lane_f32(vmlaq_lane_f32(vmulq_lane_f32(b[0], l, 0), b[1], l, 1), b[2], h, 0), b[3], h, 1);
    }
    for (i = 0; i < 4; i++) out[i] = r[i];
}

static void mtx_read(float32x4_t *m, uint32_t at)
{
    const uint32_t *p = (const uint32_t *)at;
    int i;

    for (i = 0; i < 4; i++)             /* 16 whole parts, then 16 fractions, two to a word, the first in its upper half */
    {
        const uint16x4_t w = vrev32_u16(vreinterpret_u16_u32(vld1_u32(p + i * 2))), f = vrev32_u16(vreinterpret_u16_u32(vld1_u32(p + 8 + i * 2)));

        m[i] = vcvtq_n_f32_s32(vreinterpretq_s32_u32(vorrq_u32(vshll_n_u16(w, 16), vmovl_u16(f))), 16);
    }
}

static void matrix(uint32_t w0, uint32_t w1)
{
    const unsigned par = w0 >> 16 & 255;
    const uint32_t at = seg(w1);
    float32x4_t m[4];

    if (!THERE(at)) return;
    mtx_read(m, at);
    sBothDirty = 1;
    if (par & G_MTX_PROJECTION)
    {
        if (par & G_MTX_LOAD)
        {
            memcpy(sProj, m, sizeof(m));
            sPerspNow = vgetq_lane_f32(m[3], 3) < 0.5f;
            if (!sPerspNow && vgetq_lane_f32(m[3], 2) < -0.5f && !sBackdrop) { sBackdrop = 1; sDirty = 1; }  /* a depth of 0 to 5: the sky's (render_skybox) */
        }
        else mtx_mul(sProj, m, sProj);
        return;
    }
    if (par & G_MTX_PUSH)
    {
        if (sDepth < STACK - 1) { memcpy(sModel[sDepth + 1], sModel[sDepth], sizeof(m)); sDepth++; }
        else sSkipped++;
    }
    if (par & G_MTX_LOAD) memcpy(sModel[sDepth], m, sizeof(m));
    else mtx_mul(sModel[sDepth], m, sModel[sDepth]);
}

static void pop(void)
{
    if (sSkipped) sSkipped--;
    else if (sDepth) sDepth--;
    sBothDirty = 1;
}

/* a direction of the world, as the model lies: what a normal's product with it is taken with */
static float32x4_t turned(const float *dir)
{
    const float32x4_t *m = sModel[sDepth];
    const float32x4_t d = vld1q_f32(dir);
    float r[4];
    int i;

    for (i = 0; i < 3; i++)
    {
        const float32x4_t p = vmulq_f32(d, m[i]);

        r[i] = vgetq_lane_f32(p, 0) + vgetq_lane_f32(p, 1) + vgetq_lane_f32(p, 2);
    }
    r[3] = 0.0f;
    {
        const float k = r[0] * r[0] + r[1] * r[1] + r[2] * r[2];

        return vmulq_n_f32(vld1q_f32(r), k > 0.0f ? 1.0f / (sqrtf(k) * 127.0f) : 0.0f);
    }
}

static inline float dot3(float32x4_t a, float32x4_t b)
{
    const float32x4_t p = vmulq_f32(a, b);

    return vgetq_lane_f32(p, 0) + vgetq_lane_f32(p, 1) + vgetq_lane_f32(p, 2);
}

static void light_up(const Vtx *v, int at, int n)
{
    static const float ex[4] = { 1, 0, 0, 0 }, ey[4] = { 0, 1, 0, 0 };
    const Light_t *amb = &sLight[sLights > 0 && sLights <= 3 ? sLights - 1 : 0];
    const int gen = (sGeo & G_TEXTURE_GEN) != 0, linear = (sGeo & G_TEXTURE_GEN_LINEAR) != 0;
    const float base[4] = { amb->col[0], amb->col[1], amb->col[2], 0 };
    float32x4_t dir[2], col[2], x = vdupq_n_f32(0), y = x;
    int i, k, nd = sLights - 1;

    if (nd > 2) nd = 2;
    for (k = 0; k < nd; k++)
    {
        const float d[4] = { sLight[k].dir[0], sLight[k].dir[1], sLight[k].dir[2], 0 }, c[4] = { sLight[k].col[0], sLight[k].col[1], sLight[k].col[2], 0 };

        dir[k] = turned(d);
        col[k] = vld1q_f32(c);
    }
    if (gen) { x = turned(ex); y = turned(ey); }
    for (i = 0; i < n; i++)
    {
        const float32x4_t nrm = vcvtq_f32_s32(vmovl_s16(vget_low_s16(vmovl_s8(vld1_s8((const int8_t *)v[i].n.n)))));
        float32x4_t c = vld1q_f32(base);
        uint16x4_t h;

        for (k = 0; k < nd; k++)
        {
            const float d = dot3(nrm, dir[k]);

            if (d > 0.0f) c = vmlaq_n_f32(c, col[k], d);
        }
        h = vqmovn_u32(vcvtq_u32_f32(c));
        sCol[at + i] = (vget_lane_u32(vreinterpret_u32_u8(vqmovn_u16(vcombine_u16(h, h))), 0) & 0xFFFFFFu) | (uint32_t)v[i].v.cn[3] << 24;
        if (gen)
        {
            float a = dot3(nrm, x), b = dot3(nrm, y);

            a = a < -1.0f ? -1.0f : a > 1.0f ? 1.0f : a;
            b = b < -1.0f ? -1.0f : b > 1.0f ? 1.0f : b;
            if (linear) { a = acosf(-a) * 0.15915494f; b = acosf(-b) * 0.15915494f; }
            else { a = a * 0.25f + 0.25f; b = b * 0.25f + 0.25f; }
            sUv[at + i] = ((uint32_t)(a * (float)(sTexScale >> 16)) & 0xFFFF) | (uint32_t)(b * (float)(sTexScale & 0xFFFF)) << 16;
        }
    }
}

static float32x4_t sSeenWide, sSeenBox; /* how much of a direction the view shows: 1 / its half, in the N64's view's halves */
static uint32_t sVtxGen[VERTS];         /* the material a slot was written out for (tri); none after a load */

static void vertices(uint32_t w0, uint32_t w1)
{
    static const uint32_t bitsLo[4] = { 1, 2, 4, 0 }, bitsHi[4] = { 16, 32, 64, 0 };
    const uint32_t from = seg(w1);
    const Vtx *v = (const Vtx *)from;
    int n = w0 >> 10 & 63, at = (w0 >> 16 & 255) >> 1, i;
    const uint32x4_t lo = vld1q_u32(bitsLo), hi = vld1q_u32(bitsHi);
    const int32x2_t scale = { (int32_t)(sTexScale >> 16), (int32_t)(sTexScale & 0xFFFF) };
    const int whole = sTexScale == 0xFFFFFFFFu;
    float32x4_t m0, m1, m2, m3, seen;

    if (!THERE(from) || at >= VERTS) return;
    if (at + n > VERTS) n = VERTS - at;
    if (sBothDirty) { mtx_mul(sBoth, sModel[sDepth], sProj); sBothDirty = 0; }
    seen = sWide && sPerspNow ? sSeenWide : sSeenBox;
    m0 = sBoth[0]; m1 = sBoth[1]; m2 = sBoth[2]; m3 = sBoth[3];
    for (i = 0; i < n; i++)
    {
        const int16x4_t p = vld1_s16((const int16_t *)&v[i]), tc = vld1_s16((const int16_t *)&v[i] + 4);
        const float32x4_t f = vcvtq_f32_s32(vmovl_s16(p));
        const float32x4_t c = vmlaq_lane_f32(vmlaq_lane_f32(vmlaq_lane_f32(m3, m0, vget_low_f32(f), 0), m1, vget_low_f32(f), 1), m2, vget_high_f32(f), 0);
        const float32x4_t w = vdupq_lane_f32(vget_high_f32(c), 1);
        const float32x4_t e = vmulq_f32(c, seen);
        const uint32x4_t o = vorrq_u32(vandq_u32(vcgtq_f32(e, w), lo), vandq_u32(vcltq_f32(e, vnegq_f32(w)), hi));
        const uint32x2_t o2 = vorr_u32(vget_low_u32(o), vget_high_u32(o));

        sClip[at + i] = c;
        sOut[at + i] = (uint8_t)vget_lane_u32(vorr_u32(o2, vrev64_u32(o2)), 0);
        sVtxGen[at + i] = 0;
        sCol[at + i] = *(const uint32_t *)v[i].v.cn;
        if (whole) sUv[at + i] = *(const uint32_t *)v[i].v.tc;
        else
        {
            const int32x2_t uv = vshr_n_s32(vmul_s32(vget_low_s32(vmovl_s16(tc)), scale), 16);

            sUv[at + i] = (uint32_t)(vget_lane_s32(uv, 0) & 0xFFFF) | (uint32_t)vget_lane_s32(uv, 1) << 16;
        }
    }
    if (sGeo & G_LIGHTING) light_up(v, at, n);
}

static Place sAt;
static float32x4_t sAtMul, sAtAdd;      /* the same for all four of a vertex's coordinates */

static void at_set(void)
{
    const float mul[4] = { sAt.ax, sAt.ay, 1.0f, 1.0f }, add[4] = { sAt.bx, sAt.by, 0.0f, 0.0f };

    sAtMul = vld1q_f32(mul);
    sAtAdd = vld1q_f32(add);
}

static inline uint32_t fog_of(float32x4_t c, uint32_t col)
{
    float f;

    if (sM.fog == 2) return col >> 24;
    if (sM.fog == 3) return sFogCol >> 24;
    f = vgetq_lane_f32(c, 2) / vgetq_lane_f32(c, 3) * sFogMul + sFogOfs;
    return f <= 0.0f ? 0 : f >= 255.0f ? 255 : (uint32_t)f;
}

static inline unsigned vertex_put(float32x4_t c, float u, float v, uint32_t col, uint32_t ofs)
{
    const unsigned n = sF->nv;
    GpuVtx *o = &sF->v[n];
    const float w = vgetq_lane_f32(c, 3);
    float32x4_t p = vmlaq_n_f32(vmulq_f32(c, sAtMul), sAtAdd, w);

    if (sM.far) p = vsetq_lane_f32(w * 0.9999998f, p, 2);
    else if (sM.flat) p = vsetq_lane_f32(0.0f, p, 2);
    else
    {
        float z = vgetq_lane_f32(c, 2);

        if (sM.decal) z -= 0.012f;
        if (z > w) p = vsetq_lane_f32(w, p, 2);         /* (nothing is cut off at the far plane) */
        else if (sM.decal) p = vsetq_lane_f32(z, p, 2);
    }
    vst1q_f32(&o->x, p);
    o->u = u;
    o->v = v;
    o->col = col;
    o->ofs = ofs;
    if (LIKELY(n < GPU_MAX_VERTS - 1)) sF->nv = n + 1;
    else gGfxDropped++;
    return n;
}

/* so much of the fog's colour (0..255) on a vertex */
static inline void fogged(uint32_t *col, uint32_t *ofs, uint32_t f)
{
    if (!sM.bake) { *ofs |= f << 24; return; }
    if (f)
    {
        const uint32_t c = *col, g = sM.fogCol, i = 255 - f;
        uint32_t k, o = c & 0xFF000000u;

        for (k = 0; k < 24; k += 8) o |= ((c >> k & 255) * i + (g >> k & 255) * f + 127) / 255 << k;
        *col = o;
    }
}

/* a vertex colour through the combiner */
static inline void shade(uint32_t in, uint32_t *col, uint32_t *ofs)
{
    const Comb *c = sM.comb;

    if (c->pass) *col = in;
    else if (c->constant) { *col = c->col; }
    else
    {
        const uint16x8_t b = vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(in)));
        const float32x4_t s = vmulq_n_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(b))), 1.0f / 255.0f);
        const float32x4_t a = vdupq_lane_f32(vget_high_f32(s), 1);

        *col = to_bytes(vmlaq_f32(vmlaq_f32(c->c0[0], c->c2[0], a), s, vmlaq_f32(c->c1[0], c->c3[0], a)));
        if (!c->black && sM.m->textured)
        {
            *ofs = to_bytes(vmlaq_f32(vmlaq_f32(c->c0[1], c->c2[1], a), s, vmlaq_f32(c->c1[1], c->c3[1], a))) & 0xFFFFFFu;
            return;
        }
    }
    *ofs = 0;
}

/* ================================================================================================ triangles */
typedef struct Cut { float32x4_t c; float u, v; float32x4_t col, ofs; uint32_t raw; } Cut;

static inline float32x4_t from_bytes(uint32_t v) { return vcvtq_f32_u32(vmovl_u16(vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(v)))))); }

/* a triangle that reaches behind the near plane (z = -w, and w = 1 for what has none): its part in front */
static void triangle_cut(const Cut *t)
{
    Cut p[2][8];
    int n = 3, at = 0, plane, i;
    unsigned id[8], needs = 0;
    uint32_t col[8], ofs[8];
    GpuRun *r;

    gGfxCut++;
    p[0][0] = t[0]; p[0][1] = t[1]; p[0][2] = t[2];
    for (plane = 0; plane < 2; plane++)
    {
        const Cut *a = p[at];
        Cut *o = p[at ^ 1];
        int m = 0;

        for (i = 0; i < n; i++)
        {
            const Cut *x = &a[i], *y = &a[(i + 1) % n];
            const float dx = plane ? vgetq_lane_f32(x->c, 3) - 1.0f : vgetq_lane_f32(x->c, 2) + vgetq_lane_f32(x->c, 3);
            const float dy = plane ? vgetq_lane_f32(y->c, 3) - 1.0f : vgetq_lane_f32(y->c, 2) + vgetq_lane_f32(y->c, 3);

            if (dx >= 0.0f) o[m++] = *x;
            if ((dx >= 0.0f) != (dy >= 0.0f))
            {
                const float k = dx / (dx - dy);

                o[m].c = vmlaq_n_f32(x->c, vsubq_f32(y->c, x->c), k);
                o[m].u = x->u + (y->u - x->u) * k;
                o[m].v = x->v + (y->v - x->v) * k;
                o[m].col = vmlaq_n_f32(x->col, vsubq_f32(y->col, x->col), k);
                o[m].ofs = vmlaq_n_f32(x->ofs, vsubq_f32(y->ofs, x->ofs), k);
                o[m].raw = x->raw;
                m++;
            }
        }
        if (m < 3) return;
        n = m;
        at ^= 1;
    }
    for (i = 0; i < n; i++)
    {
        const Cut *x = &p[at][i];

        col[i] = to_bytes(vmulq_n_f32(x->col, 1.0f / 255.0f));
        ofs[i] = to_bytes(vmulq_n_f32(x->ofs, 1.0f / 255.0f)) & 0xFFFFFFu;
        if (sM.fog) fogged(&col[i], &ofs[i], fog_of(x->c, x->raw));
        needs |= needs_of(col[i], ofs[i]);
    }
    if (sF->ni + 3 * 8 > GPU_MAX_IDX || sF->nv + 8 > GPU_MAX_VERTS || (r = run_get(needs)) == NULL) { gGfxDropped++; return; }
    for (i = 0; i < n; i++) id[i] = vertex_put(p[at][i].c, p[at][i].u, p[at][i].v, col[i], ofs[i]);
    for (i = 2; i < n; i++)
    {
        uint16_t *o = &sF->idx[sF->ni];

        o[0] = (uint16_t)id[0]; o[1] = (uint16_t)id[i - 1]; o[2] = (uint16_t)id[i];
        sF->ni += 3;
        r->count += 3;
    }
    r->z = -1.0f;                       /* it reaches the camera */
}

/* one triangle of the slots a, b, c */
static void tri(unsigned a, unsigned b, unsigned c)
{
    static uint32_t col[VERTS], ofs[VERTS];
    static uint16_t id[VERTS];
    static uint8_t need[VERTS];
    static uint32_t shaded[VERTS];
    const unsigned v[3] = { a &= VERTS - 1, b &= VERTS - 1, c &= VERTS - 1 };
    const unsigned any = sOut[a] | sOut[b] | sOut[c];
    unsigned k, needs;
    uint16_t *o;
    GpuRun *r;

    gGfxTris++;
    if (sOut[a] & sOut[b] & sOut[c] & ~4u) { gGfxOff++; return; }
    if ((sGeo & G_CULL_BOTH) && !gIsMirrorMode)
    {
        const float *p = (const float *)&sClip[a], *q = (const float *)&sClip[b], *s = (const float *)&sClip[c];
        float d = p[0] * (q[1] * s[3] - s[1] * q[3]) - p[1] * (q[0] * s[3] - s[0] * q[3]) + p[3] * (q[0] * s[1] - s[0] * q[1]);

        if ((sVpSx < 0.0f) != (sVpSy < 0.0f)) d = -d;
        if (((sGeo & G_CULL_BACK) && d <= 0.0f) || ((sGeo & G_CULL_FRONT) && d >= 0.0f)) { gGfxAway++; return; }
    }
    if (sDirty || sM.persp != sPerspNow || sM.gen != sTexGen)
    {
        const int mode = sWide && (sPerspNow || sBackdrop) ? WIDE : BOX;

        material(mode, sPerspNow, 0, sTexTile);
        view_place(&sAt, mode, sPerspNow);
        at_set();
    }
    if (sPerspNow && sBackdrop) sBackdrop = 0;
    if (sM.m == NULL) return;
    for (k = 0; k < 3; k++)
    {
        const unsigned x = v[k];

        if (sVtxGen[x] != sMade)
        {
            sVtxGen[x] = sMade;
            id[x] = 0xFFFF;
            shade(sCol[x], &col[x], &ofs[x]);
            if (sM.fog && !(sOut[x] & BEHIND)) fogged(&col[x], &ofs[x], fog_of(sClip[x], sCol[x]));
            need[x] = (uint8_t)needs_of(col[x], ofs[x]);
        }
    }
    (void)shaded;
    if (UNLIKELY(any & BEHIND))
    {
        Cut z[3];

        for (k = 0; k < 3; k++)
        {
            z[k].c = sClip[v[k]];
            z[k].u = (float)(int16_t)sUv[v[k]] * sM.iu + sM.u0;
            z[k].v = (float)((int32_t)sUv[v[k]] >> 16) * sM.iv + sM.v0;
            z[k].col = from_bytes(col[v[k]]);
            z[k].ofs = from_bytes(ofs[v[k]]);
            z[k].raw = sCol[v[k]];
        }
        triangle_cut(z);
        return;
    }
    if (sM.m->list == GPU_BLENDED && !sM.m->write && !(col[a] >> 24 | col[b] >> 24 | col[c] >> 24)) { gGfxOff++; return; }       /* nothing of it is seen */
    needs = need[a] | need[b] | need[c];
    if (UNLIKELY(sF->ni + 3 > GPU_MAX_IDX) || (r = run_get(needs)) == NULL) { gGfxDropped++; return; }
    o = &sF->idx[sF->ni];
    for (k = 0; k < 3; k++)
    {
        const unsigned x = v[k];

        if (id[x] == 0xFFFF)
            id[x] = (uint16_t)vertex_put(sClip[x], (float)(int16_t)sUv[x] * sM.iu + sM.u0, (float)((int32_t)sUv[x] >> 16) * sM.iv + sM.v0, col[x], ofs[x]);
        o[k] = id[x];
    }
    if (r->count == 0) { const GpuVtx *z = &sF->v[o[0]]; r->z = z->z / z->w; }
    sF->ni += 3;
    r->count += 3;
}

/* ================================================================================================ rectangles */
static int sDepthImage;                 /* the colour image is the depth buffer */
static uint32_t sCimg, sZimg;

static void quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, int flip, int tile)
{
    GpuRun *r;
    uint16_t *o;
    uint32_t col, ofs;
    unsigned n;
    /* one from edge to edge, or of the backdrop, is drawn out to the screen's edges */
    const int mode = sWide && ((x0 <= 0.0f && x1 >= SCREEN_W320 - 1.0f) || sBackdrop || (tile < 0 && sWorld && (x0 <= 0.0f || x1 >= SCREEN_W320 - 1.0f))) ? WIDE : BOX;
    const int fill = (sModeH & (3 << G_MDSFT_CYCLETYPE)) == G_CYC_FILL;

    if (tile < 0 && sF->nrun == 0 && sF->ni == 0)
    {
        /* the background, before anything else, over all of the screen: what the picture is cleared to, not a layer of pixels */
        const Comb *c = comb_of();
        const uint32_t v = fill ? sFillCol : c->col;
        int16_t sc[4];
        int k;

        if (x0 <= 0.0f && y0 <= 0.0f && x1 >= SCREEN_W320 - 1.0f && y1 >= SCREEN_H240 - 1.0f && scissor(mode, 1, sc) &&
            sc[2] >= (int)(SCREEN_W320 * sScale) - 4 && sc[3] >= sH - 4 && (fill || (c->constant && v >> 24 == 255)))
        {
            for (k = 0; k < 3; k++) sF->bg[k] = (float)(v >> (8 * k) & 255) / 255.0f;
            return;
        }
    }
    sSpan[0] = u0; sSpan[1] = u1; sSpan[2] = v0; sSpan[3] = v1;
    material(mode, 0, 1, tile < 0 ? 0 : tile);
    sDirty = 1;                         /* (triangles make their own again) */
    if (sM.m == NULL) return;
    if (tile < 0 && fill) { col = sFillCol | 0xFF000000u; ofs = 0; }
    else shade(tile < 0 ? sFillCol | 0xFF000000u : 0xFFFFFFFFu, &col, &ofs);        /* (a rectangle has no vertices' colour) */
    if (sM.m->list == GPU_BLENDED && col >> 24 == 0) return;                                /* nothing of it is seen */
    if (sF->ni + 6 > GPU_MAX_IDX || sF->nv + 4 > GPU_MAX_VERTS || (r = run_get(needs_of(col, ofs))) == NULL) { gGfxDropped++; return; }
    pixel_place(&sAt, mode);
    at_set();
    {
        const float a[4] = { x0, y0, 0, 1 }, b[4] = { x1, y0, 0, 1 }, c[4] = { x0, y1, 0, 1 }, d[4] = { x1, y1, 0, 1 };

        u0 = u0 * 32.0f * sM.iu + sM.u0; u1 = u1 * 32.0f * sM.iu + sM.u0;
        v0 = v0 * 32.0f * sM.iv + sM.v0; v1 = v1 * 32.0f * sM.iv + sM.v0;
        n = vertex_put(vld1q_f32(a), u0, v0, col, ofs);
        if (flip) { vertex_put(vld1q_f32(b), u0, v1, col, ofs); vertex_put(vld1q_f32(c), u1, v0, col, ofs); }
        else { vertex_put(vld1q_f32(b), u1, v0, col, ofs); vertex_put(vld1q_f32(c), u0, v1, col, ofs); }
        vertex_put(vld1q_f32(d), u1, v1, col, ofs);
    }
    o = &sF->idx[sF->ni];
    o[0] = (uint16_t)n; o[1] = (uint16_t)(n + 1); o[2] = (uint16_t)(n + 2); o[3] = (uint16_t)(n + 1); o[4] = (uint16_t)(n + 2); o[5] = (uint16_t)(n + 3);
    sF->ni += 6;
    r->count += 6;
}

static void texrect(uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3, int flip)
{
    const float x0 = (w1 >> 12 & 0xFFF) * 0.25f, y0 = (w1 & 0xFFF) * 0.25f;
    float x1 = (w0 >> 12 & 0xFFF) * 0.25f, y1 = (w0 & 0xFFF) * 0.25f;
    float s0 = (int16_t)(w2 >> 16) / 32.0f, t0 = (int16_t)w2 / 32.0f, s1, t1;
    float ds = (int16_t)(w3 >> 16) / 1024.0f, dt = (int16_t)w3 / 1024.0f;
    const uint32_t c0 = sCc0, c1 = sCc1;

    if ((sModeH & (3 << G_MDSFT_CYCLETYPE)) == G_CYC_COPY)
    {
        x1 += 1.0f; y1 += 1.0f;         /* (its last corner is in it) */
        ds *= 0.25f;                    /* four texels a step */
        sCc0 = GCCc0w0(15, 31, 7, 7);   /* the texel as it is */
        sCc1 = GCCc0w1(15, G_CCMUX_TEXEL0, 7, G_ACMUX_TEXEL0);
    }
    if (x1 > x0 && y1 > y0)
    {
        if (flip) { s1 = s0 + (y1 - y0) * ds; t1 = t0 + (x1 - x0) * dt; }
        else { s1 = s0 + (x1 - x0) * ds; t1 = t0 + (y1 - y0) * dt; }
        quad(x0, y0, x1, y1, s0, t0, s1, t1, flip, w1 >> 24 & 7);
    }
    sCc0 = c0;
    sCc1 = c1;
}

static void fillrect(uint32_t w0, uint32_t w1)
{
    float x0 = (w1 >> 12 & 0xFFF) * 0.25f, y0 = (w1 & 0xFFF) * 0.25f, x1 = (w0 >> 12 & 0xFFF) * 0.25f, y1 = (w0 & 0xFFF) * 0.25f;
    const uint32_t cycle = sModeH & (3 << G_MDSFT_CYCLETYPE);

    if (sCimg == sZimg) return;         /* the depth buffer: cleared with the picture */
    if (cycle == G_CYC_FILL || cycle == G_CYC_COPY) { x1 += 1.0f; y1 += 1.0f; }     /* (its last corner is in it) */
    if (x1 <= x0 || y1 <= y0) return;
    quad(x0, y0, x1, y1, 0, 0, 0, 0, 0, -1);
}

/* the winner's part of a split screen grows over the others': what they left in the depth buffer is wiped where it goes */
static void depth_wipe(void)
{
    static const float32x4_t none = { 0, 0, 0, 0 };
    static const Comb plain = { .pass = 1, .black = 1 };
    const int16_t *sc;
    GpuMat w;
    GpuRun *r;
    uint16_t *o;
    unsigned n;
    int k;

    memset(&w, 0, sizeof(w));
    if (!scissor(sWide ? WIDE : BOX, 0, w.sc) || sF->ni + 6 > GPU_MAX_IDX || sF->nv + 4 > GPU_MAX_VERTS) return;
    sc = w.sc;
    phase_next();
    w.write = 1;
    w.place = GPU_ORDER;
    sPh.order = sPh.blocked = 1;
    sM.comb = &plain;
    sM.far = sM.flat = sM.decal = 0;
    sDirty = 1;
    (void)none;
    if ((sM.m = mat_use(&w, &sM.mi)) == NULL || (r = run_get(GPU_TINTED)) == NULL) return;
    n = sF->nv;
    for (k = 0; k < 4; k++)
    {
        GpuVtx *v = &sF->v[sF->nv++];

        v->x = (float)(sc[0] + (k & 1) * sc[2]) * 2.0f / sW - 1.0f;
        v->y = 1.0f - (float)(sc[1] + (k >> 1) * sc[3]) * 2.0f / sH;
        v->z = v->w = 1.0f;
        v->u = v->v = 0.0f;
        v->col = 0xFF000000u;
        v->ofs = 0;
    }
    o = &sF->idx[sF->ni];
    o[0] = (uint16_t)n; o[1] = (uint16_t)(n + 1); o[2] = (uint16_t)(n + 2); o[3] = (uint16_t)(n + 1); o[4] = (uint16_t)(n + 2); o[5] = (uint16_t)(n + 3);
    sF->ni += 6;
    r->count += 6;
}

/* ================================================================================================ the list */
static inline uint32_t rgba(uint32_t w) { return __builtin_bswap32(w); }
#define SLOT(w, at) (((w) >> (at) & 255) >> 1)

static void load(uint32_t w0, uint32_t w1, int block)
{
    const Tile *t = &sTile[w1 >> 24 & 7];
    const uint32_t at = seg(sTimg);
    unsigned n;

    if (sLoad[(sLoadAt - 1) & 7].tmem == t->tmem) sLoadAt--;    /* over the last one */
    n = sLoadAt++ & 7;
    sLoad[n].tmem = t->tmem;
    if (block)
    {
        sLoad[n].addr = at;
        sLoad[n].stride = 0;
        sLoad[n].bytes = ((w1 >> 12 & 0xFFF) + 1) << sTimgSiz >> 1;
        sLoad[n].swapped = (w1 & 0xFFF) == 0;
        sLoad[n].lead = 0;
    }
    else
    {
        const uint32_t s = w0 >> 14 & 0x3FF, r = w0 >> 2 & 0x3FF;

        sLoad[n].stride = sTimgW << sTimgSiz >> 1;
        sLoad[n].addr = at + r * sLoad[n].stride + (s << sTimgSiz >> 1);
        sLoad[n].bytes = 0;
        sLoad[n].swapped = 0;
        sLoad[n].lead = (sLoad[n].addr - at) & 3;
    }
    sDirty = 1;
}

static void run_list(uint32_t list, int depth)
{
    const Gfx *g = (const Gfx *)seg(list);

    if (!THERE((uint32_t)g) || depth > 24) return;
    for (;; g++)
    {
        const uint32_t w0 = g->words.w0, w1 = g->words.w1;

        switch (w0 >> 24)
        {
            case G_VTX: vertices(w0, w1); break;
            case (u8)G_TRI1: tri(SLOT(w1, 16), SLOT(w1, 8), SLOT(w1, 0)); break;
            case (u8)G_TRI2: tri(SLOT(w0, 16), SLOT(w0, 8), SLOT(w0, 0)); tri(SLOT(w1, 16), SLOT(w1, 8), SLOT(w1, 0)); break;
            case (u8)G_QUAD: tri(SLOT(w1, 16), SLOT(w1, 8), SLOT(w1, 24)); tri(SLOT(w1, 8), SLOT(w1, 0), SLOT(w1, 24)); break;
            case G_MTX: matrix(w0, w1); break;
            case (u8)G_POPMTX: pop(); break;
            case (u8)G_TEXTURE:
                sTexScale = w1;
                if (sTexTile != (int)(w0 >> 8 & 7)) { sTexTile = (int)(w0 >> 8 & 7); sDirty = 1; }
                break;
            case (u8)G_MOVEWORD:
                switch (w0 & 255)
                {
                    case G_MW_NUMLIGHT: sLights = (int)((w1 - 0x80000000u) / 32u); break;
                    case G_MW_FOG: sFogMul = (int16_t)(w1 >> 16); sFogOfs = (int16_t)w1; sDirty = 1; break;
                }
                break;
            case G_MOVEMEM:
            {
                const unsigned what = w0 >> 16 & 255;
                const uint32_t at = seg(w1);

                if (!THERE(at)) break;
                if (what == G_MV_VIEWPORT)
                {
                    const Vp *vp = (const Vp *)at;
                    float w, h;

                    sVpSx = vp->vp.vscale[0] / 4.0f; sVpSy = vp->vp.vscale[1] / 4.0f;
                    sVpTx = vp->vp.vtrans[0] / 4.0f; sVpTy = vp->vp.vtrans[1] / 4.0f;
                    w = fabsf(sVpSx);
                    h = fabsf(sVpSy);
                    sVpClip[0] = sVpTx - w; sVpClip[2] = sVpTx + w; sVpClip[1] = sVpTy - h; sVpClip[3] = sVpTy + h;
                    sDirty = 1;
                }
                else if (what == G_MV_L0 || what == G_MV_L1 || what == G_MV_L2) memcpy(&sLight[(what - G_MV_L0) / 2], (const void *)at, 12);
                break;
            }
            case G_DL:
                if ((w0 >> 16 & 255) == G_DL_NOPUSH)
                {
                    g = (const Gfx *)seg(w1);
                    if (!THERE((uint32_t)g)) return;
                    g--;
                }
                else run_list(w1, depth + 1);
                break;
            case (u8)G_SETTIMG: sTimg = w1; sTimgSiz = w0 >> 19 & 3; sTimgW = (w0 & 0xFFF) + 1; break;
            case (u8)G_SETCIMG: sCimg = w1; break;
            case (u8)G_SETZIMG: sZimg = w1; break;
            case (u8)G_SETTILE:
            {
                Tile *t = &sTile[w1 >> 24 & 7];

                t->fmt = w0 >> 21 & 7; t->siz = w0 >> 19 & 3; t->line = w0 >> 9 & 0x1FF; t->tmem = w0 & 0x1FF;
                t->pal = w1 >> 20 & 15; t->ct = w1 >> 18 & 3; t->mt = w1 >> 14 & 15; t->st = w1 >> 10 & 15;
                t->cs = w1 >> 8 & 3; t->ms = w1 >> 4 & 15; t->ss = w1 & 15;
                sDirty = 1;
                break;
            }
            case (u8)G_SETTILESIZE:
            {
                Tile *t = &sTile[w1 >> 24 & 7];

                t->uls = w0 >> 12 & 0xFFF; t->ult = w0 & 0xFFF; t->lrs = w1 >> 12 & 0xFFF; t->lrt = w1 & 0xFFF;
                sDirty = 1;
                break;
            }
            case (u8)G_LOADBLOCK: load(w0, w1, 1); break;
            case (u8)G_LOADTILE: load(w0, w1, 0); break;
            case (u8)G_LOADTLUT:
            {
                const uint32_t at = seg(sTimg);
                const unsigned first = (sTile[w1 >> 24 & 7].tmem - 256u) >> 4, n = ((w1 >> 14 & 0x3FF) + 1) >> 4;
                unsigned i;

                for (i = 0; i < n && first + i < 16; i++) sTlut[first + i] = at + i * 32;
                sDirty = 1;
                break;
            }
            case (u8)G_TEXRECT:
            case (u8)G_TEXRECTFLIP:
                texrect(w0, w1, g[1].words.w1, g[2].words.w1, w0 >> 24 == (u8)G_TEXRECTFLIP);
                g += 2;
                break;
            case (u8)G_FILLRECT: fillrect(w0, w1); break;
            case (u8)G_SETSCISSOR:
                sScis[0] = (w0 >> 12 & 0xFFF) * 0.25f; sScis[1] = (w0 & 0xFFF) * 0.25f;
                sScis[2] = (w1 >> 12 & 0xFFF) * 0.25f; sScis[3] = (w1 & 0xFFF) * 0.25f;
                sDirty = 1;
                break;
            case (u8)G_SETGEOMETRYMODE: if ((sGeo | w1) != sGeo) { sGeo |= w1; sDirty = 1; } break;
            case (u8)G_CLEARGEOMETRYMODE: if (sGeo & w1) { sGeo &= ~w1; sDirty = 1; } break;
            case (u8)G_SETCOMBINE: if (sCc0 != w0 || sCc1 != w1) { sCc0 = w0; sCc1 = w1; sDirty = 1; } break;
            case (u8)G_SETPRIMCOLOR: if (sPrim != rgba(w1)) { sPrim = rgba(w1); sDirty = 1; } break;
            case (u8)G_SETENVCOLOR: if (sEnv != rgba(w1)) { sEnv = rgba(w1); sDirty = 1; } break;
            case (u8)G_SETFOGCOLOR: if (sFogCol != rgba(w1)) { sFogCol = rgba(w1); sDirty = 1; } break;
            case (u8)G_SETBLENDCOLOR: if (sBlendCol != rgba(w1)) { sBlendCol = rgba(w1); sDirty = 1; } break;
            case (u8)G_SETFILLCOLOR:
            {
                const unsigned r = w1 >> 11 & 31, gr = w1 >> 6 & 31, b = w1 >> 1 & 31;

                sFillCol = (r << 3 | r >> 2) | (gr << 3 | gr >> 2) << 8 | (b << 3 | b >> 2) << 16 | 0xFF000000u;
                break;
            }
            case (u8)G_SETOTHERMODE_H:
            case (u8)G_SETOTHERMODE_L:
            {
                const unsigned at = w0 >> 8 & 255, n = w0 & 255;
                const uint32_t mask = n >= 32 ? 0xFFFFFFFFu : ((1u << n) - 1) << at;
                uint32_t *m = w0 >> 24 == (u8)G_SETOTHERMODE_H ? &sModeH : &sModeL;
                const uint32_t v = (*m & ~mask) | (w1 & mask);

                if (*m != v) { *m = v; sDirty = 1; }
                break;
            }
            case (u8)G_RDPSETOTHERMODE:
                if (sModeH != (w0 & 0xFFFFFF) || sModeL != w1) { sModeH = w0 & 0xFFFFFF; sModeL = w1; sDirty = 1; }
                break;
            case 0x42:
                if (w0 != 0x424C4E44) break;
                if (w1 == 0x50414E31) depth_wipe();                             /* "PAN1": see depth_wipe */
                else if (w1 >= 0x50414E32 && w1 <= 0x50414E34 && sWide) { sPane = (int)w1 - 0x50414E33; sDirty = 1; }
                break;
            case (u8)G_ENDDL: return;
            default: break;
        }
    }
}

/* ================================================================================================ a picture */
/* One picture's display list, from src/main.c. */
void gfx_run(Gfx *list)
{
    static const float whole[4] = { 0.0f, 0.0f, SCREEN_W320, SCREEN_H240 };
    int i;

    gpu_frame_wait();
    sF = gpu_frame_get();
    sPic++;
    tex_gone();
    if (sHd && (sPic & 15) == 0) tex_trim();
    sF->bg[0] = sF->bg[1] = sF->bg[2] = 0.0f;
    memset(&sPh, 0, sizeof(sPh));
    sAreas = 0;
    sDepth = sSkipped = 0;
    sBothDirty = 1;
    memset(sLoad, 0, sizeof(sLoad));
    for (i = 0; i < 8; i++) sLoad[i].tmem = 0xFFFF;
    sLoadAt = 1;
    sLights = 2;
    sTexScale = 0xFFFFFFFFu;
    sCimg = 1;
    sZimg = 0;
    sWide = sScreenWide && sWideOn;
    sWorld = gGamestate >= 4;           /* a race, the award ceremony, the credits (include/defines.h) */
    sBackdrop = 0;
    sPane = 0;
    memcpy(sScis, whole, sizeof(whole));
    memcpy(sVpClip, whole, sizeof(whole));
    sBig.asked = 0;
    sDirty = 1;
    run_list((uint32_t)list, 0);
    sF->live = sBig.asked;
    if (sBig.asked)
    {
        const int mode = sWide ? WIDE : BOX;
        float xs, xo, ys;

        screen_map(mode, &xs, &xo, &ys);
        sF->liveAt[0] = sBig.x * xs + xo; sF->liveAt[1] = sBig.y * ys; sF->liveAt[2] = 128.0f * xs; sF->liveAt[3] = 96.0f * ys;
    }
    upload(0, 0, 0, 0, 0, NULL);
    gpu_frame_put(sF);
    sF = NULL;
}

void gfx_init(void)
{
    gpu_screen(&sW, &sH);
    sScreenWide = sH > 0 && (float)sW / (float)sH > 1.5f;
    sScale = sScreenWide ? (float)sH / SCREEN_H240 : (float)sW / SCREEN_W320;
    sLeft = (sW - SCREEN_W320 * sScale) * 0.5f;
    sWideOn = arm_cfg_int("widescreen", 1);
    sTexLog = arm_cfg_int("texlog", 0);
    if (arm_cfg_int("hdtextures", 1) && (sHd = hd_open("mk64hd.dat")) != 0) arm_log("hd: %d finer pictures\n", sHd);
    {
        const float box[4] = { 0.97f, 0.97f, 1.0f, 1.0f }, wide[4] = { 0.97f * sScale * SCREEN_W320 / sW, 0.97f, 1.0f, 1.0f };

        sSeenBox = vld1q_f32(box);
        sSeenWide = vld1q_f32(wide);
    }
}

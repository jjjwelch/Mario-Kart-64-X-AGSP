/* gpu_arm.h -- the console's renderer. The game's display lists describe a picture into a GpuFrame (gfx_arm.c, on the game's thread): vertices in clip
 * space, each once, the triangles that use them, and what each is drawn with. gpu_draw_arm.c draws it with OpenGL ES 2 and shows it, on a thread of its
 * own. */
#ifndef GPU_ARM_H
#define GPU_ARM_H
#include <stddef.h>
#include <stdint.h>

typedef struct GpuVtx {
    float x, y, z, w;                   /* clip space */
    float u, v;
    uint32_t col, ofs;                  /* bytes r g b a: what a white texel gives; what a black one does, and in its a how much of the fog's colour is */
} GpuVtx;                               /* 32 bytes, sent as they are */

enum { GPU_OPAQUE, GPU_CUTOUT, GPU_BLENDED };
/* where a run of triangles goes among the others of its phase */
enum {
    GPU_LOOSE,                          /* anywhere: nearer wins, depth written, nothing blended. Drawn first, by material, near ones first */
    GPU_BACK,                           /* the backdrop: drawn where nothing else is, after the loose ones, in order */
    GPU_ORDER                           /* in its order, after both */
};
enum {
    GPU_ENV_MUL,                        /* col * texel */
    GPU_ENV_LERP,                       /* from ofs to col by the texel */
    GPU_ENV_TWO,                        /* the texel is the two textures' mix, by k */
    GPU_ENV_WATER                       /* the two textures mixed by col, times k, and ofs */
};

/* what triangles are drawn with */
typedef struct GpuMat {
    uint8_t list, place;
    uint8_t test, write, decal;         /* depth: nearer or equal only; written; a little nearer than it is */
    uint8_t textured, env, nota;        /* nota: the texel's alpha isn't used */
    uint8_t fog, filter, wu, wv;        /* filter 1 linear; wrap 0 repeat, 1 mirror, 2 clamp */
    uint8_t ref, wu2, wv2;              /* below this alpha: not drawn */
    uint8_t texa;                       /* only the texel's alpha is used: the colour is col */
    int32_t tex, tex2;                  /* textures' numbers */
    float su2, sv2;                     /* the second one's coordinates, of the first's */
    uint32_t fogCol, k;                 /* r g b */
    int16_t sc[4];                      /* the part of the screen that is drawn to: x, y (from the top), w, h */
} GpuMat;

/* what the vertices of a run need, or a pixel costs less: a colour, an offset and the fog are each fetched for every pixel */
#define GPU_FOGGED 1                    /* some of the fog's colour */
#define GPU_TINTED 2                    /* a colour that isn't white */
#define GPU_FAINT  4                    /* an alpha that isn't 1 */
#define GPU_OFFSET 8                    /* a colour for a black texel */
typedef struct GpuRun { uint32_t first, count; uint16_t mat; uint8_t place, phase, needs; float z; } GpuRun;
/* no data: away with it. levels: the smaller copies are in the data too, so many in all (0: there are none); format GPU_ETC1: that. keep: the data stays
 * where it is */
#define GPU_ETC1 0x8D64
typedef struct GpuUpload { int32_t tex; uint16_t w, h; uint32_t format, type; void *data; uint8_t levels, keep; } GpuUpload;

#define GPU_MAX_VERTS 40000
#define GPU_MAX_IDX   (3 * 40000)
#define GPU_MAX_RUNS  16384
#define GPU_MAX_MATS  4096
#define GPU_MAX_TEX   4096
#define GPU_TEX_LIVE  1                 /* the last picture, small: the big screen beside the course */

typedef struct GpuFrame {
    GpuVtx *v;
    uint16_t *idx;
    GpuRun *run;
    GpuMat *mat;
    GpuUpload *up;
    uint32_t nv, ni, nrun, nmat, nup, upMax;
    float bg[3];
    int live;                           /* GPU_TEX_LIVE is in it: this part of it (x, y from the top, w, h) is what the next one shows */
    float liveAt[4];
} GpuFrame;

/* ---- the drawing side (gpu_draw_arm.c) */
int gpu_draw_start(void);               /* the window is there and the picture's size set */
GpuFrame *gpu_frame_get(void);          /* the next one to fill in, empty; waits for it */
void gpu_frame_put(GpuFrame *f);        /* filled in: drawn and shown when its turn comes */
void gpu_frame_wait(void);              /* until there is room for another */
void gpu_screen(int *w, int *h);
void gpu_perf(double *draw, double *swap, double *wait, unsigned *pics);
#endif
